/*
cc1101_radio.cpp - Fantxtic
CC1101 raw-FIFO capture, replay, sweep, and auto-detect radio driver.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#include "cc1101_radio.h"
#include <Preferences.h>
#include <cstring>

static bool isValidEsp32Gpio(int8_t pin, bool allowInputOnly) {
  if (pin < 0 || pin > 39) return false;
  if (pin >= 6 && pin <= 11) return false;       // internal SPI flash
  if (pin == 20 || pin == 24 || pin == 28 ||
      pin == 29 || pin == 30 || pin == 31 ||
      pin == 37 || pin == 38) return false;      // non-existent on ESP32
  if (!allowInputOnly && (pin == 34 || pin == 35 || pin == 36 || pin == 39)) {
    return false;                                // input-only pins
  }
  return true;
}

bool Cc1101Radio::validatePins(const Pins& p, String& errOut) {
  if (!isValidEsp32Gpio(p.sck, false))  { errOut = "invalid SCK GPIO";  return false; }
  if (!isValidEsp32Gpio(p.miso, true))  { errOut = "invalid MISO GPIO"; return false; }
  if (!isValidEsp32Gpio(p.mosi, false)) { errOut = "invalid MOSI GPIO"; return false; }
  if (!isValidEsp32Gpio(p.csn, false))  { errOut = "invalid CSN GPIO";  return false; }
  if (p.gdo0 != -1 && !isValidEsp32Gpio(p.gdo0, true)) {
    errOut = "invalid GDO0 GPIO (use -1 for unused)";
    return false;
  }
  int8_t used[5] = {p.sck, p.miso, p.mosi, p.csn, p.gdo0};
  for (int i = 0; i < 5; i++) {
    if (used[i] < 0) continue;
    for (int j = i + 1; j < 5; j++) {
      if (used[j] == used[i]) {
        errOut = "duplicate GPIO pin assignment";
        return false;
      }
    }
  }
  return true;
}

bool Cc1101Radio::pinsOverlapTft(const Pins& p) {
  static const int8_t tftPins[] = {
      PIN_TFT_SCLK, PIN_TFT_MOSI, PIN_TFT_CS, PIN_TFT_DC,
      PIN_TFT_RST,  PIN_TFT_BL,   PIN_TFT_PANEL_PWR};
  int8_t used[5] = {p.sck, p.miso, p.mosi, p.csn, p.gdo0};
  for (int8_t u : used) {
    if (u < 0) continue;
    for (int8_t t : tftPins) {
      if (u == t) return true;
    }
  }
  return false;
}

void Cc1101Radio::loadPins(Pins& out) {
  out = Pins{};
  Preferences prefs;
  if (prefs.begin("pins", true)) {
    out.sck  = prefs.getChar("sck",  PIN_CC_SCK);
    out.miso = prefs.getChar("miso", PIN_CC_MISO);
    out.mosi = prefs.getChar("mosi", PIN_CC_MOSI);
    out.csn  = prefs.getChar("csn",  PIN_CC_CSN);
    out.gdo0 = prefs.getChar("gdo0", PIN_CC_GDO0);
    out.tftEnabled = prefs.getBool("tft", true);
    prefs.end();
  }
  String err;
  if (!validatePins(out, err)) {
    Serial.printf("[radio] NVS pins invalid (%s) — falling back to defaults\n",
                  err.c_str());
    out = Pins{};
  }
}

bool Cc1101Radio::savePins(const Pins& p) {
  String err;
  if (!validatePins(p, err)) return false;
  Preferences prefs;
  if (!prefs.begin("pins", false)) return false;
  prefs.putChar("sck",  p.sck);
  prefs.putChar("miso", p.miso);
  prefs.putChar("mosi", p.mosi);
  prefs.putChar("csn",  p.csn);
  prefs.putChar("gdo0", p.gdo0);
  prefs.putBool("tft",  p.tftEnabled);
  prefs.end();
  return true;
}

bool Cc1101Radio::begin(double freqMhz, double drateKb,
                        CC1101::Modulation mod, double devKhz,
                        const Pins* pins) {
  if (pins) pins_ = *pins;
  else loadPins(pins_);

  if (radioPtr_) {
    delete radioPtr_;
    radioPtr_ = nullptr;
  }
  uint8_t gdo0Pin = pins_.gdo0 < 0 ? PIN_UNUSED : (uint8_t)pins_.gdo0;
  radioPtr_ = new CC1101::Radio((uint8_t)pins_.csn, (uint8_t)pins_.sck,
                                (uint8_t)pins_.miso, (uint8_t)pins_.mosi,
                                gdo0Pin, PIN_UNUSED);

  freqMhz_ = freqMhz;
  drateKb_ = drateKb;
  mod_ = mod;
  devKhz_ = devKhz > 0 ? devKhz : 25.0;

  Serial.printf("[radio] CC1101 pins: SCK=%d MISO=%d MOSI=%d CSN=%d GDO0=%d\n",
                (int)pins_.sck, (int)pins_.miso, (int)pins_.mosi,
                (int)pins_.csn, (int)pins_.gdo0);
  auto st = radioPtr_->begin(mod_, freqMhz_, drateKb_);
  if (st != CC1101::STATUS_OK) {
    Serial.printf("[radio] begin failed: status=%d\n", (int)st);
    return false;
  }
  radioPtr_->setOutputPower(txPower_);  // default max (+10 dBm); begin() defaults to 0
  radioPtr_->setCrc(false);       // raw bytes in/out — no CRC appended/checked
  if (mod_ == CC1101::MOD_2FSK || mod_ == CC1101::MOD_GFSK) {
    radioPtr_->setFrequencyDeviation(devKhz_);
  }
  applyRxTuning(mod_, drateKb_);
  Serial.printf("[radio] CC1101 ready: %.3f MHz, %.4f kBaud (%s, dev %.1f kHz)\n",
                freqMhz_, drateKb_, modName(modToIndex(mod_)), devKhz_);
  return true;
}

int8_t Cc1101Radio::snapTxPower(int8_t dbm) {
  if (dbm <= -30) return -30;
  if (dbm <= -20) return -20;
  if (dbm <= -15) return -15;
  if (dbm <= -10) return -10;
  if (dbm <= 0)   return 0;
  if (dbm <= 5)   return 5;
  if (dbm <= 7)   return 7;
  return 10;
}

void Cc1101Radio::setTxPower(int8_t dbm) {
  txPower_ = snapTxPower(dbm);
  if (!radioPtr_) return;
  setStateSafe(CC1101_CMD_IDLE, 0x01, "txp->IDLE");
  radioPtr_->setOutputPower(txPower_);
}

void Cc1101Radio::setRxBandwidth(double khz) {
  if (!radioPtr_) return;
  setStateSafe(CC1101_CMD_IDLE, 0x01, "bw->IDLE");
  radioPtr_->setRxBandwidth(khz);
}

void Cc1101Radio::restoreRxTuning() {
  if (!radioPtr_) return;
  setStateSafe(CC1101_CMD_IDLE, 0x01, "restore->IDLE");
  applyRxTuning(mod_, drateKb_);
}

void Cc1101Radio::applyRxTuning(CC1101::Modulation mod, double drateKb) {
  // 203 kHz RX channel filter (+/-101 kHz) gives generous tolerance for cheap
  // SAW/LC remote frequency drift (e.g. 303.875-304.25 MHz fan remotes) while
  // keeping the noise floor well below the 16 dB adaptive capture gate.
  if (mod == CC1101::MOD_ASK_OOK) {
    radioPtr_->setRxBandwidth(drateKb > 19.2 ? 232.0 : 203.0);
    // TI DN022 OOK AGC tuning:
    //   AGCCTRL2 = 0x04: full LNA/DVGA gain, 33 dB MAGN_TARGET
    //   AGCCTRL1 = 0x00: LNA priority = 0 (DN022 OOK recommendation)
    //   AGCCTRL0 = 0x90: 4 dB OOK decision boundary (bits 1:0 = 00). Using
    //   8 dB (0x91) fails to slice weaker 304 MHz signals on 433 MHz modules
    //   when SNR is 7-14 dB, outputting continuous 0xFF.
    radioPtr_->writeReg(CC1101_REG_AGCCTRL2, 0x04);
    radioPtr_->writeReg(CC1101_REG_AGCCTRL1, 0x00);
    radioPtr_->writeReg(CC1101_REG_AGCCTRL0, 0x90);
  }
  else {
    // FSK/GFSK: Carson's rule BW >= drate + 2*dev + freq_offset.
    radioPtr_->setRxBandwidth(drateKb > 19.2 ? 203.0 : 135.0);
    radioPtr_->writeReg(CC1101_REG_AGCCTRL2, 0x03);
    radioPtr_->writeReg(CC1101_REG_AGCCTRL1, 0x40);
    radioPtr_->writeReg(CC1101_REG_AGCCTRL0, 0x91);
  }
}

bool Cc1101Radio::setModulation(CC1101::Modulation mod, double devKhz) {
  if (!setStateSafe(CC1101_CMD_IDLE, 0x01, "mod->IDLE")) return false;
  radioPtr_->setModulation(mod);
  if (mod == CC1101::MOD_2FSK || mod == CC1101::MOD_GFSK) {
    if (radioPtr_->setFrequencyDeviation(devKhz) != CC1101::STATUS_OK) return false;
  }
  mod_ = mod;
  devKhz_ = devKhz;
  applyRxTuning(mod_, drateKb_);
  Serial.printf("[radio] modulation -> %s (dev %.1f kHz)\n",
                modName(modToIndex(mod)), devKhz);
  return true;
}

int8_t Cc1101Radio::readRssiDbm() {
  // Raw RSSI register (updated continuously while in RX).
  // CC1101 scaling: dBm = (raw / 2) - 74.
  int8_t raw = (int8_t)radioPtr_->readReg(CC1101_REG_RSSI);
  return (raw / 2) - 74;
}

uint8_t Cc1101Radio::readRxBytesSafe() {
  // TI CC1101 errata SWRZ020E: status registers updated asynchronously by the
  // demodulator can glitch on a single SPI read; read until two consecutive
  // reads match. Bit 7 (0x80) = RXFIFO_OVERFLOW, bits 6:0 (0x7F) = NUM_RXBYTES.
  uint8_t a = radioPtr_->readReg(CC1101_REG_RXBYTES);
  for (uint8_t i = 0; i < 6; i++) {
    uint8_t b = radioPtr_->readReg(CC1101_REG_RXBYTES);
    if (a == b) return a;
    a = b;
  }
  return a;
}

size_t Cc1101Radio::drainFifoInRx(uint8_t* dst, size_t maxTake,
                                  uint8_t rxBytesReg) {
  uint8_t n = rxBytesReg & 0x7F;
  // Per SWRZ020E: while actively in RX, never empty the very last byte from
  // the RX FIFO or it may be duplicated. Keep 1 byte in FIFO while in RX.
  if (n <= 1) return 0;
  size_t avail = (size_t)(n - 1);
  if (dst == nullptr) {
    uint8_t trash[64];
    if (avail > sizeof(trash)) avail = sizeof(trash);
    radioPtr_->readRegBurst(CC1101_REG_FIFO, trash, avail);
    return avail;
  }
  size_t take = avail < maxTake ? avail : maxTake;
  if (take > 0) {
    radioPtr_->readRegBurst(CC1101_REG_FIFO, dst, take);
  }
  // If more bytes remain than dst had room for, discard the excess so FIFO
  // doesn't overflow.
  size_t extra = avail - take;
  if (extra > 0) {
    uint8_t trash[64];
    if (extra > sizeof(trash)) extra = sizeof(trash);
    radioPtr_->readRegBurst(CC1101_REG_FIFO, trash, extra);
  }
  return take;
}

bool Cc1101Radio::recoverRxOverflow() {
  // Datasheet Table 42: SFRX is legal in IDLE or RXFIFO_OVERFLOW (0x11) and
  // leaves the chip in IDLE (0x01). Must explicitly strobe SRX to resume RX.
  uint8_t marc = radioPtr_->readReg(CC1101_REG_MARCSTATE);
  if (marc != 0x01 && marc != 0x11) {
    setStateSafe(CC1101_CMD_IDLE, 0x01, "ovf->IDLE");
  }
  radioPtr_->sendCmd(CC1101_CMD_FRX);
  return setStateSafe(CC1101_CMD_RX, 0x0D, "ovf->RX");
}

bool Cc1101Radio::recoverRadio() {
  Serial.println("[radio] recovering: reset strobe + reconfigure");
  capResets_++;
  radioPtr_->sendCmd(CC1101_CMD_RES);
  delay(10);
  auto st = radioPtr_->begin(mod_, freqMhz_, drateKb_);
  if (st != CC1101::STATUS_OK) {
    Serial.printf("[radio] recovery begin failed: status=%d\n", (int)st);
    return false;
  }
  radioPtr_->setOutputPower(txPower_);
  radioPtr_->setCrc(false);
  if (mod_ == CC1101::MOD_2FSK || mod_ == CC1101::MOD_GFSK) {
    radioPtr_->setFrequencyDeviation(devKhz_);
  }
  applyRxTuning(mod_, drateKb_);
  Serial.println("[radio] recovery done");
  return true;
}

bool Cc1101Radio::setStateSafe(uint8_t strobe, uint8_t expectedMarc,
                               const char* what) {
  radioPtr_->sendCmd(strobe);
  uint32_t deadline = millis() + 150;
  uint8_t marc = 0xFF;
  while ((int32_t)(millis() - deadline) < 0) {
    marc = radioPtr_->readReg(CC1101_REG_MARCSTATE);
    if (marc == expectedMarc) return true;
    delayMicroseconds(200);
  }
  Serial.printf("[radio] %s TIMEOUT: MARCSTATE=0x%02X want 0x%02X\n", what,
                marc, expectedMarc);
  return recoverRadio();
}

void Cc1101Radio::enterRx() {
  // Datasheet Table 42: only issue SFRX in IDLE (0x01) or RXFIFO_OVERFLOW
  // (0x11). If already in RX (0x0D) and not overflowed, no need to re-strobe
  // IDLE/FRX unless caller explicitly wants a clean RX entry.
  uint8_t marc = radioPtr_->readReg(CC1101_REG_MARCSTATE);
  if (marc == 0x0D) return;
  if (marc != 0x01 && marc != 0x11) {
    setStateSafe(CC1101_CMD_IDLE, 0x01, "enterRx->IDLE");
  }
  radioPtr_->sendCmd(CC1101_CMD_FRX);
  setStateSafe(CC1101_CMD_RX, 0x0D, "enterRx->RX");
}

bool Cc1101Radio::selfTest(uint8_t& partnum, uint8_t& version, int8_t& rssiDbm) {
  partnum = radioPtr_->readReg(CC1101_REG_PARTNUM);  // expect 0x00
  version = radioPtr_->readReg(CC1101_REG_VERSION);  // expect 0x14 (or 0x04 legacy)
  enterRx();
  delay(3);  // let the RSSI estimator settle
  rssiDbm = readRssiDbm();
  return partnum == CC1101_PARTNUM &&
         (version == CC1101_VERSION || version == CC1101_VERSION_LEGACY);
}

bool Cc1101Radio::debugSample(RfDebug& out) {
  memset(&out, 0, sizeof(out));
  out.partnum   = radioPtr_->readReg(CC1101_REG_PARTNUM);
  out.version   = radioPtr_->readReg(CC1101_REG_VERSION);
  out.marc      = radioPtr_->readReg(CC1101_REG_MARCSTATE);
  out.pktlen    = radioPtr_->readReg(CC1101_REG_PKTLEN);
  out.pktctrl0  = radioPtr_->readReg(CC1101_REG_PKTCTRL0);
  out.pktctrl1  = radioPtr_->readReg(CC1101_REG_PKTCTRL1);
  out.mdmcfg1   = radioPtr_->readReg(CC1101_REG_MDMCFG1);
  out.mdmcfg2   = radioPtr_->readReg(CC1101_REG_MDMCFG2);
  out.mdmcfg3   = radioPtr_->readReg(CC1101_REG_MDMCFG3);
  out.mdmcfg4   = radioPtr_->readReg(CC1101_REG_MDMCFG4);
  out.deviatn   = radioPtr_->readReg(CC1101_REG_DEVIATN);
  out.agcctrl0  = radioPtr_->readReg(CC1101_REG_AGCCTRL0);
  out.agcctrl1  = radioPtr_->readReg(CC1101_REG_AGCCTRL1);
  out.agcctrl2  = radioPtr_->readReg(CC1101_REG_AGCCTRL2);
  out.mcsm0     = radioPtr_->readReg(CC1101_REG_MCSM0);
  out.mcsm1     = radioPtr_->readReg(CC1101_REG_MCSM1);
  out.mcsm2     = radioPtr_->readReg(CC1101_REG_MCSM2);
  out.freq2     = radioPtr_->readReg(CC1101_REG_FREQ2);
  out.freq1     = radioPtr_->readReg(CC1101_REG_FREQ1);
  out.freq0     = radioPtr_->readReg(CC1101_REG_FREQ0);
  out.fsctrl1   = radioPtr_->readReg(CC1101_REG_FSCTRL1);
  out.fsctrl0   = radioPtr_->readReg(CC1101_REG_FSCTRL0);
  out.freqest   = (int8_t)radioPtr_->readReg(CC1101_REG_FREQEST);
  out.lqi       = radioPtr_->readReg(CC1101_REG_LQI);
  out.pktstatus = radioPtr_->readReg(CC1101_REG_PKTSTATUS);
  out.iocfg0    = radioPtr_->readReg(CC1101_REG_IOCFG0);
  radioPtr_->readRegBurst(CC1101_REG_PATABLE, &out.patable0, 1);

  if (out.marc != 0x0D) enterRx();
  for (int i = 0; i < 12; i++) {
    delay(30);
    out.rxbSeries[i]  = readRxBytesSafe();
    out.rssiSeries[i] = readRssiDbm();
  }
  uint8_t n = readRxBytesSafe() & 0x7F;
  out.fifoN = n > 8 ? 8 : n;
  if (out.fifoN > 0) {
    radioPtr_->readRegBurst(CC1101_REG_FIFO, out.fifoFirst, out.fifoN);
  }

  out.valid = true;
  out.atMs = millis();
  return out.partnum == CC1101_PARTNUM;
}

bool Cc1101Radio::rawRxTest(uint32_t durationMs, RawRx& out) {
  memset(&out, 0, sizeof(out));
  out.rssiMin = -128;
  out.rssiMax = -128;
  configMarqueeRx();
  delay(200);
  // Drain any settling bytes cleanly WITHOUT issuing illegal SFRX while in RX.
  uint8_t rxInit = readRxBytesSafe();
  if (rxInit & 0x80) {
    recoverRxOverflow();
  }
  else {
    drainFifoInRx(nullptr, 64, rxInit);
  }

  uint32_t start = millis();
  uint32_t nextStatMs = start;
  uint32_t nextSeriesMs = start;
  uint8_t seriesIdx = 0;
  while ((uint32_t)(millis() - start) < durationMs) {
    uint32_t now = millis();
    if ((int32_t)(now - nextStatMs) >= 0) {
      uint8_t rxb = readRxBytesSafe() & 0x7F;
      int8_t rssi = readRssiDbm();
      out.samples++;
      if (rxb > out.maxRxb) out.maxRxb = rxb;
      if (rxb > 0) out.nonzeroSamples++;
      if (out.rssiMax == -128 || rssi > out.rssiMax) out.rssiMax = rssi;
      if (out.rssiMin == -128 || rssi < out.rssiMin) out.rssiMin = rssi;
      nextStatMs += 50;
    }
    if (seriesIdx < 16 && (int32_t)(now - nextSeriesMs) >= 0) {
      out.rxbSeries[seriesIdx] = readRxBytesSafe() & 0x7F;
      out.rssiSeries[seriesIdx] = readRssiDbm();
      seriesIdx++;
      nextSeriesMs += 300;
    }
    delay(2);
  }
  out.marc     = radioPtr_->readReg(CC1101_REG_MARCSTATE);
  out.mdmcfg2  = radioPtr_->readReg(CC1101_REG_MDMCFG2);
  out.pktctrl0 = radioPtr_->readReg(CC1101_REG_PKTCTRL0);
  out.durationMs = durationMs;
  out.atMs = millis();
  out.valid = radioPtr_->readReg(CC1101_REG_PARTNUM) == CC1101_PARTNUM;
  return out.valid;
}

bool Cc1101Radio::setFrequency(double freqMhz) {
  if (freqMhz < RF_MIN_FREQ_MHZ || freqMhz > RF_MAX_FREQ_MHZ) return false;
  if (freqMhz > 348.5 && freqMhz < 387.0) return false;
  if (!setStateSafe(CC1101_CMD_IDLE, 0x01, "freq->IDLE")) return false;
  if (radioPtr_->setFrequency(freqMhz) != CC1101::STATUS_OK) return false;
  freqMhz_ = freqMhz;
  return true;
}

bool Cc1101Radio::setDrate(double drateKb) {
  if (drateKb < RF_MIN_DRATE_KB || drateKb > RF_MAX_DRATE_KB) return false;
  if (!setStateSafe(CC1101_CMD_IDLE, 0x01, "rate->IDLE")) return false;
  if (radioPtr_->setDataRate(drateKb) != CC1101::STATUS_OK) return false;
  drateKb_ = drateKb;
  applyRxTuning(mod_, drateKb_);
  return true;
}

// ---------------------------------------------------------------------------
// Capture
// ---------------------------------------------------------------------------

void Cc1101Radio::applyMarqueeRegs() {
  // Raw capture: no preamble/sync search, no CRC, infinite packet length.
  // MCSM0 bit layout (CC1101 datasheet):
  //   bits 5:4 = FS_AUTOCAL (1 = auto-calibrate on IDLE -> RX/TX)
  //   bits 3:2 = PO_TIMEOUT (0 = shortest power-on timeout)
  // Previously writing 0 to bits 5:4 accidentally disabled FS_AUTOCAL!
  radioPtr_->writeRegField(CC1101_REG_MCSM0, 1, 5, 4);  // FS_AUTOCAL = 1
  radioPtr_->writeRegField(CC1101_REG_MCSM0, 0, 3, 2);  // PO_TIMEOUT = 0
  radioPtr_->setSyncMode(CC1101::SYNC_MODE_NO_PREAMBLE);
  radioPtr_->setPacketLengthMode(CC1101::PKT_LEN_MODE_INFINITE);
  radioPtr_->setCrc(false);
  radioPtr_->writeRegField(CC1101_REG_PKTCTRL1, 0, 2, 2);  // APPEND_STATUS = 0
}

void Cc1101Radio::configMarqueeRx() {
  setStateSafe(CC1101_CMD_IDLE, 0x01, "marquee->IDLE");
  applyMarqueeRegs();
  radioPtr_->sendCmd(CC1101_CMD_FRX);  // legal here: chip is in IDLE
  setStateSafe(CC1101_CMD_RX, 0x0D, "marquee->RX");
  if (radioPtr_->readReg(CC1101_REG_MARCSTATE) != 0x0D) {
    Serial.println("[radio] marquee RX verify failed — re-applying once");
    setStateSafe(CC1101_CMD_IDLE, 0x01, "marquee-retry->IDLE");
    applyMarqueeRegs();
    radioPtr_->sendCmd(CC1101_CMD_FRX);
    setStateSafe(CC1101_CMD_RX, 0x0D, "marquee-retry->RX");
  }
}

bool Cc1101Radio::setModAndRateIdle(CC1101::Modulation mod, double devKhz,
                                    double drateKb) {
  if (!setStateSafe(CC1101_CMD_IDLE, 0x01, "cfg->IDLE")) return false;
  radioPtr_->setModulation(mod);
  if (mod == CC1101::MOD_2FSK || mod == CC1101::MOD_GFSK) {
    if (radioPtr_->setFrequencyDeviation(devKhz) != CC1101::STATUS_OK) return false;
  }
  if (radioPtr_->setDataRate(drateKb) != CC1101::STATUS_OK) return false;
  mod_ = mod;
  devKhz_ = devKhz;
  drateKb_ = drateKb;
  applyRxTuning(mod_, drateKb_);
  return true;
}

void Cc1101Radio::startCapture() {
  capLen_ = 0;
  capBurstActive_ = false;
  capHits_ = 0;
  capOverflows_ = 0;
  capPeakRssi_ = -128;
  capBaseline_ = -128;
  capRepeatCount_ = 0;
  capRepeatPct_ = 0;
  capPeriodBits_ = 0;
  capTrimOffset_ = 0;
  capState_ = CaptureState::IDLE;
  configMarqueeRx();
  uint8_t marc = radioPtr_->readReg(CC1101_REG_MARCSTATE);
  uint8_t mdm = radioPtr_->readReg(CC1101_REG_MDMCFG2);
  uint8_t pkt = radioPtr_->readReg(CC1101_REG_PKTCTRL0);
  if (marc != 0x0D || (mdm & 0x07) != 0 || (pkt & 0x03) != 2) {
    Serial.printf("[radio] marquee config lost (marc=0x%02X mdm=0x%02X pkt=0x%02X) — re-applying\n",
                  marc, mdm, pkt);
    configMarqueeRx();
  }
  capState_ = CaptureState::CAPTURING;
  capStartMs_ = millis();
  capLastCarrierMs_ = millis();
  Serial.println("[radio] capture started");
}

void Cc1101Radio::stopCapture() {
  if (capState_ == CaptureState::CAPTURING) {
    setStateSafe(CC1101_CMD_IDLE, 0x01, "capStop->IDLE");
  }
  capState_ = CaptureState::IDLE;
  capBurstActive_ = false;
  capLen_ = 0;
  Serial.println("[radio] capture stopped");
}

bool Cc1101Radio::pollCapture() {
  if (capState_ != CaptureState::CAPTURING) return false;

  uint32_t now = millis();
  uint8_t rx = readRxBytesSafe();
  capMdmCfg2_ = radioPtr_->readReg(CC1101_REG_MDMCFG2);
  capPktCtrl0_ = radioPtr_->readReg(CC1101_REG_PKTCTRL0);
  capMarc_ = radioPtr_->readReg(CC1101_REG_MARCSTATE);
  capRxb_ = rx;

  // Handle true RX FIFO overflow (bit 7 = 0x80 or MARCSTATE 0x11).
  if ((rx & 0x80) || capMarc_ == 0x11) {
    recoverRxOverflow();
    capOverflows_++;
    return false;
  }

  // Settling window: measure quietest RSSI as adaptive noise-floor baseline
  // (clamped <= RF_BASELINE_MAX_DBM so holding a button during settle can't
  // poison the gate) and drain settling noise cleanly without SFRX in RX.
  if ((uint32_t)(now - capStartMs_) < RF_CAPTURE_SETTLE_MS) {
    int8_t r = readRssiDbm();
    if (r > RF_BASELINE_MAX_DBM) r = RF_BASELINE_MAX_DBM;
    if (capBaseline_ == -128 || r < capBaseline_) capBaseline_ = r;
    drainFifoInRx(nullptr, 64, rx);
    return false;
  }

  int8_t rssi = readRssiDbm();
  if (rssi > capPeakRssi_) capPeakRssi_ = rssi;
  int8_t gate = capGate();

  if (rssi >= gate) {
    if (!capBurstActive_) {
      capHits_++;
      if (capHits_ >= 2) {
        capBurstActive_ = true;
      }
    }
    capLastCarrierMs_ = now;
  }
  else if (!capBurstActive_) {
    capHits_ = 0;
  }

  if (!capBurstActive_) {
    // Still idle — drain noise bytes so the FIFO stays near empty.
    drainFifoInRx(nullptr, 64, rx);
    return false;
  }

  // Burst is active (including OOK carrier-off gaps during the hangover
  // window!): keep ALL drained bytes so OOK '0' bits are preserved!
  size_t space = sizeof(capBuf_) - capLen_;
  size_t took = drainFifoInRx(capBuf_ + capLen_, space, rx);
  capLen_ += took;

  bool bufFull = (capLen_ >= sizeof(capBuf_));
  bool gapExpired = ((uint32_t)(now - capLastCarrierMs_) >= RF_CAPTURE_GAP_MS);
  if (!bufFull && !gapExpired) return false;

  // Finalize burst: go to IDLE to safely read the last 1 byte if space left.
  if (gapExpired && capLen_ < sizeof(capBuf_)) {
    setStateSafe(CC1101_CMD_IDLE, 0x01, "capDone->IDLE");
    uint8_t rem = readRxBytesSafe() & 0x7F;
    if (rem > 0) {
      size_t s = sizeof(capBuf_) - capLen_;
      size_t t = rem < s ? rem : s;
      radioPtr_->readRegBurst(CC1101_REG_FIFO, capBuf_ + capLen_, t);
      capLen_ += t;
    }
  }

  // Trim excess trailing 0x00 silence bytes (from the hangover tail), leaving
  // at most 1 trailing 0x00 byte if there was trailing silence.
  while (capLen_ > RF_CAPTURE_MIN_BYTES &&
         capBuf_[capLen_ - 1] == 0x00 && capBuf_[capLen_ - 2] == 0x00) {
    capLen_--;
  }

  if (capLen_ >= RF_CAPTURE_MIN_BYTES) {
    verifyCapture();
    capState_ = CaptureState::COMPLETE;
    capBurstActive_ = false;
    Serial.printf("[radio] capture complete: %u bytes%s (repeats=%ux, period=%ub, match=%u%%)\n",
                  (unsigned)capLen_, bufFull ? " (buffer full)" : "",
                  (unsigned)capRepeatCount_, (unsigned)capPeriodBits_,
                  (unsigned)capRepeatPct_);
    return true;
  }

  // False trigger (< min bytes) — reset and keep listening.
  capLen_ = 0;
  capBurstActive_ = false;
  configMarqueeRx();
  return false;
}

void Cc1101Radio::verifyCapture() {
  capRepeatCount_ = 0;
  capRepeatPct_ = 0;
  capPeriodBits_ = 0;
  capTrimOffset_ = 0;

  // Trim leading & trailing 0x00 silence bytes for analysis.
  size_t s = 0;
  while (s < capLen_ && capBuf_[s] == 0x00) s++;
  size_t e = capLen_;
  while (e > s && capBuf_[e - 1] == 0x00) e--;
  capTrimOffset_ = (uint16_t)s;

  size_t activeBytes = e - s;
  if (activeBytes < 6) return;

  ScanResult tmp = {};
  scoreScanBuffer(capBuf_ + s, activeBytes, capPeakRssi_, capBaseline_, tmp);
  if (tmp.periodBits < 20 || tmp.repeatPct < 35) {
    capRepeatPct_ = tmp.repeatPct;
    return;
  }

  // Count how many full matching copies of the fundamental period exist in
  // the captured active region (allowing +/- 2 bit drift per copy for remote
  // clock tolerance).
  const uint8_t* p = capBuf_ + s;
  size_t totalBits = activeBytes * 8;
  uint16_t P = tmp.periodBits;
  auto getBit = [&](size_t idx) -> uint8_t {
    return (p[idx >> 3] >> (7 - (idx & 7))) & 1;
  };

  uint8_t copies = 1;
  uint32_t matchSum = 0;
  uint32_t cmpCount = 0;
  for (size_t k = 1; (k + 1) * P <= totalBits + 2; k++) {
    uint8_t bestPct = 0;
    for (int d = -2; d <= 2; d++) {
      int start = (int)(k * P) + d;
      if (start < 0 || (size_t)start + P > totalBits) continue;
      uint32_t m = 0;
      for (uint16_t i = 0; i < P; i++) {
        if (getBit(i) == getBit((size_t)start + i)) m++;
      }
      uint8_t pct = (uint8_t)((m * 100UL) / P);
      if (pct > bestPct) bestPct = pct;
    }
    if (bestPct >= 75) {
      copies++;
      matchSum += bestPct;
      cmpCount++;
    }
    else {
      break;
    }
  }

  capPeriodBits_ = P;
  capRepeatCount_ = copies;
  capRepeatPct_ = cmpCount > 0 ? (uint8_t)(matchSum / cmpCount) : tmp.repeatPct;
}

// ---------------------------------------------------------------------------
// Signal quality scorer for Modulation x Rate auto-detect
// ---------------------------------------------------------------------------

void Cc1101Radio::scoreScanBuffer(const uint8_t* buf, size_t len,
                                  int8_t peakRssi, int8_t baseline,
                                  ScanResult& out) {
  out.score = 0;
  out.repeatPct = 0;
  out.onesPct = 0;
  out.periodBits = 0;
  out.shortRun = 0;
  strncpy(out.verdict, "no RF", sizeof(out.verdict) - 1);
  out.verdict[sizeof(out.verdict) - 1] = 0;

  // Need RF energy above the noise floor and enough bytes to analyze.
  int8_t gate = (baseline != -128) ? (int8_t)(baseline + RF_GATE_MARGIN_DB)
                                   : RF_CAPTURE_RSSI_GATE;
  if (peakRssi < gate || len < 8) {
    return;
  }

  // Trim leading and trailing 0x00 silence bytes so we score the active burst.
  size_t s = 0;
  while (s < len && buf[s] == 0x00) s++;
  size_t e = len;
  while (e > s && buf[e - 1] == 0x00) e--;
  size_t activeBytes = e - s;
  if (activeBytes < 6) {
    strncpy(out.verdict, "flat/00", sizeof(out.verdict) - 1);
    return;
  }

  // Copy up to 16 active bytes into out.data for clean hex preview in the UI.
  out.dataLen = (uint8_t)(activeBytes < 16 ? activeBytes : 16);
  memcpy(out.data, buf + s, out.dataLen);

  const uint8_t* p = buf + s;
  size_t bits = activeBytes * 8;
  if (bits > RF_SCAN_BUF_LEN * 8) bits = RF_SCAN_BUF_LEN * 8;

  // Pack into 32-bit MSB-first words for fast XOR+popcount autocorrelation,
  // while simultaneously computing 1-bit count, transitions, and run lengths.
  uint32_t words[RF_SCAN_BUF_LEN / 4 + 2];
  size_t nWords = (bits + 31) / 32;
  memset(words, 0, sizeof(words));

  uint32_t ones = 0;
  uint32_t transitions = 0;
  uint16_t runHist[33] = {0};
  uint32_t totalRuns = 0;
  uint8_t prevBit = (p[0] >> 7) & 1;
  uint16_t curRun = 0;

  for (size_t bi = 0; bi < activeBytes; bi++) {
    uint8_t byteVal = p[bi];
    words[bi >> 2] |= ((uint32_t)byteVal) << (24 - 8 * (bi & 3));
    for (int bit = 7; bit >= 0; bit--) {
      uint8_t b = (byteVal >> bit) & 1;
      ones += b;
      if (b == prevBit) {
        curRun++;
      }
      else {
        uint16_t bucket = curRun > 32 ? 32 : (curRun > 0 ? curRun : 1);
        runHist[bucket]++;
        totalRuns++;
        transitions++;
        prevBit = b;
        curRun = 1;
      }
    }
  }
  if (curRun > 0) {
    uint16_t bucket = curRun > 32 ? 32 : curRun;
    runHist[bucket]++;
    totalRuns++;
  }

  uint8_t onesPct = (uint8_t)((ones * 100UL) / bits);
  uint8_t transPct = (uint8_t)((transitions * 100UL) / (bits - 1));
  out.onesPct = onesPct;

  if (onesPct > 90) {
    strncpy(out.verdict, "flat/FF", sizeof(out.verdict) - 1);
    return;
  }
  if (onesPct < 10) {
    strncpy(out.verdict, "flat/00", sizeof(out.verdict) - 1);
    return;
  }
  if (transPct < 4) {
    strncpy(out.verdict, "flat", sizeof(out.verdict) - 1);
    return;
  }

  // Shortest pulse width accounting for >= 12% of all runs (ignores isolated
  // 1-bit noise glitches).
  uint8_t shortRun = 0;
  for (uint8_t r = 1; r <= 32; r++) {
    if ((uint32_t)runHist[r] * 100UL >= totalRuns * 12UL) {
      shortRun = r;
      break;
    }
  }
  if (shortRun == 0) {
    uint32_t avg = (uint32_t)(bits / (transitions + 1));
    shortRun = (uint8_t)(avg < 1 ? 1 : (avg > 32 ? 32 : avg));
  }
  out.shortRun = shortRun;

  // Chance-corrected bit-level autocorrelation (Cohen's kappa):
  //   E_chance = p1^2 + (1 - p1)^2
  //   kappa(lag) = (matchRate(lag) - E_chance) / (1 - E_chance)
  // White noise scores ~0 even with skewed duty cycle; a repeating remote
  // control packet scores 0.65 - 0.98 at lag = frame period!
  float p1 = (float)ones / (float)bits;
  float p0 = 1.0f - p1;
  float chance = p1 * p1 + p0 * p0;
  float denom = 1.0f - chance;
  if (denom < 0.05f) denom = 0.05f;

  auto calcKappa = [&](size_t lag) -> float {
    size_t nCmp = bits - lag;
    if (nCmp < 24) return 0.0f;
    size_t wShift = lag >> 5;
    size_t bShift = lag & 31;
    size_t fullWords = nCmp >> 5;
    size_t remBits = nCmp & 31;
    uint32_t diff = 0;
    for (size_t w = 0; w < fullWords; w++) {
      uint32_t a = words[w];
      uint32_t b = (bShift == 0)
                       ? words[w + wShift]
                       : ((words[w + wShift] << bShift) |
                          (words[w + wShift + 1] >> (32 - bShift)));
      diff += (uint32_t)__builtin_popcount(a ^ b);
    }
    if (remBits > 0) {
      uint32_t mask = ~((1UL << (32 - remBits)) - 1UL);
      uint32_t a = words[fullWords] & mask;
      uint32_t b = ((bShift == 0)
                        ? words[fullWords + wShift]
                        : ((words[fullWords + wShift] << bShift) |
                           (words[fullWords + wShift + 1] >> (32 - bShift)))) &
                   mask;
      diff += (uint32_t)__builtin_popcount(a ^ b);
    }
    float matchRate = (float)(nCmp - diff) / (float)nCmp;
    float k = (matchRate - chance) / denom;
    if (k < 0.0f) k = 0.0f;
    if (k > 1.0f) k = 1.0f;
    return k;
  };

  // Detect trivial periodic square waves / clock tones (lag 2..12).
  float kappaShort = 0.0f;
  size_t shortMax = bits / 3 < 12 ? bits / 3 : 12;
  for (size_t lag = 2; lag <= shortMax; lag++) {
    float k = calcKappa(lag);
    if (k > kappaShort) kappaShort = k;
  }

  // Search for genuine repeating remote frames (lag 20 .. min(bits/2, 512)).
  size_t maxLag = bits / 2;
  if (maxLag > 512) maxLag = 512;
  float kappaBest = 0.0f;
  uint16_t bestLag = 0;
  for (size_t lag = 20; lag <= maxLag; lag++) {
    float k = calcKappa(lag);
    if (k > kappaBest) {
      kappaBest = k;
      bestLag = (uint16_t)lag;
    }
  }

  // Prefer the fundamental (shortest) frame period over harmonics (2x/3x/4x):
  // e.g. if 470 bits is 4x of a 118-bit frame with nearly equal kappa, pick 118.
  if (bestLag >= 40 && kappaBest >= 0.35f) {
    for (int div = 4; div >= 2; div--) {
      size_t base = (size_t)((bestLag + div / 2) / div);
      if (base < 20) continue;
      float subBest = 0.0f;
      uint16_t subLag = 0;
      for (int d = -2; d <= 2; d++) {
        size_t cand = (size_t)((int)base + d);
        if (cand < 20 || cand > maxLag) continue;
        float k = calcKappa(cand);
        if (k > subBest) {
          subBest = k;
          subLag = (uint16_t)cand;
        }
      }
      if (subBest >= kappaBest * 0.85f) {
        bestLag = subLag;
        break;
      }
    }
  }

  // Reject pure square wave / interference tone (e.g. 101010... everywhere).
  if (kappaShort > 0.80f && kappaBest <= kappaShort + 0.05f) {
    out.repeatPct = (uint8_t)(kappaBest * 100.0f + 0.5f);
    out.periodBits = bestLag;
    out.score = 10;
    strncpy(out.verdict, "tone", sizeof(out.verdict) - 1);
    return;
  }

  uint8_t repeatPct = (uint8_t)(kappaBest * 100.0f + 0.5f);
  out.repeatPct = repeatPct;
  out.periodBits = repeatPct >= 25 ? bestLag : 0;

  // Combined score (0..100):
  //   - Up to 80 pts from chance-corrected repeatability (kappa)
  //   - Up to 20 pts rate-fit bonus ONLY when repeatPct >= 35% (so random
  //     noise can never earn the bonus).
  //     * OOK/ASK (raw FIFO envelope sampling, no symbol clock): 3-4 samples
  //       per shortest pulse (shortRun 3..4) is the capture/replay sweet spot
  //       (crisp pulse widths, low jitter, 3-4 frames fit in 180 B). 1-bit
  //       pulses are undersampled (high edge jitter); >=6 wastes buffer.
  //     * 2-FSK/GFSK (hardware symbol clock): 1-2 bits per shortest run is
  //       the true symbol rate.
  float scoreF = kappaBest * 80.0f;
  if (repeatPct >= 35) {
    if (bestLag < 40) {
      // Short lag (<40 bits) is usually a single repeated symbol, not a full frame.
      scoreF += 2.0f;
    }
    else if (out.mod == 0) {
      if (shortRun == 3 || shortRun == 4)      scoreF += 20.0f;
      else if (shortRun == 2 || shortRun == 5) scoreF += 10.0f;
      else                                     scoreF += 2.0f;
    }
    else {
      if (shortRun == 1 || shortRun == 2) scoreF += 20.0f;
      else if (shortRun == 3)             scoreF += 10.0f;
      else                                scoreF += 4.0f;
    }
  }
  int scoreI = (int)(scoreF + 0.5f);
  if (scoreI < 0) scoreI = 0;
  if (scoreI > 100) scoreI = 100;
  out.score = (uint8_t)scoreI;

  if (out.score >= RF_SCAN_LOCK_SCORE) {
    strncpy(out.verdict, "LOCKED", sizeof(out.verdict) - 1);
  }
  else if (out.score >= 30) {
    strncpy(out.verdict, "weak", sizeof(out.verdict) - 1);
  }
  else {
    strncpy(out.verdict, "noise", sizeof(out.verdict) - 1);
  }
}

// ---------------------------------------------------------------------------
// Auto-detect (Modulation x Data-rate) scan
// ---------------------------------------------------------------------------

void Cc1101Radio::beginScanItem() {
  scanLen_ = 0;
  scanBurstActive_ = false;
  scanBurstSeen_ = false;
  scanPeak_ = -128;
  scanLiveRssi_ = -128;
  scanBaseline_ = -128;
  scanMarc_ = 0;
  scanRxb_ = 0;
  scanMdm_ = 0;
  resetsAtWindowStart_ = capResets_;

  const ScanCandidate& item = scanItems_[scanIdx_];
  if (!setModAndRateIdle(indexToMod(item.mod), item.devKhz, item.drateKb)) {
    Serial.printf("[scan] cfg FAILED at %s %.4f kBaud\n",
                  modName(item.mod), item.drateKb);
  }
  configMarqueeRx();
  scanItemStartMs_ = millis();
  scanLastCarrierMs_ = scanItemStartMs_;
}

void Cc1101Radio::startAutoScan(const ScanCandidate* items, size_t n,
                                uint32_t windowMs, bool autoApply) {
  if (n == 0 || n > MAX_SCAN_ITEMS) return;
  if (capState_ == CaptureState::CAPTURING) stopCapture();
  preScanMod_ = mod_;
  preScanDevKhz_ = devKhz_;
  preScanDrateKb_ = drateKb_;
  scanItemCount_ = n;
  scanResultCount_ = 0;
  scanBest_ = 0;
  scanIdx_ = 0;
  scanWindowMs_ = windowMs;
  scanAutoApply_ = autoApply;
  for (size_t i = 0; i < n; i++) scanItems_[i] = items[i];
  scanState_ = ScanState::RUNNING;
  beginScanItem();
  Serial.printf("[scan] auto-detect started: %u candidates x up to %u ms\n",
                (unsigned)n, (unsigned)windowMs);
}

void Cc1101Radio::cancelRateScan() {
  if (scanState_ != ScanState::RUNNING) return;
  scanState_ = ScanState::IDLE;
  setModAndRateIdle(preScanMod_, preScanDevKhz_, preScanDrateKb_);
  configMarqueeRx();
  Serial.println("[scan] cancelled");
}

bool Cc1101Radio::pollRateScan() {
  if (scanState_ != ScanState::RUNNING) return false;
  uint32_t now = millis();
  uint32_t elapsed = now - scanItemStartMs_;

  uint8_t rx = readRxBytesSafe();
  scanMarc_ = radioPtr_->readReg(CC1101_REG_MARCSTATE);
  scanMdm_ = radioPtr_->readReg(CC1101_REG_MDMCFG2);
  scanRxb_ = rx;

  // Recover cleanly from RX FIFO overflow without losing the window.
  if ((rx & 0x80) || scanMarc_ == 0x11) {
    recoverRxOverflow();
    return false;
  }

  // Settling window: measure idle baseline (clamped <= RF_BASELINE_MAX_DBM so
  // holding the remote button continuously during a scan can't poison the gate)
  // and discard settling bytes safely.
  if (elapsed < RF_SCAN_SETTLE_MS) {
    int8_t r = readRssiDbm();
    scanLiveRssi_ = r;
    int8_t clamped = r > RF_BASELINE_MAX_DBM ? RF_BASELINE_MAX_DBM : r;
    if (scanBaseline_ == -128 || clamped < scanBaseline_) scanBaseline_ = clamped;
    drainFifoInRx(nullptr, 64, rx);
    return false;
  }

  int8_t rssi = readRssiDbm();
  scanLiveRssi_ = rssi;
  if (rssi > scanPeak_) scanPeak_ = rssi;
  int8_t gate = (scanBaseline_ != -128)
                    ? (int8_t)(scanBaseline_ + RF_GATE_MARGIN_DB)
                    : RF_CAPTURE_RSSI_GATE;

  if (rssi >= gate) {
    scanBurstActive_ = true;
    scanBurstSeen_ = true;
    scanLastCarrierMs_ = now;
  }
  else if (scanBurstActive_ &&
             (uint32_t)(now - scanLastCarrierMs_) >= RF_CAPTURE_GAP_MS) {
    scanBurstActive_ = false;
  }

  if (scanBurstActive_) {
    size_t space = sizeof(scanBuf_) - scanLen_;
    size_t took = drainFifoInRx(scanBuf_ + scanLen_, space, rx);
    scanLen_ += took;
  }
  else {
    drainFifoInRx(nullptr, 64, rx);
  }

  // Advance early once we have a full analysis buffer (256 bytes) or a solid
  // burst followed by silence, so scans feel snappy while a button is held!
  bool bufFull = (scanLen_ >= sizeof(scanBuf_));
  bool cleanBurstDone = (scanBurstSeen_ && !scanBurstActive_ &&
                         scanLen_ >= 64 &&
                         elapsed >= RF_SCAN_SETTLE_MS + 450);
  if (!bufFull && !cleanBurstDone && elapsed < scanWindowMs_) {
    return false;
  }

  // Window over — grab any final byte in IDLE, then score this candidate.
  if (scanLen_ < sizeof(scanBuf_) && scanBurstSeen_) {
    setStateSafe(CC1101_CMD_IDLE, 0x01, "scanEnd->IDLE");
    uint8_t rem = readRxBytesSafe() & 0x7F;
    if (rem > 0) {
      size_t s = sizeof(scanBuf_) - scanLen_;
      size_t t = rem < s ? rem : s;
      radioPtr_->readRegBurst(CC1101_REG_FIFO, scanBuf_ + scanLen_, t);
      scanLen_ += t;
    }
  }

  ScanResult& r = scanResults_[scanIdx_];
  memset(&r, 0, sizeof(r));
  r.mod = scanItems_[scanIdx_].mod;
  r.devKhz = scanItems_[scanIdx_].devKhz;
  r.drateKb = scanItems_[scanIdx_].drateKb;
  r.bytes = (uint16_t)scanLen_;
  r.peakRssi = scanPeak_;
  r.baseline = scanBaseline_;
  r.marc = scanMarc_;
  r.rxb = scanRxb_;
  r.mdm = scanMdm_;
  r.resets = (uint16_t)(capResets_ - resetsAtWindowStart_);
  // Default raw preview (may be replaced with zero-trimmed active slice by scorer).
  r.dataLen = (uint8_t)(scanLen_ < 16 ? scanLen_ : 16);
  if (r.dataLen > 0) memcpy(r.data, scanBuf_, r.dataLen);

  scoreScanBuffer(scanBuf_, scanLen_, scanPeak_, scanBaseline_, r);
  scanResultCount_ = scanIdx_ + 1;

  // Keep scanBest_ live even while the scan is running.
  if (scanIdx_ == 0 ||
      r.score > scanResults_[scanBest_].score ||
      (r.score == scanResults_[scanBest_].score &&
       r.repeatPct > scanResults_[scanBest_].repeatPct)) {
    scanBest_ = scanIdx_;
  }

  Serial.printf("[scan] %s %.4f kB: score=%u (%s) rep=%u%% ones=%u%% per=%ub sr=%u bytes=%u peak=%d base=%d hex=",
                modName(r.mod), r.drateKb, (unsigned)r.score, r.verdict,
                (unsigned)r.repeatPct, (unsigned)r.onesPct,
                (unsigned)r.periodBits, (unsigned)r.shortRun,
                (unsigned)r.bytes, (int)r.peakRssi, (int)r.baseline);
  for (uint8_t i = 0; i < r.dataLen && i < 8; i++) Serial.printf("%02X", r.data[i]);
  Serial.println();

  scanIdx_++;
  if (scanIdx_ >= scanItemCount_) {
    scanState_ = ScanState::DONE;
    const ScanResult& best = scanResults_[scanBest_];
    if (scanAutoApply_ && best.score >= RF_SCAN_LOCK_SCORE) {
      setModAndRateIdle(indexToMod(best.mod), best.devKhz, best.drateKb);
      Serial.printf("[scan] LOCKED & APPLIED: %s @ %.4f kBaud (score=%u, rep=%u%%, period=%u bits)\n",
                    modName(best.mod), best.drateKb, (unsigned)best.score,
                    (unsigned)best.repeatPct, (unsigned)best.periodBits);
    }
    else {
      setModAndRateIdle(preScanMod_, preScanDevKhz_, preScanDrateKb_);
      Serial.printf("[scan] done (no lock, best score=%u at %s %.4f kBaud) — restored previous settings\n",
                    (unsigned)best.score, modName(best.mod), best.drateKb);
    }
    configMarqueeRx();
    return true;
  }
  beginScanItem();
  return false;
}

// ---------------------------------------------------------------------------
// Replay
// ---------------------------------------------------------------------------

bool Cc1101Radio::send(const uint8_t* data, size_t len, uint8_t repeats) {
  if (capState_ == CaptureState::CAPTURING) {
    Serial.println("[radio] send refused: capture in progress");
    return false;
  }
  if (len == 0 || len > RF_MAX_PACKET_LEN || repeats == 0) return false;

  setStateSafe(CC1101_CMD_IDLE, 0x01, "send->IDLE");
  radioPtr_->writeRegField(CC1101_REG_MCSM0, 1, 5, 4);  // ensure FS_AUTOCAL = 1
  radioPtr_->setPacketLengthMode(CC1101::PKT_LEN_MODE_FIXED, (uint8_t)len);
  radioPtr_->setCrc(false);
  radioPtr_->setSyncMode(CC1101::SYNC_MODE_NO_PREAMBLE);

  for (uint8_t i = 0; i < repeats; i++) {
    auto st = radioPtr_->transmit(const_cast<uint8_t*>(data), len);
    if (st != CC1101::STATUS_OK) {
      Serial.printf("[radio] transmit failed on repeat %u: status=%d\n",
                    i + 1, (int)st);
      return false;
    }
    if (i + 1 < repeats) delay(RF_SEND_REPEAT_GAP_MS);
  }
  Serial.printf("[radio] sent %u bytes x%u (%s @ %.4f kBaud)\n",
                (unsigned)len, repeats, modName(modToIndex(mod_)), drateKb_);
  return true;
}
