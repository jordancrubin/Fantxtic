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
// controls each room's Fan (ON/OFF + brightness mapped to Low/Med/High) and
// Light (ON/OFF) directly over the existing port-80 AsyncWebServer.
//
// Exposed virtual devices (derived automatically from SignalStore rooms):
//   - "<Room> Fan"   (if room has fan power / fan low / fan med / fan high)
//                    ON/OFF + 1-33% => fan low, 34-66% => fan med, 67-100% => fan high
//   - "<Room> Light" (if room has light power)
//                    ON/OFF => light power
class AlexaBridge {
public:
  struct Device {
    uint8_t id;                   // 1-based Hue light ID
    char name[40];                // e.g. "Lab Fan", "Lab Light"
    char room[SIG_MAX_ROOM + 1];  // e.g. "Lab"
    bool isFan;                   // true = Fan (dimmable speeds), false = Light
    bool on;
    uint8_t bri;                  // 1..254 (for Fan: ~84=low, ~168=med, 254=high)
    uint32_t lastAlexaMs;         // debounce guard against self-toggle from notifySignalSent
  };

  static const size_t MAX_DEVICES = SIG_MAX_ROOMS * 2;

  static bool loadEnabled();
  static bool saveEnabled(bool en);

  void begin(SignalStore& store, AsyncWebServer& server);
  void setEnabled(bool en);
  bool enabled() const { return enabled_; }
  bool ssdpRunning() const { return ssdpOk_; }

  // Rebuild device list from SignalStore (preserves on/bri state for existing
  // rooms). Safe to call from web or loop task (guarded internally).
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
  String bridgeId() const;
  String macHexLower() const;
  bool findSignalCI(const char* room, const char* targetName,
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
