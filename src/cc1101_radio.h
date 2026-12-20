/*
cc1101_radio.h - Fantxtic
CC1101 raw-FIFO capture, replay, sweep, and auto-detect radio driver.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#pragma once
#include <Arduino.h>
#include <cc1101.h>
#include "config.h"

// Raw-FIFO record/replay wrapper around the CC1101 library.
//
// Capture: raw (no preamble/sync, no CRC, infinite packet length) with
// adaptive RSSI carrier-detect + hangover window so OOK '0' bits (carrier off)
// inside a burst are preserved instead of flushed away. Bytes are drained from
// the RX FIFO safely (TI errata SWRZ020E double-read RXBYTES, leave 1 byte in
// FIFO while staying in RX, never issue SFRX in RX).
//
// Replay: fixed-length packet mode, raw bytes, repeated N times with a small
// gap. Remotes normally repeat the packet several times, so replaying a
// burst maximizes the chance the fan receiver accepts it.
//
// All methods must be called from a single task (loop() on core 1).
class Cc1101Radio {
public:
  enum class CaptureState : uint8_t {
    IDLE = 0,
    CAPTURING,
    COMPLETE,   // packet fully captured, buffer holds it
    OVERFLOW,   // RX FIFO overflowed — capture is garbage, restart
  };

  static const size_t MAX_SCAN_ITEMS = 24;

  // Modulation index used across API / NVS / scanner:
  //   0 = OOK/ASK, 1 = 2-FSK, 2 = GFSK
  static uint8_t modToIndex(CC1101::Modulation m) {
    if (m == CC1101::MOD_2FSK) return 1;
    if (m == CC1101::MOD_GFSK) return 2;
    return 0;
  }
  static CC1101::Modulation indexToMod(uint8_t idx) {
    if (idx == 1) return CC1101::MOD_2FSK;
    if (idx == 2) return CC1101::MOD_GFSK;
    return CC1101::MOD_ASK_OOK;
  }
  static const char* modName(uint8_t idx) {
    if (idx == 1) return "2-FSK";
    if (idx == 2) return "GFSK";
    return "OOK";
  }

  struct Pins {
    int8_t sck  = PIN_CC_SCK;
    int8_t miso = PIN_CC_MISO;
    int8_t mosi = PIN_CC_MOSI;
    int8_t csn  = PIN_CC_CSN;
    int8_t gdo0 = PIN_CC_GDO0;  // -1 = unused
    bool tftEnabled = true;
  };

  static void loadPins(Pins& out);
  static bool savePins(const Pins& p);
  static bool validatePins(const Pins& p, String& errOut);
  static bool pinsOverlapTft(const Pins& p);

  bool begin(double freqMhz, double drateKb,
             CC1101::Modulation mod = CC1101::MOD_ASK_OOK,
             double devKhz = 25.0,
             const Pins* pins = nullptr);

  bool setFrequency(double freqMhz);
  bool setDrate(double drateKb);
  double frequency() const { return freqMhz_; }
  double drate() const { return drateKb_; }

  // --- modulation ----------------------------------------------------------
  // Switch the demodulator. OOK/ASK is the default; 2-FSK/GFSK are needed for
  // remotes that use frequency-shift keying (an FSK signal read in OOK mode
  // yields a constant carrier: RSSI responds but the FIFO fills with 0xFF).
  // devKhz only applies to FSK modes. Must be called from loop().
  bool setModulation(CC1101::Modulation mod, double devKhz);
  CC1101::Modulation modulation() const { return mod_; }
  double deviationKhz() const { return devKhz_; }

  // --- transmit power ------------------------------------------------------
  // CC1101 PATABLE steps: -30, -20, -15, -10, 0, +5, +7, +10 dBm (default +10).
  static int8_t snapTxPower(int8_t dbm);
  void setTxPower(int8_t dbm);
  int8_t txPower() const { return txPower_; }

  // --- capture -------------------------------------------------------------
  void startCapture();
  void stopCapture();
  // Drain the RX FIFO. Call from loop() as often as possible.
  // Returns true when the capture finished (COMPLETE or OVERFLOW).
  bool pollCapture();
  CaptureState captureState() const { return capState_; }
  size_t capturedLen() const { return capLen_; }
  const uint8_t* capturedData() const { return capBuf_; }
  uint16_t capOverflows() const { return capOverflows_; }
  int8_t capPeakRssi() const { return capPeakRssi_; }
  uint8_t capMdmCfg2() const { return capMdmCfg2_; }
  uint8_t capPktCtrl0() const { return capPktCtrl0_; }
  uint8_t capMarc() const { return capMarc_; }
  uint8_t capRxb() const { return capRxb_; }
  int8_t capBaseline() const { return capBaseline_; }
  int8_t capGate() const {
    return (capBaseline_ != -128) ? (int8_t)(capBaseline_ + RF_GATE_MARGIN_DB)
                                  : RF_CAPTURE_RSSI_GATE;
  }
  uint16_t capResets() const { return capResets_; }
  // Repeating-frame verification on the completed capture buffer:
  uint8_t capRepeatCount() const { return capRepeatCount_; }  // identical copies found (target >= 3)
  uint8_t capRepeatPct() const { return capRepeatPct_; }      // % match across copies
  uint16_t capPeriodBits() const { return capPeriodBits_; }   // fundamental frame length in bits
  uint16_t capTrimOffset() const { return capTrimOffset_; }   // leading zero bytes before frame 1

  // --- auto-detect (modulation x data-rate) scan ---------------------------
  // Cycles through (modulation, deviation, data-rate) candidates while the
  // user holds/presses a remote button. Captures up to RF_SCAN_BUF_LEN bytes
  // per candidate and scores each buffer using bit balance, transitions,
  // chance-corrected bit-level autocorrelation (repeating frame detection),
  // and pulse-width rate fit so the app automatically identifies when real
  // readable data is flowing.
  struct ScanCandidate {
    uint8_t mod;      // 0=OOK, 1=2-FSK, 2=GFSK
    double devKhz;    // FSK deviation (ignored for OOK)
    double drateKb;
  };

  struct ScanResult {
    uint8_t mod;
    double devKhz;
    double drateKb;
    uint16_t bytes;
    int8_t peakRssi;
    uint8_t data[16];
    uint8_t dataLen;
    // Signal quality analysis:
    uint8_t score;       // 0..100 (>= RF_SCAN_LOCK_SCORE => locked!)
    uint8_t repeatPct;   // 0..100 chance-corrected frame repeatability (kappa)
    uint8_t onesPct;     // 0..100 % of '1' bits in active burst
    uint16_t periodBits; // detected repeating frame length in bits (0 if none)
    uint8_t shortRun;    // dominant shortest pulse width in bits
    char verdict[12];    // "LOCKED", "weak", "flat/FF", "flat/00", "noise", "no RF", "tone"
    // Diagnostics recorded at window end:
    uint8_t marc;
    uint8_t rxb;
    uint8_t mdm;
    int8_t baseline;
    uint16_t resets;
  };

  void startAutoScan(const ScanCandidate* items, size_t n, uint32_t windowMs,
                     bool autoApply = true);
  void cancelRateScan();
  bool rateScanRunning() const { return scanState_ == ScanState::RUNNING; }
  // Call from loop() as often as possible. Returns true once on completion.
  bool pollRateScan();
  int scanStateInt() const { return (int)scanState_; }  // 0 idle, 1 running, 2 done
  size_t scanDone() const { return scanResultCount_; }
  size_t scanTotal() const { return scanItemCount_; }
  double scanCurrentRate() const {
    return scanIdx_ < scanItemCount_ ? scanItems_[scanIdx_].drateKb : 0;
  }
  uint8_t scanCurrentMod() const {
    return scanIdx_ < scanItemCount_ ? scanItems_[scanIdx_].mod : modToIndex(mod_);
  }
  int8_t scanLiveRssi() const { return scanLiveRssi_; }
  size_t scanLiveBytes() const { return scanLen_; }
  size_t scanBest() const { return scanBest_; }
  bool scanLocked() const {
    return scanResultCount_ > 0 &&
           scanResults_[scanBest_].score >= RF_SCAN_LOCK_SCORE;
  }
  bool scanAutoApply() const { return scanAutoApply_; }
  int8_t scanBaseline() const { return scanBaseline_; }
  uint8_t scanMarc() const { return scanMarc_; }
  uint8_t scanRxb() const { return scanRxb_; }
  uint8_t scanMdm() const { return scanMdm_; }
  uint16_t scanWindowResets() const {
    return (uint16_t)(capResets_ - resetsAtWindowStart_);
  }
  const ScanResult& scanResult(size_t i) const { return scanResults_[i]; }

  // --- replay --------------------------------------------------------------
  // Blocking. Refuses (returns false) while a capture is in progress.
  bool send(const uint8_t* data, size_t len, uint8_t repeats);

  // RSSI sweep support (loop task only).
  int8_t readRssiDbm();            // raw RSSI register in dBm; valid while in RX
  void enterRx();                  // IDLE -> flush -> RX
  void setRxBandwidth(double khz); // temporarily change channel filter for sweep
  void restoreRxTuning();          // restore normal RX BW + AGC for active mod/rate

  // Self-test: read PARTNUM/VERSION identity registers + live RSSI.
  bool selfTest(uint8_t& partnum, uint8_t& version, int8_t& rssiDbm);

  // --- debug dump -----------------------------------------------------------
  struct RfDebug {
    bool valid;
    uint32_t atMs;
    uint8_t partnum, version, marc;
    uint8_t pktlen, pktctrl0, pktctrl1;
    uint8_t mdmcfg1, mdmcfg2, mdmcfg3, mdmcfg4, deviatn;
    uint8_t agcctrl0, agcctrl1, agcctrl2;
    uint8_t mcsm0, mcsm1, mcsm2;
    uint8_t freq2, freq1, freq0, fsctrl1, fsctrl0;
    int8_t freqest;
    uint8_t lqi, pktstatus, iocfg0, patable0;
    uint8_t rxbSeries[12];
    int8_t rssiSeries[12];
    uint8_t fifoN;
    uint8_t fifoFirst[8];
  };
  bool debugSample(RfDebug& out);

  // --- raw RX accumulation test ---------------------------------------------
  struct RawRx {
    bool valid;
    uint32_t atMs;
    uint32_t durationMs;
    uint16_t samples;
    uint8_t maxRxb;
    uint16_t nonzeroSamples;
    int8_t rssiMin, rssiMax;
    uint8_t marc, mdmcfg2, pktctrl0;
    uint8_t rxbSeries[16];
    int8_t rssiSeries[16];
  };
  bool rawRxTest(uint32_t durationMs, RawRx& out);

private:
  bool setStateSafe(uint8_t strobe, uint8_t expectedMarc, const char* what);
  bool recoverRadio();
  void applyRxTuning(CC1101::Modulation mod, double drateKb);
  void configMarqueeRx();
  void applyMarqueeRegs();
  bool setModAndRateIdle(CC1101::Modulation mod, double devKhz, double drateKb);
  // Safe RXBYTES read (TI errata SWRZ020E: read until two consecutive values
  // match). Bit 7 (0x80) = RXFIFO_OVERFLOW, bits 6:0 (0x7F) = NUM_RXBYTES.
  uint8_t readRxBytesSafe();
  // Drain bytes from the RX FIFO while staying in RX (never issues SFRX in RX;
  // leaves 1 byte behind per SWRZ020E unless allowEmpty is true). If dst is
  // nullptr, bytes are read and discarded. Returns number of bytes read.
  size_t drainFifoInRx(uint8_t* dst, size_t maxTake, uint8_t rxBytesReg);
  // Recover from RXFIFO_OVERFLOW (MARCSTATE 0x11 or rx&0x80): SFRX -> RX.
  bool recoverRxOverflow();
  void beginScanItem();
  static void scoreScanBuffer(const uint8_t* buf, size_t len, int8_t peakRssi,
                              int8_t baseline, ScanResult& out);
  void verifyCapture();

  // Constructed in begin() using runtime GPIO pins loaded from NVS.
  CC1101::Radio* radioPtr_ = nullptr;
  CC1101::Radio& radio() { return *radioPtr_; }
  Pins pins_{};
  double freqMhz_ = RF_DEFAULT_FREQ_MHZ;
  double drateKb_ = RF_DEFAULT_DRATE_KB;
  CC1101::Modulation mod_ = CC1101::MOD_ASK_OOK;
  double devKhz_ = 25.0;  // FSK deviation (kHz); ignored in OOK mode
  int8_t txPower_ = 10;   // TX output power in dBm (-30..+10)
  CaptureState capState_ = CaptureState::IDLE;
  uint8_t capBuf_[RF_MAX_PACKET_LEN];
  size_t capLen_ = 0;
  bool capBurstActive_ = false;
  uint8_t capHits_ = 0;
  uint32_t capLastCarrierMs_ = 0;
  uint32_t capStartMs_ = 0;
  uint16_t capOverflows_ = 0;
  int8_t capPeakRssi_ = -128;
  uint8_t capMdmCfg2_ = 0;
  uint8_t capPktCtrl0_ = 0;
  uint8_t capMarc_ = 0;
  uint8_t capRxb_ = 0;
  uint16_t capResets_ = 0;
  int8_t capBaseline_ = -128;
  uint8_t capRepeatCount_ = 0;
  uint8_t capRepeatPct_ = 0;
  uint16_t capPeriodBits_ = 0;
  uint16_t capTrimOffset_ = 0;

  // Auto-detect scan state (loop task only).
  enum class ScanState : uint8_t { IDLE = 0, RUNNING, DONE };
  ScanState scanState_ = ScanState::IDLE;
  ScanCandidate scanItems_[MAX_SCAN_ITEMS];
  size_t scanItemCount_ = 0;
  size_t scanIdx_ = 0;
  size_t scanResultCount_ = 0;
  size_t scanBest_ = 0;
  bool scanAutoApply_ = true;
  uint32_t scanWindowMs_ = RF_SCAN_WINDOW_MS;
  uint32_t scanItemStartMs_ = 0;
  uint8_t scanBuf_[RF_SCAN_BUF_LEN];
  size_t scanLen_ = 0;
  bool scanBurstActive_ = false;
  bool scanBurstSeen_ = false;
  uint32_t scanLastCarrierMs_ = 0;
  int8_t scanPeak_ = -128;
  int8_t scanLiveRssi_ = -128;
  int8_t scanBaseline_ = -128;
  uint8_t scanMarc_ = 0;
  uint8_t scanRxb_ = 0;
  uint8_t scanMdm_ = 0;
  uint16_t resetsAtWindowStart_ = 0;
  ScanResult scanResults_[MAX_SCAN_ITEMS];
  // Snapshot of the radio's configured settings before scan began, so
  // cancelRateScan() or an unlocked scan restores them faithfully.
  CC1101::Modulation preScanMod_ = CC1101::MOD_ASK_OOK;
  double preScanDevKhz_ = 25.0;
  double preScanDrateKb_ = RF_DEFAULT_DRATE_KB;
};
