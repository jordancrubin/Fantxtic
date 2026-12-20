/*
alexa_bridge.h - Fantxtic
Direct local Alexa integration via Philips Hue v1 bridge emulation.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <AsyncUDP.h>
#include <ESPAsyncWebServer.h>
#include "signal_store.h"

// Direct local Alexa integration via Philips Hue v1 bridge emulation.
//
// No cloud, no Alexa skill, and no Home Assistant required: an Amazon Echo on
// the same Wi-Fi discovers Fantxtic over SSDP (UDP 239.255.255.250:1900) and
// controls devices directly over the existing port-80 AsyncWebServer:
//   - "<Room> Fan"       (3-speed Low/Med/High or 6-speed Fan 1..6 via brightness)
//   - "<Room> Light"     (On/Off + optional Light Higher/Lower dimming)
//   - "<Room> <Button>"  (every additional button such as Fan Reverse, Light
//                         Higher/Lower, outlets, blinds, fireplaces, etc.)
class AlexaBridge {
public:
  enum DevKind : uint8_t {
    DEV_FAN    = 0,
    DEV_LIGHT  = 1,
    DEV_BUTTON = 2,
  };

  struct Device {
    uint8_t id;                      // 1-based Hue light ID
    char name[48];                   // e.g. "Lab Fan", "Dining Room Fan Reverse"
    char room[SIG_MAX_ROOM + 1];     // e.g. "Lab"
    char signal[SIG_MAX_NAME + 1];   // exact signal name for DEV_BUTTON
    uint8_t kind;                    // DevKind (DEV_FAN / DEV_LIGHT / DEV_BUTTON)
    uint8_t fanSpeeds;               // 0, 3 (Low/Med/High), or 6 (Fan 1..6)
    uint16_t uidHash;                // stable uniqueid hash across list changes
    bool on;
    uint8_t bri;                     // 1..254
    uint32_t lastAlexaMs;            // debounce guard against self-toggle
  };

  static const size_t MAX_DEVICES = 48;

  static bool loadEnabled();
  static bool saveEnabled(bool en);

  void begin(SignalStore& store, AsyncWebServer& server);
  void setEnabled(bool en);
  bool enabled() const { return enabled_; }
  bool ssdpRunning() const { return ssdpOk_; }

  // Rebuild device list from SignalStore (preserves on/bri/lastAlexaMs state).
  void refreshDevices();
  size_t listDevices(Device* out, size_t max) const;

  // Keep optimistic Alexa state synced when signals are sent from Web UI/MQTT.
  void notifySignalSent(const char* room, const char* name);

  // Register Hue routes LAST on the AsyncWebServer (after /api/v1/*).
  void attachRoutes(AsyncWebServer& server);

private:
  void startSsdp();
  void stopSsdp();
  void handleSsdpPacket(AsyncUDPPacket& pkt);
  void handleDescriptionXml(AsyncWebServerRequest* req);
  void handleHueApi(AsyncWebServerRequest* req);
  String buildLightJson(const Device& d) const;
  String buildConfigJson() const;
  String bridgeId() const;
  String macHexLower() const;
  bool findSignalCI(const char* room, const char* targetName,
                    char* outExact, size_t outSize) const;
  bool findAnySignalCI(const char* room, const char* const* names, size_t count,
                       char* outExact, size_t outSize) const;

  SignalStore* store_ = nullptr;
  AsyncUDP udp_;
  SemaphoreHandle_t mutex_ = nullptr;
  bool enabled_ = true;
  bool ssdpOk_ = false;
  Device devices_[MAX_DEVICES] = {};
  size_t deviceCount_ = 0;

  char bodyBuf_[256] = {0};
  size_t bodyLen_ = 0;
};
