/*
display.h - Fantxtic
LILYGO TTGO T-Display v1.1 ST7789V status and RF spectrum screen.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#pragma once
#include <LovyanGFX.hpp>
#include "config.h"

// ---------------------------------------------------------------------------
// LILYGO TTGO T-Display v1.1 — ST7789V, 135x240 portrait panel.
// Driven over HSPI (SPI2_HOST); VSPI is owned by the CC1101.
// ---------------------------------------------------------------------------
class TDisplay : public lgfx::LGFX_Device {
  lgfx::Bus_SPI _bus;
  lgfx::Panel_ST7789 _panel;

public:
  TDisplay() {
    {
      auto cfg = _bus.config();
      cfg.spi_host = SPI2_HOST;  // HSPI — the CC1101 owns VSPI
      cfg.spi_mode = 0;
      cfg.freq_write = 40000000;
      cfg.freq_read = 16000000;
      cfg.spi_3wire = true;
      cfg.use_lock = true;
      cfg.pin_sclk = PIN_TFT_SCLK;
      cfg.pin_mosi = PIN_TFT_MOSI;
      cfg.pin_miso = -1;  // MISO not wired
      cfg.pin_dc = PIN_TFT_DC;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs = PIN_TFT_CS;
      cfg.pin_rst = PIN_TFT_RST;
      cfg.panel_width = 135;
      cfg.panel_height = 240;
      cfg.memory_width = 240;
      cfg.memory_height = 320;  // ST7789 controller memory
      cfg.offset_x = 52;        // (240-135)/2
      cfg.offset_y = 40;        // (320-240)/2
      cfg.invert = true;        // ST7789V2 IPS panel
      _panel.config(cfg);
    }
    setPanel(&_panel);
  }
};

// Snapshot handed to the display each refresh.
struct DisplayInfo {
  bool wifiConnected;
  char ssid[33];
  char ip[16];
  char apIp[16];
  double freqMhz;
  double drateKb;
  int signalCount;
  int captureState;  // 0 idle, 1 capturing, 2 complete, 3 overflow
  size_t capturedBytes;
  char lastAction[40];
  bool lastActionOk;
};

class Display {
public:
  bool begin();
  // Redraws at most every 250 ms (or immediately on page change).
  void update(const DisplayInfo& info);
  void nextPage();
  // Blocking boot/error message (two lines).
  void showMessage(const char* line1, const char* line2);
  // RSSI spectrum graph; holds the screen for 15 s before normal pages resume.
  void showSweep(const int8_t* bins, int n, double startMhz, double stepMhz,
                 int peakIdx, double peakMhzOverride = 0.0);

private:
  TDisplay tft_;
  int page_ = 0;
  uint32_t lastDrawMs_ = 0;
  DisplayInfo lastInfo_{};
  bool haveLast_ = false;
  bool sweepShown_ = false;
  uint32_t sweepShownMs_ = 0;
  void drawPage(const DisplayInfo& info);
};