/*
config.h - Fantxtic
Hardware pin definitions, RF defaults, and storage limits.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#pragma once
#include <Arduino.h>

#define FW_VERSION "1.2.1"

// ---------------------------------------------------------------------------
// Wi-Fi provisioning
// Placeholder creds: if NVS has no saved credentials and these are unchanged,
// the device boots straight into its open setup AP.
// ---------------------------------------------------------------------------
#define WIFI_SSID          "YOUR_WIFI_SSID"
#define WIFI_PASSWORD      "YOUR_WIFI_PASSWORD"
#define WIFI_HOSTNAME      "fantxtic"
#define AP_FALLBACK_SSID   "Fantxtic-Setup"
#define AP_FALLBACK_PASS   ""   // empty => open setup AP (no password)

// ---------------------------------------------------------------------------
// CC1101 — right-hand header of the T-Display.
// The CC1101 library drives the Arduino global SPI object, which on ESP32
// Arduino is VSPI (pins routed through the GPIO matrix).
// ---------------------------------------------------------------------------
#define PIN_CC_SCK   25
#define PIN_CC_MISO  26
#define PIN_CC_MOSI  27
#define PIN_CC_CSN   32
#define PIN_CC_GDO0  33   // wired but unused (polling design, no IRQ handling)

// ---------------------------------------------------------------------------
// RF defaults / limits
// ---------------------------------------------------------------------------
#define RF_DEFAULT_FREQ_MHZ   304.25  // Fanimation KUJCE10408 fan remote
#define RF_DEFAULT_DRATE_KB   4.7988          // ~4.8 kBaud
#define RF_MIN_FREQ_MHZ       300.0
#define RF_MAX_FREQ_MHZ       464.0   // CC1101 covers 300-348.5 and 387-464 MHz
#define RF_MIN_DRATE_KB       0.6             // CC1101 datasheet minimum
#define RF_MAX_DRATE_KB       500.0
#define RF_MAX_PACKET_LEN     180             // max capture/replay bytes (holds 3-4+ frames even at 9.6 kBaud; CC1101 TX supports up to 255)
#define RF_CAPTURE_GAP_MS     60              // silence this long => packet done
#define RF_CAPTURE_RSSI_GATE  -80             // FALLBACK gate only; normally adaptive (baseline + margin)
#define RF_GATE_MARGIN_DB     16              // adaptive gate = baseline + 16 dB (ignores -92 dBm noise spikes)
#define RF_BASELINE_MAX_DBM   -85             // clamp baseline so holding button during settle can't poison the gate
#define RF_CAPTURE_SETTLE_MS  200             // ignore FIFO/RSSI this long after RX entry (AGC settling reads garbage-high RSSI)
#define RF_SCAN_SETTLE_MS     200             // auto-scan settling window per candidate
#define RF_CAPTURE_MIN_BYTES  3               // never COMPLETE on fewer bytes (settling noise is 1-2 bytes)
#define RF_SCAN_WINDOW_MS     1400            // max listen time per (mod, rate) candidate in auto-scan
#define RF_SCAN_BUF_LEN       256             // analysis buffer per candidate (up to 2048 bits for autocorrelation)
#define RF_SCAN_LOCK_SCORE    50              // minimum quality score (0..100) to declare a confident signal lock
#define RF_SEND_REPEAT_GAP_MS 8               // gap between repeated packets
#define RF_DEFAULT_REPEATS    1               // capture already holds 3-4 continuous frames (~150 ms = 1 press)

// ---------------------------------------------------------------------------
// T-Display v1.1 (ST7789V, 135x240) — HSPI / SPI2_HOST.
// VSPI is owned by the CC1101, so the panel MUST use SPI2_HOST explicitly.
// GPIO14 powers the onboard LCD and must be driven HIGH. GPIO4 = backlight.
// ---------------------------------------------------------------------------
#define PIN_TFT_SCLK       18
#define PIN_TFT_MOSI       19
#define PIN_TFT_CS         5
#define PIN_TFT_DC         16
#define PIN_TFT_RST        23
#define PIN_TFT_BL         4
#define PIN_TFT_PANEL_PWR  14

// ---------------------------------------------------------------------------
// Buttons (active LOW). GPIO35 is input-only with no internal pullup — the
// board provides an external one; GPIO0 (BOOT) has an internal pullup.
// ---------------------------------------------------------------------------
#define PIN_BTN_A    35
#define PIN_BTN_B    0
#define BTN_LONG_MS  700       // hold longer => long press
#define BTN_DEBOUNCE_MS 30

// ---------------------------------------------------------------------------
// Signal store (NVS)
// ---------------------------------------------------------------------------
#define SIG_MAX_COUNT      48
#define SIG_MAX_NAME       16
#define SIG_MAX_ROOM       16
#define SIG_MAX_APPLIANCE  24
#define SIG_DEFAULT_ROOM   "Lab"
#define SIG_MAX_ROOMS      12
#define SIG_MAX_APPLIANCES 24
#define SIG_MAX_LEN        180
#define SIG_MAX_REPEATS    50