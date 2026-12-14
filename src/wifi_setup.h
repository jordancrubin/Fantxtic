/*
wifi_setup.h - Fantxtic
Wi-Fi station manager with fallback AP provisioning portal.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#pragma once
// ============================================================================
// Wi-Fi provisioning (NVS-backed).
//
//   GET  /cfg                 built-in setup page (scan dropdown + password)
//   GET  /api/v1/wifi/scan    [{"name":..,"val":..,"rssi":..}, ...]
//   POST /api/v1/wifi         {"ssid":"..","pass":".."} -> save + connect
//   GET  /api/v1/wifi/status  WAIT | SUCCESS | FAIL | IDLE
//
// Credentials persist in NVS (namespace "wifi"). On boot: NVS creds win over
// the config.h defaults. The setup AP (AP_FALLBACK_SSID) is ALWAYS open in
// AP+STA mode, so /cfg is reachable at 192.168.4.1 even while connected to
// the home network — no reflash needed to change Wi-Fi.
//
// The /cfg endpoints are unauthenticated by design (provisioning must work
// before any credentials exist). Restrict at the AP/firewall if deployed.
// ============================================================================

#include <Arduino.h>
#include <ESPAsyncWebServer.h>

class WifiSetup {
public:
  // Connect STA (NVS creds, else config.h defaults) and open the setup AP.
  void begin();

  // Register /cfg + /api/v1/wifi/* on the running web server.
  void attach(AsyncWebServer& server);

private:
  static bool loadCreds(String& ssid, String& pass);
  static bool saveCreds(const String& ssid, const String& pass);

  void handleCfgPage(AsyncWebServerRequest* req);
  void handleScan(AsyncWebServerRequest* req);
  void handleConnect(AsyncWebServerRequest* req);
  void handleStatus(AsyncWebServerRequest* req);

  bool     testing_     = false;
  uint32_t testStartMs_ = 0;

  // POST body staging (async task context; request handler runs after the
  // body handler completes, so no locking needed).
  char   bodyBuf_[160];
  size_t bodyLen_ = 0;
};