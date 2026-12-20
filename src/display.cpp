/*
display.cpp - Fantxtic
LILYGO TTGO T-Display v1.1 ST7789V status and RF spectrum screen.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#include "display.h"

// Flicker-free redraw: never clear the whole screen. Each dynamic text line
// is cleared with a narrow fillRect before printing, and update() skips
// drawing entirely when the snapshot is unchanged.

static bool infoEqual(const DisplayInfo& a, const DisplayInfo& b) {
  return memcmp(&a, &b, sizeof(DisplayInfo)) == 0;
}

bool Display::begin() {
  digitalWrite(PIN_TFT_PANEL_PWR, HIGH);  // LCD power rail (T-Display v1.1)
  digitalWrite(PIN_TFT_BL, HIGH);         // backlight
  if (!tft_.init()) {
    Serial.println("[disp] TFT init failed");
    return false;
  }
  tft_.setRotation(1);  // landscape 240x135
  tft_.fillScreen(TFT_BLACK);
  lastDrawMs_ = 0;
  haveLast_ = false;
  return true;
}

void Display::nextPage() {
  page_ = (page_ + 1) % 2;
  haveLast_ = false;  // force redraw on next update()
}

void Display::update(const DisplayInfo& info) {
  if (sweepShown_) {
    if (millis() - sweepShownMs_ < 15000) return;  // hold the spectrum view
    sweepShown_ = false;
  }
  if (haveLast_ && infoEqual(info, lastInfo_)) return;  // nothing changed
  uint32_t now = millis();
  if (lastDrawMs_ != 0 && now - lastDrawMs_ < 250) return;
  lastDrawMs_ = now;
  lastInfo_ = info;
  haveLast_ = true;
  drawPage(info);
}

void Display::showMessage(const char* line1, const char* line2) {
  tft_.fillScreen(TFT_BLACK);
  tft_.setTextColor(TFT_WHITE, TFT_BLACK);
  tft_.setTextSize(2);
  tft_.setCursor(4, 24);
  tft_.print(line1);
  tft_.setTextSize(1);
  tft_.setCursor(4, 56);
  tft_.print(line2);
}

void Display::showSweep(const int8_t* bins, int n, double startMhz,
                        double stepMhz, int peakIdx, double peakMhzOverride) {
  sweepShown_ = true;
  sweepShownMs_ = millis();
  tft_.fillScreen(TFT_BLACK);
  tft_.setTextColor(TFT_WHITE, TFT_BLACK);
  tft_.setTextSize(1);
  tft_.setCursor(4, 2);
  tft_.printf("Sweep %.2f-%.2f MHz", startMhz, startMhz + (n - 1) * stepMhz);

  // Graph band: x 0..239, y 18..116 (98 px). RSSI -110..-60 dBm mapped to 0..98.
  int bw = 240 / n;
  if (bw < 1) bw = 1;
  for (int i = 0; i < n; i++) {
    int h = map(constrain((int)bins[i], -110, -60), -110, -60, 0, 98);
    tft_.fillRect(i * bw, 116 - h, bw, h,
                  i == peakIdx ? TFT_YELLOW : TFT_CYAN);
  }

  double peakMhz = (peakMhzOverride > 0.0) ? peakMhzOverride
                                           : (startMhz + peakIdx * stepMhz);
  tft_.setTextColor(TFT_YELLOW, TFT_BLACK);
  tft_.setCursor(4, 122);
  tft_.printf("peak %.2f MHz", peakMhz);
}

void Display::drawPage(const DisplayInfo& info) {
  // Clear the content band below the title; the title/footer are redrawn
  // identically every time, so they never flicker.
  tft_.fillRect(0, 0, 240, 118, TFT_BLACK);
  tft_.setTextColor(TFT_WHITE, TFT_BLACK);

  if (page_ == 0) {
    tft_.setTextSize(2);
    tft_.setCursor(4, 2);
    tft_.print("Fantxtic");
    tft_.setTextSize(1);

    int y = 30;
    if (info.wifiConnected) {
      tft_.fillRect(0, y, 240, 16, TFT_BLACK);
      tft_.setCursor(4, y);
      tft_.printf("IP: %s", info.ip);
      y += 16;
      tft_.fillRect(0, y, 240, 16, TFT_BLACK);
      tft_.setCursor(4, y);
      tft_.print("http://fantxtic.local");
    }
    else {
      tft_.fillRect(0, y, 240, 16, TFT_BLACK);
      tft_.setCursor(4, y);
      tft_.printf("AP: %s", AP_FALLBACK_SSID);
      y += 16;
      tft_.fillRect(0, y, 240, 16, TFT_BLACK);
      tft_.setCursor(4, y);
      tft_.printf("http://%s", info.apIp);
    }
    y += 18;
    tft_.fillRect(0, y, 240, 16, TFT_BLACK);
    tft_.setCursor(4, y);
    tft_.printf("RF: %.2f MHz", info.freqMhz);
    y += 16;
    tft_.fillRect(0, y, 240, 16, TFT_BLACK);
    tft_.setCursor(4, y);
    tft_.printf("%.2f kBaud   signals: %d", info.drateKb, info.signalCount);
    y += 16;
    tft_.fillRect(0, y, 240, 16, TFT_BLACK);
    tft_.setCursor(4, y);
    tft_.printf("Last: %s", info.lastAction[0] ? info.lastAction : "-");

    tft_.setTextColor(TFT_DARKGREY, TFT_BLACK);
    tft_.setCursor(4, 122);
    tft_.print("BTN: page  |  hold: capture");
  }
  else {
    tft_.setTextSize(2);
    tft_.setCursor(4, 2);
    tft_.print("Capture");
    tft_.setTextSize(1);

    const char* state;
    uint16_t color = TFT_DARKGREY;
    switch (info.captureState) {
      case 1: state = "CAPTURING..."; color = TFT_YELLOW; break;
      case 2: state = "COMPLETE";     color = TFT_GREEN;  break;
      case 3: state = "OVERFLOW";     color = TFT_RED;    break;
      default: state = "idle";
    }
    tft_.fillRect(0, 32, 240, 16, TFT_BLACK);
    tft_.setTextColor(color, TFT_BLACK);
    tft_.setCursor(4, 32);
    tft_.print(state);

    tft_.setTextColor(TFT_WHITE, TFT_BLACK);
    tft_.fillRect(0, 52, 240, 16, TFT_BLACK);
    tft_.setCursor(4, 52);
    tft_.printf("bytes: %u / %d", (unsigned)info.capturedBytes,
                RF_MAX_PACKET_LEN);
    if (info.lastAction[0]) {
      tft_.fillRect(0, 72, 240, 16, TFT_BLACK);
      tft_.setCursor(4, 72);
      tft_.printf("%s%s", info.lastActionOk ? "" : "FAIL: ", info.lastAction);
    }

    tft_.setTextColor(TFT_DARKGREY, TFT_BLACK);
    tft_.setCursor(4, 122);
    tft_.print("hold BTN: start/stop");
  }
}