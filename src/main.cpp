/*
main.cpp - Fantxtic
ESP32 + CC1101 RF ceiling fan/light recorder, replayer, and smart-home bridge.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <ESPAsyncWebServer.h>
#include <Preferences.h>
#include <nvs_flash.h>

#include "config.h"
#include "app_state.h"
#include "cc1101_radio.h"
#include "signal_store.h"
#include "wifi_setup.h"
#include "web_ui.h"
#include "display.h"
#include "mqtt_bridge.h"
#include "alexa_bridge.h"

// ---------------------------------------------------------------------------
// Shared state (see app_state.h)
// ---------------------------------------------------------------------------
QueueHandle_t g_cmdQueue = nullptr;
RadioStatus g_status = {};
RateScanStatus g_rateScan = {};
Cc1101Radio::RfDebug g_rfDebug = {};
Cc1101Radio::RawRx g_rawRx = {};
SemaphoreHandle_t g_statusMutex = nullptr;

static Cc1101Radio g_radio;
static SignalStore g_store;
static WifiSetup g_wifi;
static WebUi g_web;
static Display g_disp;
static bool g_tftActive = false;
static MqttBridge g_mqtt;
static AlexaBridge g_alexa;
static AsyncWebServer g_server(80);

bool enqueueCommand(uint8_t cmd, const char* name, uint8_t repeats,
                    double sweepStart, double sweepEnd, double sweepStep,
                    uint8_t modulation, double deviationKhz, const char* room,
                    const char* appliance) {
  RadioCommand c = {};
  c.cmd = cmd;
  c.repeats = repeats;
  c.sweepStart = sweepStart;
  c.sweepEnd = sweepEnd;
  c.sweepStep = sweepStep;
  c.modulation = modulation;
  c.deviationKhz = deviationKhz;
  if (name) {
    strncpy(c.name, name, sizeof(c.name) - 1);
    c.name[sizeof(c.name) - 1] = 0;
  }
  if (room && room[0]) {
    strncpy(c.room, room, sizeof(c.room) - 1);
    c.room[sizeof(c.room) - 1] = 0;
  }
  if (appliance && appliance[0]) {
    strncpy(c.appliance, appliance, sizeof(c.appliance) - 1);
    c.appliance[sizeof(c.appliance) - 1] = 0;
  }
  return xQueueSend(g_cmdQueue, &c, 0) == pdTRUE;
}

static volatile bool g_rebootPending = false;
static volatile bool g_factoryResetPending = false;
static uint32_t g_rebootAtMs = 0;

void scheduleReboot(uint32_t delayMs) {
  g_rebootAtMs = millis() + delayMs;
  g_rebootPending = true;
}

void scheduleFactoryReset(uint32_t delayMs) {
  g_factoryResetPending = true;
  g_rebootAtMs = millis() + delayMs;
  g_rebootPending = true;
}

void readStatus(RadioStatus& out) {
  xSemaphoreTake(g_statusMutex, portMAX_DELAY);
  out = g_status;
  xSemaphoreGive(g_statusMutex);
}

static void setLastAction(bool ok, const char* text) {
  xSemaphoreTake(g_statusMutex, portMAX_DELAY);
  g_status.lastActionOk = ok;
  strncpy(g_status.lastAction, text, sizeof(g_status.lastAction) - 1);
  g_status.lastAction[sizeof(g_status.lastAction) - 1] = 0;
  xSemaphoreGive(g_statusMutex);
}

static void loadRfSettings(double& f, double& d, uint8_t& mod, double& dev) {
  Preferences prefs;
  f = RF_DEFAULT_FREQ_MHZ;
  d = RF_DEFAULT_DRATE_KB;
  mod = 0;  // OOK/ASK
  dev = 25.0;
  if (prefs.begin("rf", true)) {
    f = prefs.getDouble("freq", f);
    d = prefs.getDouble("drate", d);
    mod = prefs.getUChar("mod", mod);
    dev = prefs.getDouble("dev", dev);
    prefs.end();
  }
  if (mod > 2) mod = 0;
  if (!(dev >= 1.5 && dev <= 380.0)) dev = 25.0;
}

static void saveRfSettings(double f, double d, uint8_t mod, double dev) {
  Preferences prefs;
  if (prefs.begin("rf", false)) {
    prefs.putDouble("freq", f);
    prefs.putDouble("drate", d);
    prefs.putUChar("mod", mod);
    prefs.putDouble("dev", dev);
    prefs.end();
  }
}

// ---------------------------------------------------------------------------
// RF sweep — poor man's spectrum analyser. Steps the CC1101 across a range,
// samples the raw RSSI at each step, draws bars on the TFT and tunes the
// radio to the strongest bin. Blocking (~2 ms/step); runs on the loop task.
// ---------------------------------------------------------------------------
static double runSweep(double startMhz, double endMhz, double stepMhz) {
  const int MAX_BINS = 240;  // one pixel per bin on the 240 px TFT
  int n = (int)((endMhz - startMhz) / stepMhz) + 1;
  if (n < 2) n = 2;
  if (n > MAX_BINS) n = MAX_BINS;
  static int8_t bins[MAX_BINS];
  int peak = 0;

  for (int i = 0; i < n; i++) {
    if (!g_radio.setFrequency(startMhz + i * stepMhz)) {
      bins[i] = -127;  // out of the radio's tuning range — no data
      continue;
    }
    // setFrequency() leaves the chip in IDLE; the RSSI register only updates
    // while in RX, so re-enter RX and let the estimator settle each step.
    g_radio.enterRx();
    delay(3);
    bins[i] = g_radio.readRssiDbm();
    if (bins[i] > bins[peak]) peak = i;
  }

  double peakMhz = startMhz + peak * stepMhz;
  g_radio.setFrequency(peakMhz);
  xSemaphoreTake(g_statusMutex, portMAX_DELAY);
  g_status.freqMhz = peakMhz;
  xSemaphoreGive(g_statusMutex);

  char msg[40];
  snprintf(msg, sizeof(msg), "sweep peak %.2f MHz", peakMhz);
  setLastAction(true, msg);
  if (g_tftActive) g_disp.showSweep(bins, n, startMhz, stepMhz, peak);
  Serial.printf("[sweep] %.2f-%.2f MHz step %.2f -> peak %.2f MHz\n",
                startMhz, startMhz + (n - 1) * stepMhz, stepMhz, peakMhz);
  return peakMhz;
}

// ---------------------------------------------------------------------------
// Continuous sweep — repeats runSweep() pass after pass so the TFT peak
// readout refreshes about once per second while a remote button is held.
// Loop-task only; auto-stops after SWEEP_CONT_MAX_MS.
// ---------------------------------------------------------------------------
static const uint32_t SWEEP_CONT_MAX_MS = 120000;  // 2 min safety cutoff
struct SweepCont {
  bool active = false;
  double start = 300.0, end = 320.0, step = 0.25;
  bool allBands = false;  // straddles the 348.5-387 tuning gap: alternate
                          // passes over 300-348.5 and 387-464
  double lastPeak = 0;
  uint32_t startMs = 0;
  uint32_t passes = 0;
};
static SweepCont g_sweepCont;

// ---------------------------------------------------------------------------
// Command execution — runs on core 1 (loop task); the only context that
// touches the CC1101 SPI bus and the capture buffer.
// ---------------------------------------------------------------------------
static void executeCommand(const RadioCommand& c) {
  char msg[40];
  switch (c.cmd) {
    case CMD_CAPTURE_START:
      g_radio.cancelRateScan();  // scan and capture are mutually exclusive
      g_sweepCont.active = false;  // ...and so is the continuous sweep
      g_radio.startCapture();
      xSemaphoreTake(g_statusMutex, portMAX_DELAY);
      g_status.captureState = 1;
      g_status.capturedBytes = 0;
      g_status.capRepeatCount = 0;
      g_status.capRepeatPct = 0;
      g_status.capPeriodBits = 0;
      g_status.capTrimOffset = 0;
      g_status.capHex[0] = 0;
      xSemaphoreGive(g_statusMutex);
      break;

    case CMD_CAPTURE_CANCEL:
      g_radio.stopCapture();
      xSemaphoreTake(g_statusMutex, portMAX_DELAY);
      g_status.captureState = 0;
      g_status.capturedBytes = 0;
      g_status.capRepeatCount = 0;
      g_status.capRepeatPct = 0;
      g_status.capPeriodBits = 0;
      g_status.capTrimOffset = 0;
      g_status.capHex[0] = 0;
      xSemaphoreGive(g_statusMutex);
      break;

    case CMD_CAPTURE_SAVE: {
      bool ok = false;
      const char* room = c.room[0] ? c.room : SIG_DEFAULT_ROOM;
      if (g_radio.captureState() == Cc1101Radio::CaptureState::COMPLETE &&
          g_radio.capturedLen() > 0) {
        ok = g_store.save(c.name, g_radio.capturedData(),
                          g_radio.capturedLen(), RF_DEFAULT_REPEATS, room,
                          c.appliance);
      }
      g_radio.stopCapture();
      xSemaphoreTake(g_statusMutex, portMAX_DELAY);
      g_status.captureState = 0;
      g_status.capturedBytes = 0;
      g_status.capRepeatCount = 0;
      g_status.capRepeatPct = 0;
      g_status.capPeriodBits = 0;
      g_status.capTrimOffset = 0;
      g_status.capHex[0] = 0;
      g_status.signalCount = g_store.count();
      xSemaphoreGive(g_statusMutex);
      snprintf(msg, sizeof(msg), ok ? "saved %s/%s" : "save failed", room, c.name);
      setLastAction(ok, msg);
      if (ok) {
        g_mqtt.republish();
        g_alexa.refreshDevices();
      }
      break;
    }

    case CMD_SEND: {
      uint8_t data[RF_MAX_PACKET_LEN];
      size_t len = 0;
      uint8_t reps = 0;
      char appName[SIG_MAX_APPLIANCE + 1] = {0};
      const char* room = c.room[0] ? c.room : SIG_DEFAULT_ROOM;
      if (g_store.get(c.name, data, sizeof(data), len, reps, room,
                      appName, sizeof(appName))) {
        if (appName[0]) {
          ApplianceInfo app;
          if (g_store.getAppliance(room, appName, app)) {
            uint8_t curMod = Cc1101Radio::modToIndex(g_radio.modulation());
            bool needTune =
                fabs(g_radio.frequency() - app.freqMhz) > 0.005 ||
                fabs(g_radio.drate() - app.drateKb) > 0.005 ||
                curMod != app.mod ||
                (app.mod != 0 && fabs(g_radio.deviationKhz() - app.devKhz) > 0.5);
            if (needTune) {
              g_radio.setFrequency(app.freqMhz);
              g_radio.setModulation(Cc1101Radio::indexToMod(app.mod), app.devKhz);
              g_radio.setDrate(app.drateKb);
              xSemaphoreTake(g_statusMutex, portMAX_DELAY);
              g_status.freqMhz = g_radio.frequency();
              g_status.drateKb = g_radio.drate();
              g_status.modulation = app.mod;
              g_status.deviationKhz = g_radio.deviationKhz();
              xSemaphoreGive(g_statusMutex);
              Serial.printf("[send] auto-tuned to '%s/%s' (%.2f MHz @ %.4f kB %s)\n",
                            room, appName, app.freqMhz, app.drateKb,
                            Cc1101Radio::modName(app.mod));
            }
          }
        }
        if (c.repeats > 0) reps = c.repeats;
        bool ok = g_radio.send(data, len, reps);
        snprintf(msg, sizeof(msg), "%s %s/%s x%u", ok ? "sent" : "send FAIL",
                 room, c.name, reps);
        setLastAction(ok, msg);
        if (ok) {
          g_mqtt.notifySignalSent(room, c.name);
          g_alexa.notifySignalSent(room, c.name);
        }
      }
      else {
        setLastAction(false, "signal not found");
      }
      break;
    }

    case CMD_SWEEP: {
      double s = c.sweepStart, e = c.sweepEnd, stp = c.sweepStep;
      if (!(stp > 0) || !(e > s)) { s = 300.0; e = 320.0; stp = 0.25; }
      runSweep(s, e, stp);
      break;
    }

    case CMD_SWEEP_CONT: {
      double s = c.sweepStart, e = c.sweepEnd, stp = c.sweepStep;
      if (!(stp > 0) || !(e > s)) { s = 300.0; e = 320.0; stp = 0.25; }
      g_sweepCont.start = s;
      g_sweepCont.end = e;
      g_sweepCont.step = stp;
      g_sweepCont.allBands = (s < 387.0 && e > 348.5);
      g_sweepCont.lastPeak = 0;
      g_sweepCont.passes = 0;
      g_sweepCont.startMs = millis();
      g_sweepCont.active = true;
      setLastAction(true, "continuous sweep started");
      Serial.printf("[sweepcont] start %.2f-%.2f step %.2f\n", s, e, stp);
      break;
    }

    case CMD_SWEEP_CONT_STOP: {
      if (!g_sweepCont.active) {
        setLastAction(false, "no continuous sweep running");
        break;
      }
      g_sweepCont.active = false;
      if (g_sweepCont.lastPeak > 0) {
        g_radio.setFrequency(g_sweepCont.lastPeak);
        xSemaphoreTake(g_statusMutex, portMAX_DELAY);
        g_status.freqMhz = g_sweepCont.lastPeak;
        xSemaphoreGive(g_statusMutex);
      }
      char msg[48];
      snprintf(msg, sizeof(msg), "cont sweep: %u passes, peak %.2f",
               (unsigned)g_sweepCont.passes, g_sweepCont.lastPeak);
      setLastAction(true, msg);
      Serial.printf("[sweepcont] stop after %u passes, peak %.2f MHz\n",
                    (unsigned)g_sweepCont.passes, g_sweepCont.lastPeak);
      break;
    }

    case CMD_RADIO_TEST: {
      uint8_t pn = 0, ver = 0;
      int8_t rssi = 0;
      bool ok = g_radio.selfTest(pn, ver, rssi);
      char msg[40];
      if (ok) {
        snprintf(msg, sizeof(msg), "CC1101 OK ver=0x%02X rssi=%d dBm", ver,
                 (int)rssi);
      }
      else {
        snprintf(msg, sizeof(msg), "NO CHIP: part=0x%02X ver=0x%02X", pn, ver);
      }
      setLastAction(ok, msg);
      Serial.printf("[radiotest] %s partnum=0x%02X version=0x%02X rssi=%d dBm\n",
                    ok ? "OK" : "FAIL", pn, ver, (int)rssi);
      break;
    }

    case CMD_RATE_SCAN: {
      // Candidate data rates spanning typical ceiling fan & sub-GHz remotes:
      // 1.2–4.8 kBaud covers PWM/PT2262/Fanimation OOK remotes (e.g. 2.4–3.3 kB);
      // 9.6–38.4 kBaud covers faster OOK/2-FSK/GFSK packet remotes.
      static const double rates[] = {1.2, 2.4, 3.3, 4.8, 9.6, 19.2, 38.4};
      const size_t nRates = sizeof(rates) / sizeof(rates[0]);
      bool allMods = (c.modulation & 0x01) != 0;
      bool autoApply = (c.modulation & 0x02) != 0;
      double dev = c.deviationKhz >= 1.5 ? c.deviationKhz : g_radio.deviationKhz();

      Cc1101Radio::ScanCandidate items[Cc1101Radio::MAX_SCAN_ITEMS];
      size_t count = 0;
      if (allMods) {
        // Order: OOK first (most common for 304.25 MHz fan remotes), then 2-FSK, GFSK.
        static const uint8_t mods[] = {0, 1, 2};
        for (size_t m = 0; m < 3; m++) {
          for (size_t r = 0; r < nRates && count < Cc1101Radio::MAX_SCAN_ITEMS; r++) {
            items[count++] = {mods[m], dev, rates[r]};
          }
        }
      }
      else {
        uint8_t curMod = Cc1101Radio::modToIndex(g_radio.modulation());
        for (size_t r = 0; r < nRates && count < Cc1101Radio::MAX_SCAN_ITEMS; r++) {
          items[count++] = {curMod, dev, rates[r]};
        }
      }

      g_sweepCont.active = false;
      g_radio.cancelRateScan();
      g_radio.startAutoScan(items, count, RF_SCAN_WINDOW_MS, autoApply);

      xSemaphoreTake(g_statusMutex, portMAX_DELAY);
      memset(&g_rateScan, 0, sizeof(g_rateScan));
      g_rateScan.state = 1;
      g_rateScan.total = g_radio.scanTotal();
      g_rateScan.currentMod = g_radio.scanCurrentMod();
      g_rateScan.currentKb = g_radio.scanCurrentRate();
      g_rateScan.liveRssi = -128;
      g_rateScan.liveBaseline = -128;
      for (size_t i = 0; i < Cc1101Radio::MAX_SCAN_ITEMS; i++) {
        g_rateScan.results[i].peakRssi = -128;
        g_rateScan.results[i].baseline = -128;
      }
      xSemaphoreGive(g_statusMutex);
      setLastAction(true, allMods ? "auto-detect scan started"
                                  : "rate scan started");
      break;
    }

    case CMD_RATE_SCAN_CANCEL: {
      g_radio.cancelRateScan();
      xSemaphoreTake(g_statusMutex, portMAX_DELAY);
      g_rateScan.state = 0;
      xSemaphoreGive(g_statusMutex);
      setLastAction(true, "scan cancelled");
      break;
    }

    case CMD_RFDEBUG: {
      Cc1101Radio::RfDebug dbg;
      bool ok = g_radio.debugSample(dbg);
      xSemaphoreTake(g_statusMutex, portMAX_DELAY);
      g_rfDebug = dbg;
      xSemaphoreGive(g_statusMutex);
      setLastAction(ok, ok ? "rf debug sampled" : "rf debug: no chip");
      Serial.println("[rfdebug] dump:");
      Serial.printf("  part=0x%02X ver=0x%02X marc=0x%02X pktlen=0x%02X "
                    "pktctrl0=0x%02X pktctrl1=0x%02X\n",
                    dbg.partnum, dbg.version, dbg.marc, dbg.pktlen,
                    dbg.pktctrl0, dbg.pktctrl1);
      Serial.printf("  mdm1=0x%02X mdm2=0x%02X mdm3=0x%02X mdm4=0x%02X "
                    "dev=0x%02X\n",
                    dbg.mdmcfg1, dbg.mdmcfg2, dbg.mdmcfg3, dbg.mdmcfg4,
                    dbg.deviatn);
      Serial.printf("  agc0=0x%02X agc1=0x%02X agc2=0x%02X mcsm0=0x%02X "
                    "mcsm1=0x%02X mcsm2=0x%02X\n",
                    dbg.agcctrl0, dbg.agcctrl1, dbg.agcctrl2,
                    dbg.mcsm0, dbg.mcsm1, dbg.mcsm2);
      Serial.printf("  freq=%02X%02X%02X fsctrl1=0x%02X fsctrl0=0x%02X "
                    "freqest=%d\n",
                    dbg.freq2, dbg.freq1, dbg.freq0, dbg.fsctrl1,
                    dbg.fsctrl0, (int)dbg.freqest);
      Serial.printf("  lqi=0x%02X pktstatus=0x%02X iocfg0=0x%02X pa=0x%02X\n",
                    dbg.lqi, dbg.pktstatus, dbg.iocfg0, dbg.patable0);
      Serial.print("  rxb=");
      for (int i = 0; i < 12; i++) Serial.printf("%02X ", dbg.rxbSeries[i]);
      Serial.print("\n  rssi=");
      for (int i = 0; i < 12; i++) Serial.printf("%d ", (int)dbg.rssiSeries[i]);
      Serial.printf("\n  fifoN=%u fifo=", dbg.fifoN);
      for (uint8_t i = 0; i < dbg.fifoN; i++)
        Serial.printf("%02X ", dbg.fifoFirst[i]);
      Serial.println();
      break;
    }

    case CMD_RXRAW: {
      Cc1101Radio::RawRx rr;
      bool ok = g_radio.rawRxTest(5000, rr);
      xSemaphoreTake(g_statusMutex, portMAX_DELAY);
      g_rawRx = rr;
      xSemaphoreGive(g_statusMutex);
      setLastAction(ok, ok ? "raw rx test done" : "raw rx: no chip");
      Serial.println("[rxraw] 5 s ungated window:");
      Serial.printf("  maxRxb=%u nonzero=%u/%u rssi=%d..%d marc=0x%02X "
                    "mdm2=0x%02X pkt0=0x%02X\n",
                    rr.maxRxb, rr.nonzeroSamples, rr.samples,
                    (int)rr.rssiMin, (int)rr.rssiMax, rr.marc,
                    rr.mdmcfg2, rr.pktctrl0);
      Serial.print("  rxb=");
      for (int i = 0; i < 16; i++) Serial.printf("%02X ", rr.rxbSeries[i]);
      Serial.print("\n  rssi=");
      for (int i = 0; i < 16; i++) Serial.printf("%d ", (int)rr.rssiSeries[i]);
      Serial.println();
      break;
    }

    case CMD_APPLY_SETTINGS: {
      double f, d, dev;
      uint8_t mod;
      loadRfSettings(f, d, mod, dev);
      bool okF = g_radio.setFrequency(f);
      bool okM = g_radio.setModulation(Cc1101Radio::indexToMod(mod), dev);
      bool okD = g_radio.setDrate(d);
      xSemaphoreTake(g_statusMutex, portMAX_DELAY);
      if (okF) g_status.freqMhz = f;
      if (okM) {
        g_status.modulation = mod;
        g_status.deviationKhz = dev;
      }
      if (okD) g_status.drateKb = d;
      xSemaphoreGive(g_statusMutex);
      setLastAction(okF && okM && okD, "settings applied");
      break;
    }

    case CMD_SET_MODULATION: {
      CC1101::Modulation mod = Cc1101Radio::indexToMod(c.modulation);
      double dev = c.deviationKhz > 0 ? c.deviationKhz : 25.0;
      bool ok = g_radio.setModulation(mod, dev);
      if (ok) {
        saveRfSettings(g_radio.frequency(), g_radio.drate(), c.modulation, dev);
      }
      xSemaphoreTake(g_statusMutex, portMAX_DELAY);
      if (ok) {
        g_status.modulation = c.modulation;
        g_status.deviationKhz = dev;
      }
      xSemaphoreGive(g_statusMutex);
      char msg[48];
      snprintf(msg, sizeof(msg), "modulation -> %s",
               Cc1101Radio::modName(c.modulation));
      setLastAction(ok, msg);
      Serial.printf("[mod] set %u dev %.1f -> %s\n", c.modulation, dev,
                    ok ? "ok" : "FAILED");
      break;
    }

    case CMD_MQTT_RELOAD:
      g_mqtt.reload();
      setLastAction(true, g_mqtt.enabled() ? "mqtt settings applied" : "mqtt disabled");
      break;

    case CMD_MQTT_REPUBLISH:
      g_mqtt.republish();
      setLastAction(true, "mqtt discovery queued");
      break;

    default:
      break;
  }
}

// ---------------------------------------------------------------------------
// Buttons — short press cycles display pages, long press (>700 ms) toggles
// capture, holding BOOT (GPIO0) for 10 s clears the web password without
// touching Wi-Fi or saved signals.
// ---------------------------------------------------------------------------
static void pollButtons() {
  static uint8_t lastRaw = HIGH;
  static uint32_t lastChangeMs = 0;
  static uint8_t stable = HIGH;
  static uint32_t downSince = 0;
  static bool longFired = false;
  static uint32_t bootDownSince = 0;
  static bool bootResetFired = false;
  static bool bootFactoryFired = false;

  uint32_t now = millis();
  bool bootLow = (digitalRead(PIN_BTN_B) == LOW);
  if (bootLow) {
    if (bootDownSince == 0) {
      bootDownSince = now;
      bootResetFired = false;
      bootFactoryFired = false;
    }
    else if (!bootResetFired && (uint32_t)(now - bootDownSince) >= 10000) {
      bootResetFired = true;
      enqueueCommand(CMD_CAPTURE_CANCEL);
      WebUi::clearAuthPassword();
      g_web.reloadAuth();
      setLastAction(true, "web password cleared");
      if (g_tftActive) g_disp.showMessage("Password cleared", "hold 10s: factory wipe");
      Serial.println("[btn] 10 s BOOT hold -> web password cleared (hold 20 s for factory reset)");
    }
    else if (!bootFactoryFired && (uint32_t)(now - bootDownSince) >= 20000) {
      bootFactoryFired = true;
      Serial.println("[btn] 20 s BOOT hold -> factory reset");
      if (g_tftActive) g_disp.showMessage("Factory reset", "erasing settings...");
      scheduleFactoryReset(300);
    }
  }
  else {
    bootDownSince = 0;
    bootResetFired = false;
    bootFactoryFired = false;
  }

  uint8_t raw = (digitalRead(PIN_BTN_A) == LOW || bootLow) ? LOW : HIGH;

  if (raw != lastRaw) {
    lastRaw = raw;
    lastChangeMs = now;
  }
  if (now - lastChangeMs > BTN_DEBOUNCE_MS && raw != stable) {
    stable = raw;
    if (stable == LOW) {
      downSince = now;
      longFired = false;
    }
    else if (!longFired && now - downSince < BTN_LONG_MS) {
      if (g_tftActive) g_disp.nextPage();  // short press
    }
  }
  if (stable == LOW && !longFired && now - downSince > BTN_LONG_MS) {
    longFired = true;
    RadioStatus st;
    readStatus(st);
    if (st.captureState == 1) {
      enqueueCommand(CMD_CAPTURE_CANCEL);
      Serial.println("[btn] long press -> capture stop");
    }
    else {
      enqueueCommand(CMD_CAPTURE_START);
      Serial.println("[btn] long press -> capture start");
    }
  }
}

// Non-blocking USB Serial command handler: type `resetpass` + Enter to clear
// the web Basic Auth password without affecting Wi-Fi or saved signals.
static void pollSerial() {
  static char line[32];
  static size_t pos = 0;
  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\r' || c == '\n') {
      if (pos > 0) {
        line[pos] = 0;
        if (strcasecmp(line, "resetpass") == 0) {
          WebUi::clearAuthPassword();
          g_web.reloadAuth();
          setLastAction(true, "web password cleared");
          Serial.println("[serial] web Basic Auth password cleared.");
        }
        else if (strcasecmp(line, "resetpins") == 0) {
          Cc1101Radio::Pins def;
          Cc1101Radio::savePins(def);
          Serial.println("[serial] CC1101 pins reset to defaults — rebooting...");
          scheduleReboot(300);
        }
        else if (strcasecmp(line, "factoryreset") == 0) {
          Serial.println("[serial] factory reset requested — erasing NVS and rebooting...");
          scheduleFactoryReset(300);
        }
        pos = 0;
      }
    }
    else if (pos + 1 < sizeof(line)) {
      line[pos++] = c;
    }
  }
}

// ---------------------------------------------------------------------------
// Setup / loop
// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.printf("\n[boot] Fantxtic v%s\n", FW_VERSION);

  Cc1101Radio::Pins pins;
  Cc1101Radio::loadPins(pins);
  bool wantTft = pins.tftEnabled && !Cc1101Radio::pinsOverlapTft(pins);

  if (wantTft) {
    pinMode(PIN_TFT_PANEL_PWR, OUTPUT);
    digitalWrite(PIN_TFT_PANEL_PWR, HIGH);  // powers the onboard LCD
    pinMode(PIN_TFT_BL, OUTPUT);
    digitalWrite(PIN_TFT_BL, HIGH);
  }
  else {
    Serial.println("[disp] TFT disabled (headless mode or CC1101 pin overlap)");
  }
  pinMode(PIN_BTN_A, INPUT);       // input-only pin; board pullup required
  pinMode(PIN_BTN_B, INPUT_PULLUP);

  g_statusMutex = xSemaphoreCreateMutex();
  g_cmdQueue = xQueueCreate(8, sizeof(RadioCommand));

  g_tftActive = wantTft && g_disp.begin();
  if (g_tftActive) g_disp.showMessage("Fantxtic v" FW_VERSION, "booting...");

  double f, d, dev;
  uint8_t mod;
  loadRfSettings(f, d, mod, dev);
  bool radioOk = g_radio.begin(f, d, Cc1101Radio::indexToMod(mod), dev, &pins);
  if (!radioOk && g_tftActive) {
    g_disp.showMessage("CC1101 init failed", "check wiring, reboot");
  }
  g_store.begin();

  xSemaphoreTake(g_statusMutex, portMAX_DELAY);
  g_status.freqMhz = g_radio.frequency();
  g_status.drateKb = g_radio.drate();
  g_status.modulation = Cc1101Radio::modToIndex(g_radio.modulation());
  g_status.deviationKhz = g_radio.deviationKhz();
  g_status.capPeakRssi = -128;
  g_status.capResets = g_radio.capResets();
  g_status.loopMs = millis();
  g_status.signalCount = g_store.count();
  g_status.lastActionOk = true;
  strncpy(g_status.lastAction, "boot", sizeof(g_status.lastAction) - 1);
  xSemaphoreGive(g_statusMutex);

  g_wifi.begin();
  if (MDNS.begin(WIFI_HOSTNAME)) {
    MDNS.addService("http", "tcp", 80);
    Serial.printf("[mdns] http://%s.local\n", WIFI_HOSTNAME);
  }

  g_wifi.attach(g_server);
  g_web.attach(g_server, g_store, g_alexa);
  // Register Alexa Hue bridge routes LAST so /api/v1/* always takes priority.
  g_alexa.begin(g_store, g_server);
  g_server.begin();
  g_mqtt.begin(g_store);
  Serial.println("[main] ready");
}

void loop() {
  if (g_rebootPending && (int32_t)(millis() - g_rebootAtMs) >= 0) {
    if (g_factoryResetPending) {
      Serial.println("[reset] factory reset: erasing all NVS namespaces...");
      if (g_tftActive) g_disp.showMessage("Factory reset", "rebooting...");
      WiFi.disconnect(true, true);
      delay(50);
      nvs_flash_deinit();
      nvs_flash_erase();
      nvs_flash_init();
      delay(50);
      ESP.restart();
    }
    Serial.println("[ota] rebooting into new firmware...");
    delay(50);
    ESP.restart();
  }

  // Heartbeat: the web UI flags the device STALE when this stops advancing,
  // which proves (or denies) a wedged loop task.
  xSemaphoreTake(g_statusMutex, portMAX_DELAY);
  g_status.loopMs = millis();
  g_status.sweepCont = g_sweepCont.active ? 1 : 0;
  g_status.modulation = g_radio.modulation() == CC1101::MOD_2FSK ? 1
                      : g_radio.modulation() == CC1101::MOD_GFSK ? 2 : 0;
  g_status.deviationKhz = g_radio.deviationKhz();
  g_status.mqttEnabled = g_mqtt.enabled();
  g_status.mqttConnected = g_mqtt.connected();
  g_status.mqttState = g_mqtt.lastState();
  xSemaphoreGive(g_statusMutex);

  pollButtons();
  pollSerial();

  // Live RSSI readout (throttled). The RSSI register is only valid in RX,
  // so strobe RX first when idle. Skipped while a rate scan is running —
  // enterRx() would strobe the chip at the wrong rate and flush scan bytes.
  static uint32_t lastRssiMs = 0;
  if (millis() - lastRssiMs >= 250 && !g_radio.rateScanRunning() &&
      !g_sweepCont.active) {
    lastRssiMs = millis();
    if (g_radio.captureState() != Cc1101Radio::CaptureState::CAPTURING) {
      g_radio.enterRx();
    }
    int8_t r = g_radio.readRssiDbm();
    xSemaphoreTake(g_statusMutex, portMAX_DELAY);
    g_status.rssiDbm = r;
    xSemaphoreGive(g_statusMutex);
  }

  // Drain commands queued by the web task.
  RadioCommand c;
  while (xQueueReceive(g_cmdQueue, &c, 0) == pdTRUE) {
    executeCommand(c);
  }

  // Continuous sweep: one pass per loop iteration (~0.5-1 s), TFT peak
  // refreshes each pass. Auto-stops after SWEEP_CONT_MAX_MS.
  if (g_sweepCont.active) {
    if (millis() - g_sweepCont.startMs > SWEEP_CONT_MAX_MS) {
      g_sweepCont.active = false;
      setLastAction(true, "continuous sweep auto-stopped");
      Serial.println("[sweepcont] auto-stop (2 min)");
    }
    else {
      double s = g_sweepCont.start, e = g_sweepCont.end,
             stp = g_sweepCont.step;
      if (g_sweepCont.allBands) {
        // Alternate the two legal CC1101 bands, one per pass.
        if (g_sweepCont.passes % 2 == 0) {
          s = 300.0; e = 348.5; stp = 0.5;
        }
        else {
          s = 387.0; e = 464.0; stp = 0.5;
        }
      }
      g_sweepCont.lastPeak = runSweep(s, e, stp);
      g_sweepCont.passes++;
    }
  }

  // Drain the RX FIFO while capturing.
  if (g_radio.captureState() == Cc1101Radio::CaptureState::CAPTURING) {
    bool done = g_radio.pollCapture();
    int st = (int)g_radio.captureState();
    size_t len = g_radio.capturedLen();
    uint16_t ovf = g_radio.capOverflows();
    int8_t peak = g_radio.capPeakRssi();
    xSemaphoreTake(g_statusMutex, portMAX_DELAY);
    g_status.capturedBytes = len;
    g_status.capOverflows = ovf;
    g_status.capPeakRssi = peak;
    g_status.capGate = g_radio.capGate();
    g_status.capMdmCfg2 = g_radio.capMdmCfg2();
    g_status.capPktCtrl0 = g_radio.capPktCtrl0();
    g_status.capMarc = g_radio.capMarc();
    g_status.capRxb = g_radio.capRxb();
    g_status.capResets = g_radio.capResets();
    if (done) {
      g_status.captureState = st;
      g_status.capRepeatCount = g_radio.capRepeatCount();
      g_status.capRepeatPct = g_radio.capRepeatPct();
      g_status.capPeriodBits = g_radio.capPeriodBits();
      g_status.capTrimOffset = g_radio.capTrimOffset();
      const uint8_t* d = g_radio.capturedData();
      char* hp = g_status.capHex;
      for (size_t i = 0; i < len && i < RF_MAX_PACKET_LEN; i++) {
        hp += sprintf(hp, "%02X", d[i]);
      }
      *hp = 0;
    }
    xSemaphoreGive(g_statusMutex);
    if (done) setLastAction(true, "capture done");
  }

  // Auto-detect (Modulation x Rate) scan: poll and snapshot results for web UI.
  if (g_radio.rateScanRunning()) {
    bool done = g_radio.pollRateScan();
    bool autoApplied = false;
    if (done && g_radio.scanAutoApply() && g_radio.scanLocked()) {
      const auto& best = g_radio.scanResult(g_radio.scanBest());
      saveRfSettings(g_radio.frequency(), best.drateKb, best.mod, best.devKhz);
      autoApplied = true;
    }
    xSemaphoreTake(g_statusMutex, portMAX_DELAY);
    g_rateScan.state = g_radio.scanStateInt();
    g_rateScan.done = g_radio.scanDone();
    g_rateScan.total = g_radio.scanTotal();
    g_rateScan.currentMod = g_radio.scanCurrentMod();
    g_rateScan.currentKb = g_radio.scanCurrentRate();
    g_rateScan.liveRssi = g_radio.scanLiveRssi();
    g_rateScan.liveBytes = g_radio.scanLiveBytes();
    g_rateScan.best = g_radio.scanBest();
    g_rateScan.locked = g_radio.scanLocked();
    if (done) g_rateScan.autoApplied = autoApplied;
    g_rateScan.liveBaseline = g_radio.scanBaseline();
    g_rateScan.liveMarc = g_radio.scanMarc();
    g_rateScan.liveRxb = g_radio.scanRxb();
    g_rateScan.liveMdm = g_radio.scanMdm();
    if (autoApplied) {
      g_status.drateKb = g_radio.drate();
      g_status.modulation = Cc1101Radio::modToIndex(g_radio.modulation());
      g_status.deviationKhz = g_radio.deviationKhz();
    }
    for (size_t i = 0; i < g_rateScan.done && i < Cc1101Radio::MAX_SCAN_ITEMS; i++) {
      const auto& r = g_radio.scanResult(i);
      g_rateScan.results[i].mod = r.mod;
      g_rateScan.results[i].devKhz = r.devKhz;
      g_rateScan.results[i].drateKb = r.drateKb;
      g_rateScan.results[i].bytes = r.bytes;
      g_rateScan.results[i].peakRssi = r.peakRssi;
      g_rateScan.results[i].score = r.score;
      g_rateScan.results[i].repeatPct = r.repeatPct;
      g_rateScan.results[i].onesPct = r.onesPct;
      g_rateScan.results[i].periodBits = r.periodBits;
      g_rateScan.results[i].shortRun = r.shortRun;
      strncpy(g_rateScan.results[i].verdict, r.verdict,
              sizeof(g_rateScan.results[i].verdict) - 1);
      g_rateScan.results[i].verdict[sizeof(g_rateScan.results[i].verdict) - 1] = 0;
      g_rateScan.results[i].marc = r.marc;
      g_rateScan.results[i].rxb = r.rxb;
      g_rateScan.results[i].mdm = r.mdm;
      g_rateScan.results[i].baseline = r.baseline;
      g_rateScan.results[i].resets = r.resets;
      char* p = g_rateScan.results[i].hex;
      for (uint8_t b = 0; b < r.dataLen && b < 16; b++)
        p += sprintf(p, "%02X", r.data[b]);
      *p = 0;
    }
    xSemaphoreGive(g_statusMutex);

    static size_t lastScanDone = 0;
    if (g_radio.scanDone() != lastScanDone || done) {
      lastScanDone = g_radio.scanDone();
      char msg[48];
      if (done) {
        const auto& b = g_radio.scanResult(g_radio.scanBest());
        if (g_radio.scanLocked()) {
          snprintf(msg, sizeof(msg), "LOCKED %s %.1fkB (%u%%)",
                   Cc1101Radio::modName(b.mod), b.drateKb, (unsigned)b.score);
        }
        else {
          snprintf(msg, sizeof(msg), "scan done: no lock (best %u)",
                   (unsigned)b.score);
        }
        setLastAction(g_radio.scanLocked(), msg);
      }
      else {
        snprintf(msg, sizeof(msg), "scan %u/%u %s %.1fkB",
                 (unsigned)g_radio.scanDone(), (unsigned)g_radio.scanTotal(),
                 Cc1101Radio::modName(g_radio.scanCurrentMod()),
                 g_radio.scanCurrentRate());
        setLastAction(true, msg);
      }
    }
  }

  // While actively capturing or scanning, poll the CC1101 FIFO as fast as
  // possible (skipping slow TFT redraws and delay(2)) so high baud rates
  // like 19.2–38.4 kBaud never overflow the 64-byte FIFO.
  bool hotRx = (g_radio.captureState() == Cc1101Radio::CaptureState::CAPTURING) ||
               g_radio.rateScanRunning();
  g_mqtt.loop(hotRx);
  static uint32_t lastDispMs = 0;
  if (g_tftActive && (!hotRx || millis() - lastDispMs >= 500)) {
    lastDispMs = millis();
    DisplayInfo di = {};
    bool conn = WiFi.status() == WL_CONNECTED;
    di.wifiConnected = conn;
    strncpy(di.ssid, conn ? WiFi.SSID().c_str() : "", sizeof(di.ssid) - 1);
    strncpy(di.ip,
            (conn ? WiFi.localIP() : WiFi.softAPIP()).toString().c_str(),
            sizeof(di.ip) - 1);
    strncpy(di.apIp, WiFi.softAPIP().toString().c_str(), sizeof(di.apIp) - 1);
    RadioStatus st;
    readStatus(st);
    di.freqMhz = st.freqMhz;
    di.drateKb = st.drateKb;
    di.signalCount = st.signalCount;
    di.captureState = st.captureState;
    di.capturedBytes = st.capturedBytes;
    strncpy(di.lastAction, st.lastAction, sizeof(di.lastAction) - 1);
    di.lastActionOk = st.lastActionOk;
    g_disp.update(di);
  }

  if (hotRx) {
    yield();
  }
  else {
    delay(2);
  }
}