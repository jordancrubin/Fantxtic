/*
app_state.h - Fantxtic
Shared cross-core command queue and radio status snapshots.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#pragma once
#include <Arduino.h>
#include "config.h"
#include "cc1101_radio.h"

// ============================================================================
// Shared state between the web task (core 0) and the radio task (loop, core 1).
//
// The web handlers NEVER touch SPI or the capture buffer. They enqueue
// commands onto g_cmdQueue; loop() drains and executes them. Status is a
// single-writer (loop) snapshot guarded by g_statusMutex.
// ============================================================================

enum RadioCmd : uint8_t {
  CMD_CAPTURE_START = 0,
  CMD_CAPTURE_CANCEL,
  CMD_CAPTURE_SAVE,    // commit the staged capture under `name`
  CMD_SEND,            // replay stored signal `name` (repeats==0 => stored)
  CMD_APPLY_SETTINGS,  // reload RF freq/drate/mod/dev from NVS and apply
  CMD_SET_MODULATION,  // switch demodulator: OOK / 2-FSK / GFSK (+ deviation)
  CMD_SWEEP,           // RSSI frequency sweep (spectrum view on the TFT)
  CMD_RADIO_TEST,      // CC1101 self-test: part/version registers + RSSI
  CMD_RATE_SCAN,       // auto-detect scan across modulation(s) x data rates
  CMD_RATE_SCAN_CANCEL,// cancel a running auto-detect scan
  CMD_SWEEP_CONT,      // continuous sweep: repeat passes, refresh TFT ~1/s
  CMD_SWEEP_CONT_STOP, // stop the continuous sweep, tune to last peak
  CMD_RFDEBUG,         // dump chip registers + live RXBYTES/RSSI series
  CMD_RXRAW,           // 5 s ungated raw-RX accumulation test (demodulator alive?)
  CMD_MQTT_RELOAD,     // reload MQTT config from NVS and reconnect
  CMD_MQTT_REPUBLISH,  // re-publish Home Assistant MQTT discovery configs
};

struct RadioCommand {
  uint8_t cmd;
  char name[SIG_MAX_NAME + 1];
  char room[SIG_MAX_ROOM + 1];
  char appliance[SIG_MAX_APPLIANCE + 1];
  uint8_t repeats;  // 0 = use the repeats stored with the signal
  double sweepStart, sweepEnd, sweepStep;  // CMD_SWEEP only
  uint8_t modulation;   // CMD_SET_MODULATION: 0=OOK, 1=2-FSK, 2=GFSK
                        // CMD_RATE_SCAN: bit0=allMods (1=OOK+2FSK+GFSK, 0=current mod),
                        //                bit1=autoApply (1=apply+save best if locked)
  double deviationKhz;  // CMD_SET_MODULATION: FSK deviation in kHz
};

// Snapshot written only by loop(); read by web handlers and the display.
struct RadioStatus {
  int captureState;      // 0 idle, 1 capturing, 2 complete, 3 overflow
  size_t capturedBytes;
  uint16_t capOverflows;  // non-fatal RX FIFO overflow recoveries
  int8_t capPeakRssi;     // strongest RSSI seen during this capture
  int8_t capGate;         // active RSSI trigger threshold (dBm)
  uint8_t capRepeatCount; // identical repeating frames found in capture (target >= 3)
  uint8_t capRepeatPct;   // % bit match across repeating frames
  uint16_t capPeriodBits; // fundamental repeating frame period in bits
  uint16_t capTrimOffset; // leading zero bytes before Frame 1
  char capHex[RF_MAX_PACKET_LEN * 2 + 1];  // full captured packet as hex
  uint8_t capMdmCfg2;
  uint8_t capPktCtrl0;
  uint8_t capMarc;        // MARCSTATE: 0x0D = RX
  uint8_t capRxb;         // RXBYTES at last poll
  uint16_t capResets;     // radio reset+reconfigure count (0 = healthy)
  uint32_t loopMs;        // millis() of last loop() iteration — heartbeat
  char lastAction[48];
  bool lastActionOk;
  double freqMhz;
  int8_t rssiDbm;         // live RX RSSI at the tuned frequency
  double drateKb;
  uint8_t modulation;     // 0=OOK, 1=2-FSK, 2=GFSK
  double deviationKhz;    // FSK deviation in kHz
  int8_t txPower;         // TX output power in dBm (-30..+10)
  int signalCount;
  uint8_t sweepCont;      // 1 while a continuous sweep is running
  bool mqttEnabled;
  bool mqttConnected;
  int mqttState;
};

extern QueueHandle_t g_cmdQueue;
extern RadioStatus g_status;
extern SemaphoreHandle_t g_statusMutex;

// Auto-detect (Modulation x Rate) scan snapshot (single-writer: loop; guarded
// by g_statusMutex).
struct RateScanResult {
  uint8_t mod;         // 0=OOK, 1=2-FSK, 2=GFSK
  double devKhz;
  double drateKb;
  uint16_t bytes;
  int8_t peakRssi;
  char hex[33];        // up to 16 active bytes as hex + NUL
  uint8_t score;       // 0..100 (>= RF_SCAN_LOCK_SCORE => locked)
  uint8_t repeatPct;   // 0..100 chance-corrected frame repeatability
  uint8_t onesPct;     // 0..100 % of '1' bits in active burst
  uint16_t periodBits; // detected repeating period in bits
  uint8_t shortRun;    // dominant shortest pulse width in bits
  char verdict[12];    // "LOCKED", "weak", "flat/FF", "flat/00", "noise", "no RF", "tone"
  uint8_t marc;
  uint8_t rxb;
  uint8_t mdm;
  int8_t baseline;
  uint16_t resets;
};

struct RateScanStatus {
  int state;           // 0 idle, 1 running, 2 done
  size_t done;         // candidates completed so far
  size_t total;        // total candidates in this scan
  uint8_t currentMod;  // modulation currently being sampled (0/1/2)
  double currentKb;    // rate currently being sampled
  int8_t liveRssi;     // RSSI at the current candidate
  size_t liveBytes;    // bytes accumulated at the current candidate
  size_t best;         // index into results[] of the highest-scoring candidate
  bool locked;         // true when results[best].score >= RF_SCAN_LOCK_SCORE
  bool autoApplied;    // true when scan auto-applied & saved the locked winner
  int8_t liveBaseline;
  uint8_t liveMarc;
  uint8_t liveRxb;
  uint8_t liveMdm;
  RateScanResult results[Cc1101Radio::MAX_SCAN_ITEMS];
};

extern RateScanStatus g_rateScan;

// Chip ground-truth dump (single-writer: loop; guarded by g_statusMutex).
extern Cc1101Radio::RfDebug g_rfDebug;
extern Cc1101Radio::RawRx g_rawRx;

// Direct GitHub Release OTA download/flash progress (guarded by g_statusMutex).
struct GithubOtaStatus {
  uint8_t state;      // 0=idle, 1=running, 2=done(rebooting), 3=error
  uint8_t pct;        // 0..100
  uint32_t written;   // bytes written so far
  uint32_t total;     // Content-Length (0 if unknown)
  char msg[64];
};

// Thread-safe helpers (callable from the web task).
bool enqueueCommand(uint8_t cmd, const char* name = "", uint8_t repeats = 0,
                    double sweepStart = 0, double sweepEnd = 0,
                    double sweepStep = 0, uint8_t modulation = 0,
                    double deviationKhz = 0, const char* room = "",
                    const char* appliance = "");
void readStatus(RadioStatus& out);
void readGithubOta(GithubOtaStatus& out);
bool startGithubOta(const char* url, char* errOut, size_t errSize);
void scheduleReboot(uint32_t delayMs = 600);
void scheduleFactoryReset(uint32_t delayMs = 600);
