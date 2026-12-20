/*
main.cpp - Fantxtic
ESP32 + CC1101 RF ceiling fan/light recorder, replayer, and smart-home bridge.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#include <Arduino.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Update.h>
#include <ESPmDNS.h>
#include <ESPAsyncWebServer.h>
#include <Preferences.h>
#include <nvs_flash.h>
#include <memory>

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

static GithubOtaStatus g_ghOta = {};
static char g_ghOtaUrl[256] = {0};
static void setLastAction(bool ok, const char* text);

void readGithubOta(GithubOtaStatus& out) {
  xSemaphoreTake(g_statusMutex, portMAX_DELAY);
  out = g_ghOta;
  xSemaphoreGive(g_statusMutex);
}

static void setGithubOtaState(uint8_t state, uint8_t pct, uint32_t written,
                              uint32_t total, const char* msg) {
  xSemaphoreTake(g_statusMutex, portMAX_DELAY);
  g_ghOta.state = state;
  g_ghOta.pct = pct;
  g_ghOta.written = written;
  g_ghOta.total = total;
  strncpy(g_ghOta.msg, msg ? msg : "", sizeof(g_ghOta.msg) - 1);
  g_ghOta.msg[sizeof(g_ghOta.msg) - 1] = 0;
  xSemaphoreGive(g_statusMutex);
}

static void githubOtaTask(void*) {
  char url[256];
  strncpy(url, g_ghOtaUrl, sizeof(url) - 1);
  url[sizeof(url) - 1] = 0;

  Serial.printf("[gh-ota] starting download: %s\n", url);
  setGithubOtaState(1, 0, 0, 0, "connecting to GitHub...");
  if (g_tftActive) g_disp.showMessage("GitHub OTA", "connecting...");

  std::unique_ptr<WiFiClientSecure> client(new WiFiClientSecure());
  client->setInsecure();
  client->setTimeout(15);

  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setRedirectLimit(5);
  http.setReuse(false);
  http.setTimeout(15000);
  http.setUserAgent("Fantxtic-OTA");

  auto fail = [&](const char* reason) {
    if (Update.isRunning()) Update.abort();
    http.end();
    setGithubOtaState(3, 0, 0, 0, reason);
    setLastAction(false, reason);
    Serial.printf("[gh-ota] FAILED: %s\n", reason);
    vTaskDelete(nullptr);
  };

  if (!http.begin(*client, url)) {
    fail("HTTPS begin failed");
    return;
  }
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    char err[64];
    snprintf(err, sizeof(err), "GitHub HTTP %d", code);
    fail(err);
    return;
  }

  int total = http.getSize();
  if (total > 0 && (total < 100000 || total > 1950000)) {
    char err[64];
    snprintf(err, sizeof(err), "bad firmware size (%d B)", total);
    fail(err);
    return;
  }

  WiFiClient* stream = http.getStreamPtr();
  if (!stream) {
    fail("no HTTP stream");
    return;
  }

  const size_t BUF_SZ = 4096;
  std::unique_ptr<uint8_t[]> buf(new uint8_t[BUF_SZ]);
  if (!buf) {
    fail("out of memory");
    return;
  }

  if (Update.isRunning()) Update.abort();
  bool started = false;
  uint32_t written = 0;
  uint32_t lastActivityMs = millis();
  uint8_t lastPct = 255;

  while (http.connected() && (total <= 0 || written < (uint32_t)total)) {
    size_t avail = stream->available();
    if (avail > 0) {
      size_t want = avail > BUF_SZ ? BUF_SZ : avail;
      int n = stream->readBytes(buf.get(), want);
      if (n <= 0) {
        vTaskDelay(1);
        continue;
      }
      lastActivityMs = millis();
      if (!started) {
        if (buf[0] != 0xE9) {
          fail("invalid ESP32 image header");
          return;
        }
        size_t updSize = total > 0 ? (size_t)total : UPDATE_SIZE_UNKNOWN;
        if (!Update.begin(updSize, U_FLASH)) {
          char err[64];
          snprintf(err, sizeof(err), "Update.begin: %s", Update.errorString());
          fail(err);
          return;
        }
        started = true;
      }
      if (Update.write(buf.get(), (size_t)n) != (size_t)n) {
        char err[64];
        snprintf(err, sizeof(err), "Update.write: %s", Update.errorString());
        fail(err);
        return;
      }
      written += (uint32_t)n;
      uint8_t pct = total > 0 ? (uint8_t)((uint64_t)written * 100ULL / (uint64_t)total) : 0;
      if (pct != lastPct) {
        lastPct = pct;
        char status[64];
        snprintf(status, sizeof(status), "downloading %u%% (%u KB)",
                 (unsigned)pct, (unsigned)(written / 1024));
        setGithubOtaState(1, pct, written, total > 0 ? (uint32_t)total : 0, status);
      }
    }
    else {
      if ((uint32_t)(millis() - lastActivityMs) > 15000) {
        fail("download timed out");
        return;
      }
      vTaskDelay(pdMS_TO_TICKS(5));
    }
  }

  http.end();
  if (!started || (total > 0 && written < (uint32_t)total)) {
    fail("incomplete download");
    return;
  }
  if (!Update.end(true)) {
    char err[64];
    snprintf(err, sizeof(err), "Update.end: %s", Update.errorString());
    fail(err);
    return;
  }

  Serial.printf("[gh-ota] success: %u bytes flashed — rebooting\n",
                (unsigned)written);
  setGithubOtaState(2, 100, written, total > 0 ? (uint32_t)total : written,
                    "flashed — rebooting...");
  setLastAction(true, "GitHub OTA flashed — rebooting");
  if (g_tftActive) g_disp.showMessage("OTA complete", "rebooting...");
  scheduleReboot(900);
  vTaskDelete(nullptr);
}

bool startGithubOta(const char* url, char* errOut, size_t errSize) {
  auto setErr = [&](const char* e) {
    if (errOut && errSize > 0) {
      strncpy(errOut, e, errSize - 1);
      errOut[errSize - 1] = 0;
    }
  };
  if (WiFi.status() != WL_CONNECTED) {
    setErr("device is not connected to Wi-Fi");
    return false;
  }
  static const char* kPrefix =
      "https://github.com/jordancrubin/Fantxtic/releases/download/";
  if (!url || strncmp(url, kPrefix, strlen(kPrefix)) != 0) {
    setErr("URL must be a Fantxtic GitHub Release asset");
    return false;
  }
  size_t len = strlen(url);
  if (len >= sizeof(g_ghOtaUrl) || len < strlen(kPrefix) + 5 ||
      strcasecmp(url + len - 4, ".bin") != 0) {
    setErr("URL must point to a .bin firmware file");
    return false;
  }
  if (strstr(url, "merged") != nullptr) {
    setErr("cannot OTA-flash a merged image — use the -ota.bin asset");
    return false;
  }
  for (size_t i = 0; i < len; i++) {
    unsigned char ch = (unsigned char)url[i];
    if (ch <= 0x20 || ch >= 0x7F) {
      setErr("invalid characters in URL");
      return false;
    }
  }

  xSemaphoreTake(g_statusMutex, portMAX_DELAY);
  bool busy = (g_ghOta.state == 1 || g_ghOta.state == 2);
  if (!busy) {
    g_ghOta.state = 1;
    g_ghOta.pct = 0;
    g_ghOta.written = 0;
    g_ghOta.total = 0;
    strncpy(g_ghOta.msg, "starting...", sizeof(g_ghOta.msg) - 1);
    g_ghOta.msg[sizeof(g_ghOta.msg) - 1] = 0;
    strncpy(g_ghOtaUrl, url, sizeof(g_ghOtaUrl) - 1);
    g_ghOtaUrl[sizeof(g_ghOtaUrl) - 1] = 0;
  }
  xSemaphoreGive(g_statusMutex);

  if (busy) {
    setErr("GitHub OTA already in progress");
    return false;
  }

  // Stop any active radio activity before flashing.
  enqueueCommand(CMD_CAPTURE_CANCEL);
  enqueueCommand(CMD_RATE_SCAN_CANCEL);
  enqueueCommand(CMD_SWEEP_CONT_STOP);

  BaseType_t ok = xTaskCreatePinnedToCore(
      githubOtaTask, "gh_ota", 10240, nullptr, 1, nullptr, 1);
  if (ok != pdPASS) {
    setGithubOtaState(3, 0, 0, 0, "failed to start OTA task");
    setErr("failed to start OTA task");
    return false;
  }
  return true;
}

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

static void loadRfSettings(double& f, double& d, uint8_t& mod, double& dev,
                           int8_t& txp) {
  Preferences prefs;
  f = RF_DEFAULT_FREQ_MHZ;
  d = RF_DEFAULT_DRATE_KB;
  mod = 0;  // OOK/ASK
  dev = 25.0;
  txp = 10; // max power (+10 dBm)
  if (prefs.begin("rf", true)) {
    f = prefs.getDouble("freq", f);
    d = prefs.getDouble("drate", d);
    mod = prefs.getUChar("mod", mod);
    dev = prefs.getDouble("dev", dev);
    txp = prefs.getChar("txp", txp);
    prefs.end();
  }
  if (mod > 2) mod = 0;
  if (!(dev >= 1.5 && dev <= 380.0)) dev = 25.0;
  txp = Cc1101Radio::snapTxPower(txp);
}

static void saveRfSettings(double f, double d, uint8_t mod, double dev,
                           int8_t txp = 10) {
  Preferences prefs;
  if (prefs.begin("rf", false)) {
    prefs.putDouble("freq", f);
    prefs.putDouble("drate", d);
    prefs.putUChar("mod", mod);
    prefs.putDouble("dev", dev);
    prefs.putChar("txp", Cc1101Radio::snapTxPower(txp));
    prefs.end();
  }
}

// ---------------------------------------------------------------------------
// RF sweep — poor man's spectrum analyser. Steps the CC1101 across a range,
// samples the raw RSSI at each step, draws bars on the TFT and tunes the
// radio to the strongest bin. Blocking (~2 ms/step); runs on the loop task.
// ---------------------------------------------------------------------------
// Sample peak RSSI over `dwellMs` (after 1 ms settle) so pulsing OOK remotes
// with ~10 ms inter-frame gaps never read as silence on a true carrier bin.
static int8_t samplePeakRssi(int dwellMs) {
  g_radio.enterRx();
  delay(1);
  int8_t best = g_radio.readRssiDbm();
  for (int t = 1; t < dwellMs; t++) {
    delay(1);
    int8_t r = g_radio.readRssiDbm();
    if (r > best) best = r;
  }
  return best;
}

// Known on-board crystal harmonics radiated by ESP32 (40/80 MHz -> 320/400/440)
// and CC1101 (26 MHz -> 312). Ignored during wide-sweep automatic peak picking.
static bool isBoardSpur(double f) {
  return fabs(f - 320.0) <= 0.18 ||
         fabs(f - 400.0) <= 0.18 ||
         fabs(f - 440.0) <= 0.18 ||
         fabs(f - 312.0) <= 0.12;
}

// ---------------------------------------------------------------------------
// Continuous sweep state — repeats runSweep() pass after pass while a remote
// button is held. Tracks per-bin quiet baseline plus multi-pass lock smoothing
// so the displayed frequency settles onto the true center instead of bouncing.
// ---------------------------------------------------------------------------
static const uint32_t SWEEP_CONT_MAX_MS = 120000;  // 2 min safety cutoff
struct SweepCont {
  bool active = false;
  double start = 300.0, end = 320.0, step = 0.25;
  bool allBands = false;  // straddles the 348.5-387 tuning gap: alternate
                          // passes over 300-348.5 and 387-464
  double lastPeak = 0.0;
  double smoothPeak = 0.0;
  uint16_t lockHits = 0;
  uint16_t quietPasses = 0;
  double candPeak = 0.0;
  uint8_t candHits = 0;
  uint32_t startMs = 0;
  uint32_t passes = 0;
  bool baseReady[2] = {false, false};
  int8_t baseBins[2][240];
};
static SweepCont g_sweepCont;

// Compute the RSSI-weighted centroid of the contiguous lobe around the
// strongest valid bin. Eliminates left-edge bias and jitter when a close
// remote saturates the CC1101 LNA into a flat-topped plateau, and bridges
// 1-bin dips caused by OOK inter-frame silence gaps.
static double centroidPeak(const int8_t* vals, const bool* valid, int n,
                           double startMhz, double stepMhz,
                           int& outPeakIdx, int8_t& outPeakRssi) {
  int maxIdx = -1;
  int8_t maxR = -127;
  for (int i = 0; i < n; i++) {
    if (!valid[i]) continue;
    if (maxIdx < 0 || vals[i] > maxR) {
      maxR = vals[i];
      maxIdx = i;
    }
  }
  if (maxIdx < 0) {
    outPeakIdx = 0;
    outPeakRssi = -127;
    return startMhz;
  }

  int tolDb = (maxR >= -45) ? 5 : 3;
  int thresh = (int)maxR - tolDb;
  int lo = maxIdx;
  int hi = maxIdx;
  while (lo > 0) {
    if (valid[lo - 1] && vals[lo - 1] >= thresh) {
      lo--;
    }
    else if (lo >= 2 && valid[lo - 2] && vals[lo - 2] >= thresh) {
      lo -= 2;
    }
    else {
      break;
    }
  }
  while (hi + 1 < n) {
    if (valid[hi + 1] && vals[hi + 1] >= thresh) {
      hi++;
    }
    else if (hi + 2 < n && valid[hi + 2] && vals[hi + 2] >= thresh) {
      hi += 2;
    }
    else {
      break;
    }
  }

  double wSum = 0.0;
  double fSum = 0.0;
  for (int i = lo; i <= hi; i++) {
    if (!valid[i] || vals[i] < thresh) continue;
    double w = (double)((int)vals[i] - thresh + 1);
    fSum += (startMhz + i * stepMhz) * w;
    wSum += w;
  }
  outPeakIdx = (lo + hi) / 2;
  outPeakRssi = maxR;
  double center = (wSum > 0.0) ? (fSum / wSum) : (startMhz + maxIdx * stepMhz);
  return round(center * 100.0) / 100.0;
}

static double runSweep(double startMhz, double endMhz, double stepMhz,
                       SweepCont* cont = nullptr, int bandIdx = 0) {
  const int MAX_BINS = 240;  // one pixel per bin on the 240 px TFT
  int n = (int)((endMhz - startMhz) / stepMhz) + 1;
  if (n < 2) n = 2;
  if (n > MAX_BINS) n = MAX_BINS;
  static int8_t bins[MAX_BINS];
  static int8_t dispBins[MAX_BINS];
  static bool binValid[MAX_BINS];
  bool notchSpurs = (endMhz - startMhz) >= 2.0;
  int32_t rssiSum = 0;
  int rssiCnt = 0;

  // Match RX channel bandwidth to step size so no signal falls in a blind gap
  // between coarse bins; use the tightest 58 kHz filter for fine sweeps.
  double coarseBw = stepMhz >= 0.40 ? 541.0
                  : stepMhz >= 0.20 ? 325.0
                  : stepMhz >= 0.08 ? 135.0 : 58.0;
  int coarseDwell = stepMhz <= 0.02 ? 14 : (stepMhz <= 0.10 ? 10 : 7);
  g_radio.setRxBandwidth(coarseBw);

  for (int i = 0; i < n; i++) {
    double f = startMhz + i * stepMhz;
    if (!g_radio.setFrequency(f)) {
      bins[i] = -127;  // out of the radio's tuning range — no data
      binValid[i] = false;
      continue;
    }
    bins[i] = samplePeakRssi(coarseDwell);
    bool spur = notchSpurs && isBoardSpur(f);
    binValid[i] = !spur;
    if (!spur) {
      rssiSum += bins[i];
      rssiCnt++;
    }
  }

  // Continuous-sweep per-bin baseline subtraction: learns every stationary
  // spur (320 MHz, 312 MHz, router/ambient noise) on pass 0 and then detects
  // any remote that jumps >= 12 dB above its own quiet floor.
  int peak = -1;
  int bestDelta = -127;
  bool useDelta = false;
  if (cont) {
    int8_t* baselineBins = cont->baseBins[bandIdx];
    bool* baselineReady = &cont->baseReady[bandIdx];
    if (!*baselineReady) {
      for (int i = 0; i < n; i++) {
        baselineBins[i] = bins[i];
        dispBins[i] = binValid[i] ? bins[i] : -110;
      }
      *baselineReady = true;
      g_radio.restoreRxTuning();
      setLastAction(true, "sweep baseline locked — press remote");
      if (g_tftActive) g_disp.showSweep(dispBins, n, startMhz, stepMhz, 0,
                                        cont->lastPeak);
      Serial.printf("[sweep] %.2f-%.2f baseline learned (%d bins)\n",
                    startMhz, startMhz + (n - 1) * stepMhz, n);
      return 0.0;
    }
    useDelta = true;
    for (int i = 0; i < n; i++) {
      if (bins[i] < baselineBins[i]) baselineBins[i] = bins[i];
      int d = (int)bins[i] - (int)baselineBins[i];
      if (!binValid[i]) {
        dispBins[i] = -110;
        continue;
      }
      int shown = -110 + (d > 0 ? (d > 50 ? 50 : d) : 0);
      dispBins[i] = (int8_t)shown;
      if (peak < 0 || d > bestDelta ||
          (d == bestDelta && bins[i] > bins[peak])) {
        bestDelta = d;
        peak = i;
      }
    }
    if (peak < 0 || bestDelta < 12 || bins[peak] <= -85) {
      // Quiet pass — keep any previously locked peak intact on screen.
      cont->quietPasses++;
      cont->candHits = 0;
      g_radio.restoreRxTuning();
      if (g_tftActive) g_disp.showSweep(dispBins, n, startMhz, stepMhz,
                                        peak >= 0 ? peak : 0, cont->lastPeak);
      return 0.0;
    }
  }
  else {
    for (int i = 0; i < n; i++) {
      dispBins[i] = binValid[i] ? bins[i] : -110;
      if (binValid[i] && (peak < 0 || bins[i] > bins[peak])) {
        peak = i;
      }
    }
    if (peak < 0) peak = 0;
  }

  double peakMhz = startMhz + peak * stepMhz;
  int8_t peakRssi = bins[peak];
  int8_t floorRssi = rssiCnt > 0 ? (int8_t)(rssiSum / rssiCnt) : -105;

  // For direct fine sweeps (e.g. Fine Zoom +/-1 MHz @ 0.01), center on the
  // lobe centroid instead of the leftmost max bin.
  if (stepMhz <= 0.02) {
    peakMhz = centroidPeak(bins, binValid, n, startMhz, stepMhz,
                           peak, peakRssi);
  }

  // Stage 2: gap-proof 2-tier fine zoom around any real peak above noise:
  //   Tier A: +/-span @ 0.05 MHz (135 kHz BW, 16 ms peak-hold, centroid)
  //   Tier B: +/-0.12 MHz @ 0.01 MHz (58 kHz BW, 20 ms peak-hold, centroid)
  // Guard: never overwrite a strong coarse peak if the button was released.
  bool zoomed = false;
  bool strongPeak = useDelta
                        ? (bestDelta >= 12 && peakRssi > -85)
                        : (peakRssi > -85 && (peakRssi - floorRssi) >= 10);
  if (stepMhz > 0.02 && strongPeak) {
    double bandMin = (peakMhz >= 387.0) ? 387.0 : 300.0;
    double bandMax = (peakMhz >= 387.0) ? 464.0 : 348.5;

    auto zoomPass = [&](double center, double span, double zStep, double bw,
                        int dwell, double& outF, int8_t& outR) {
      double zStart = center - span;
      double zEnd   = center + span;
      if (zStart < bandMin) zStart = bandMin;
      if (zEnd > bandMax)   zEnd   = bandMax;
      g_radio.setRxBandwidth(bw);
      int fn = (int)((zEnd - zStart) / zStep) + 1;
      if (fn > MAX_BINS) fn = MAX_BINS;
      static int8_t zBins[MAX_BINS];
      static bool zValid[MAX_BINS];
      for (int i = 0; i < fn; i++) {
        double f = zStart + i * zStep;
        if ((notchSpurs && isBoardSpur(f)) || !g_radio.setFrequency(f)) {
          zBins[i] = -127;
          zValid[i] = false;
          continue;
        }
        zBins[i] = samplePeakRssi(dwell);
        zValid[i] = true;
      }
      int zIdx = 0;
      outF = centroidPeak(zBins, zValid, fn, zStart, zStep, zIdx, outR);
    };

    double midF = peakMhz;
    int8_t midR = -127;
    double spanA = stepMhz < 0.35 ? 0.35 : (stepMhz > 0.50 ? 0.50 : stepMhz);
    zoomPass(peakMhz, spanA, 0.05, 135.0, 16, midF, midR);
    if (midR >= peakRssi - 12 && midR > -85) {
      double fineF = midF;
      int8_t fineR = -127;
      zoomPass(midF, 0.12, 0.01, 58.0, 20, fineF, fineR);
      if (fineR >= midR - 12 && fineR > -85) {
        peakMhz = fineF;
        peakRssi = fineR;
        zoomed = true;
      }
      else {
        peakMhz = midF;
        peakRssi = midR;
        zoomed = true;
      }
    }
  }

  // Multi-pass stabilization during continuous sweep: average consecutive hits
  // in the same cluster (within +/-0.35 MHz), ignore 1-pass glitches while held,
  // and apply a 0.02 MHz deadband so the tuned frequency sits rock-steady.
  if (cont) {
    double rawPeak = peakMhz;
    if (cont->lockHits == 0 ||
        (cont->quietPasses >= 2 && fabs(rawPeak - cont->smoothPeak) > 0.35)) {
      cont->smoothPeak = rawPeak;
      cont->lockHits = 1;
      cont->candHits = 0;
    }
    else if (fabs(rawPeak - cont->smoothPeak) <= 0.35) {
      cont->candHits = 0;
      cont->lockHits++;
      double alpha = 1.0 / (double)(cont->lockHits < 6 ? cont->lockHits : 6);
      cont->smoothPeak += alpha * (rawPeak - cont->smoothPeak);
    }
    else {
      if (cont->candHits > 0 && fabs(rawPeak - cont->candPeak) <= 0.35) {
        cont->smoothPeak = 0.5 * (cont->candPeak + rawPeak);
        cont->lockHits = 2;
        cont->candHits = 0;
        cont->lastPeak = 0.0;  // force update to confirmed new frequency
      }
      else {
        cont->candPeak = rawPeak;
        cont->candHits = 1;
      }
    }
    cont->quietPasses = 0;
    double quantized = round(cont->smoothPeak * 100.0) / 100.0;
    if (cont->lastPeak <= 0.0 || fabs(quantized - cont->lastPeak) >= 0.02) {
      cont->lastPeak = quantized;
    }
    peakMhz = cont->lastPeak;
  }

  g_radio.restoreRxTuning();
  g_radio.setFrequency(peakMhz);
  xSemaphoreTake(g_statusMutex, portMAX_DELAY);
  g_status.freqMhz = peakMhz;
  xSemaphoreGive(g_statusMutex);

  char msg[48];
  if (cont && cont->lockHits >= 2) {
    snprintf(msg, sizeof(msg), "sweep lock %.2f MHz (%d dBm, %ux)",
             peakMhz, (int)peakRssi, (unsigned)cont->lockHits);
  }
  else if (useDelta) {
    snprintf(msg, sizeof(msg), "sweep peak %.2f MHz (%d dBm, +%ddB)",
             peakMhz, (int)peakRssi, bestDelta);
  }
  else {
    snprintf(msg, sizeof(msg), "sweep peak %.2f MHz (%d dBm)",
             peakMhz, (int)peakRssi);
  }
  setLastAction(true, msg);
  if (g_tftActive) g_disp.showSweep(dispBins, n, startMhz, stepMhz, peak, peakMhz);
  Serial.printf("[sweep] %.2f-%.2f MHz step %.2f -> peak %.2f MHz (%d dBm%s)\n",
                startMhz, startMhz + (n - 1) * stepMhz, stepMhz, peakMhz,
                (int)peakRssi, zoomed ? ", 10 kHz centroid" : "");
  return peakMhz;
}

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
      if (ok) {
        snprintf(msg, sizeof(msg), "saved %s/%s", room, c.name);
      }
      else {
        const char* err = g_store.lastError();
        snprintf(msg, sizeof(msg), "%s",
                 (err && err[0]) ? err : "save failed");
      }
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
            int8_t wantTxp = Cc1101Radio::snapTxPower(app.txPowerSet ? app.txPower : 10);
            bool needTune =
                fabs(g_radio.frequency() - app.freqMhz) > 0.005 ||
                fabs(g_radio.drate() - app.drateKb) > 0.005 ||
                curMod != app.mod ||
                g_radio.txPower() != wantTxp ||
                (app.mod != 0 && fabs(g_radio.deviationKhz() - app.devKhz) > 0.5);
            if (needTune) {
              g_radio.setFrequency(app.freqMhz);
              g_radio.setModulation(Cc1101Radio::indexToMod(app.mod), app.devKhz);
              g_radio.setDrate(app.drateKb);
              g_radio.setTxPower(wantTxp);
              xSemaphoreTake(g_statusMutex, portMAX_DELAY);
              g_status.freqMhz = g_radio.frequency();
              g_status.drateKb = g_radio.drate();
              g_status.modulation = app.mod;
              g_status.deviationKhz = g_radio.deviationKhz();
              g_status.txPower = g_radio.txPower();
              xSemaphoreGive(g_statusMutex);
              Serial.printf("[send] auto-tuned to '%s/%s' (%.2f MHz @ %.4f kB %s, %d dBm)\n",
                            room, appName, app.freqMhz, app.drateKb,
                            Cc1101Radio::modName(app.mod), (int)wantTxp);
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
      g_sweepCont.lastPeak = 0.0;
      g_sweepCont.smoothPeak = 0.0;
      g_sweepCont.lockHits = 0;
      g_sweepCont.quietPasses = 0;
      g_sweepCont.candPeak = 0.0;
      g_sweepCont.candHits = 0;
      g_sweepCont.passes = 0;
      g_sweepCont.baseReady[0] = false;
      g_sweepCont.baseReady[1] = false;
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
      int8_t txp;
      loadRfSettings(f, d, mod, dev, txp);
      bool okF = g_radio.setFrequency(f);
      bool okM = g_radio.setModulation(Cc1101Radio::indexToMod(mod), dev);
      bool okD = g_radio.setDrate(d);
      g_radio.setTxPower(txp);
      xSemaphoreTake(g_statusMutex, portMAX_DELAY);
      if (okF) g_status.freqMhz = f;
      if (okM) {
        g_status.modulation = mod;
        g_status.deviationKhz = dev;
      }
      if (okD) g_status.drateKb = d;
      g_status.txPower = g_radio.txPower();
      xSemaphoreGive(g_statusMutex);
      setLastAction(okF && okM && okD, "settings applied");
      break;
    }

    case CMD_SET_MODULATION: {
      CC1101::Modulation mod = Cc1101Radio::indexToMod(c.modulation);
      double dev = c.deviationKhz > 0 ? c.deviationKhz : 25.0;
      bool ok = g_radio.setModulation(mod, dev);
      if (ok) {
        saveRfSettings(g_radio.frequency(), g_radio.drate(), c.modulation, dev,
                       g_radio.txPower());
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
  int8_t txp;
  loadRfSettings(f, d, mod, dev, txp);
  g_radio.setTxPower(txp);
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
  g_status.txPower = g_radio.txPower();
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
      int bandIdx = 0;
      if (g_sweepCont.allBands) {
        // Alternate the two legal CC1101 bands, one per pass.
        if (g_sweepCont.passes % 2 == 0) {
          s = 300.0; e = 348.5; stp = 0.5; bandIdx = 0;
        }
        else {
          s = 387.0; e = 464.0; stp = 0.5; bandIdx = 1;
        }
      }
      runSweep(s, e, stp, &g_sweepCont, bandIdx);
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
      saveRfSettings(g_radio.frequency(), best.drateKb, best.mod, best.devKhz,
                     g_radio.txPower());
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