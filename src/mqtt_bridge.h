/*
mqtt_bridge.h - Fantxtic
MQTT client with Home Assistant auto-discovery and Alexa voice entities.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <vector>
#include "signal_store.h"

struct MqttConfig {
  bool enabled = false;
  char host[64] = "";
  uint16_t port = 1883;
  char user[32] = "";
  char pass[48] = "";
  char baseTopic[32] = "fantxtic";
  char haPrefix[32] = "homeassistant";
};

// MQTT bridge for Home Assistant (auto-discovery) and Alexa (via HA).
//
// Runs strictly on the loop() task (core 1). Web handlers only read snapshots
// or persist config to NVS and enqueue CMD_MQTT_RELOAD / CMD_MQTT_REPUBLISH.
//
// Published Home Assistant Discovery entities (retained):
//   - Per room with fan signals (`fan power`, `fan low/med/high`):
//       MQTT `fan` entity ("<Room> Fan") with 3-speed percentage control
//       (1=low, 2=med, 3=high, 0=off) — works natively with Alexa voice!
//   - Per room with `light power`:
//       MQTT `light` entity ("<Room> Light") — ON/OFF via Alexa / HA!
//   - Per saved signal in every room:
//       MQTT `button` entity ("<Room> <Signal>") for direct press triggers.
//   - Generic direct command topic: `<base>/send` with JSON
//       {"room":"Lab","name":"fan high","repeats":1}
class MqttBridge {
public:
  static void loadConfig(MqttConfig& cfg);
  static bool saveConfig(const MqttConfig& cfg);

  void begin(SignalStore& store);
  void reload();           // reload config from NVS and reconnect
  void republish();        // re-send HA discovery configs (e.g. after signal changes)
  void loop(bool busyRf);  // call from loop(); skipped when capturing/scanning

  // Publish optimistic HA state updates whenever a signal is transmitted.
  void notifySignalSent(const char* room, const char* name);

  bool enabled() const { return cfg_.enabled && cfg_.host[0] != 0; }
  bool connected() { return mqtt_.connected(); }
  int lastState() const { return lastState_; }
  const MqttConfig& config() const { return cfg_; }

private:
  void ensureConnected();
  void publishDiscovery();
  void onMessage(char* topic, byte* payload, unsigned int length);
  bool findSignalCI(const char* room, const char* targetName,
                    char* outExactName, size_t outSize) const;
  static void slugify(const char* in, char* out, size_t outSize);
  static String jsonEscape(const char* in);
  String roomDeviceJson(const char* room, const char* rSlug) const;

  SignalStore* store_ = nullptr;
  WiFiClient net_;
  PubSubClient mqtt_{net_};
  MqttConfig cfg_{};
  uint32_t lastReconnectMs_ = 0;
  int lastState_ = -1;
  bool discoveryDirty_ = false;
  std::vector<String> publishedTopics_;

  // Per-room optimistic state cache (indexed by room list order).
  struct RoomState {
    char room[SIG_MAX_ROOM + 1];
    bool fanOn;
    uint8_t fanSpeed;  // 1..3 (last active speed)
    bool lightOn;
  };
  RoomState roomStates_[SIG_MAX_ROOMS] = {};
  RoomState& stateForRoom(const char* room);
};
