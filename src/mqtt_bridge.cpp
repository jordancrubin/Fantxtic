/*
mqtt_bridge.cpp - Fantxtic
MQTT client with Home Assistant auto-discovery and Alexa voice entities.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#include "mqtt_bridge.h"
#include "app_state.h"
#include <Preferences.h>
#include <ArduinoJson.h>
#include <cctype>
#include <memory>

void MqttBridge::loadConfig(MqttConfig& cfg) {
  cfg = MqttConfig{};
  Preferences prefs;
  if (prefs.begin("mqtt", true)) {
    cfg.enabled = prefs.getBool("en", false);
    prefs.getString("host", cfg.host, sizeof(cfg.host));
    cfg.port = prefs.getUShort("port", 1883);
    prefs.getString("user", cfg.user, sizeof(cfg.user));
    prefs.getString("pass", cfg.pass, sizeof(cfg.pass));
    prefs.getString("base", cfg.baseTopic, sizeof(cfg.baseTopic));
    prefs.getString("ha", cfg.haPrefix, sizeof(cfg.haPrefix));
    prefs.end();
  }
  if (cfg.port == 0) cfg.port = 1883;
  if (!cfg.baseTopic[0]) strncpy(cfg.baseTopic, "fantxtic", sizeof(cfg.baseTopic) - 1);
  if (!cfg.haPrefix[0]) strncpy(cfg.haPrefix, "homeassistant", sizeof(cfg.haPrefix) - 1);
}

bool MqttBridge::saveConfig(const MqttConfig& cfg) {
  Preferences prefs;
  if (!prefs.begin("mqtt", false)) return false;
  prefs.putBool("en", cfg.enabled);
  prefs.putString("host", cfg.host);
  prefs.putUShort("port", cfg.port ? cfg.port : 1883);
  prefs.putString("user", cfg.user);
  prefs.putString("pass", cfg.pass);
  prefs.putString("base", cfg.baseTopic[0] ? cfg.baseTopic : "fantxtic");
  prefs.putString("ha", cfg.haPrefix[0] ? cfg.haPrefix : "homeassistant");
  prefs.end();
  return true;
}

void MqttBridge::slugify(const char* in, char* out, size_t outSize) {
  size_t j = 0;
  bool prevUnderscore = false;
  for (size_t i = 0; in && in[i] && j + 1 < outSize; i++) {
    unsigned char c = (unsigned char)in[i];
    if (isalnum(c)) {
      out[j++] = (char)tolower(c);
      prevUnderscore = false;
    }
    else if (!prevUnderscore && j > 0) {
      out[j++] = '_';
      prevUnderscore = true;
    }
  }
  while (j > 0 && out[j - 1] == '_') j--;
  out[j] = 0;
  if (j == 0 && outSize > 1) {
    out[0] = 'x';
    out[1] = 0;
  }
}

bool MqttBridge::findSignalCI(const char* room, const char* targetName,
                              char* outExactName, size_t outSize) const {
  if (!store_) return false;
  std::unique_ptr<SignalInfo[]> infos(new SignalInfo[SIG_MAX_COUNT]);
  int n = store_->list(infos.get(), SIG_MAX_COUNT);
  for (int i = 0; i < n; i++) {
    if (strcasecmp(infos[i].room, room) == 0 &&
        strcasecmp(infos[i].name, targetName) == 0) {
      if (outExactName && outSize > 0) {
        strncpy(outExactName, infos[i].name, outSize - 1);
        outExactName[outSize - 1] = 0;
      }
      return true;
    }
  }
  return false;
}

MqttBridge::RoomState& MqttBridge::stateForRoom(const char* room) {
  const char* r = (room && room[0]) ? room : SIG_DEFAULT_ROOM;
  for (int i = 0; i < SIG_MAX_ROOMS; i++) {
    if (roomStates_[i].room[0] && strcasecmp(roomStates_[i].room, r) == 0) {
      return roomStates_[i];
    }
  }
  for (int i = 0; i < SIG_MAX_ROOMS; i++) {
    if (!roomStates_[i].room[0]) {
      strncpy(roomStates_[i].room, r, SIG_MAX_ROOM);
      roomStates_[i].room[SIG_MAX_ROOM] = 0;
      roomStates_[i].fanOn = false;
      roomStates_[i].fanSpeed = 1;
      roomStates_[i].lightOn = false;
      return roomStates_[i];
    }
  }
  return roomStates_[0];
}

void MqttBridge::begin(SignalStore& store) {
  store_ = &store;
  net_.setTimeout(1);  // keep connect failures short so loop() stays responsive
  mqtt_.setBufferSize(1024);  // HA discovery payloads are ~500-750 bytes
  mqtt_.setSocketTimeout(2);
  mqtt_.setCallback([this](char* topic, byte* payload, unsigned int length) {
    this->onMessage(topic, payload, length);
  });
  reload();
}

void MqttBridge::reload() {
  if (mqtt_.connected()) {
    String lwt = String(cfg_.baseTopic) + "/status";
    mqtt_.publish(lwt.c_str(), "offline", true);
    mqtt_.disconnect();
  }
  loadConfig(cfg_);
  lastReconnectMs_ = 0;
  discoveryDirty_ = true;
  publishedTopics_.clear();
  if (enabled()) {
    mqtt_.setServer(cfg_.host, cfg_.port);
    Serial.printf("[mqtt] configured: %s:%u base=%s ha=%s\n",
                  cfg_.host, cfg_.port, cfg_.baseTopic, cfg_.haPrefix);
  }
  else {
    lastState_ = -1;
    Serial.println("[mqtt] disabled");
  }
}

void MqttBridge::republish() {
  discoveryDirty_ = true;
}

void MqttBridge::loop(bool busyRf) {
  if (!enabled() || WiFi.status() != WL_CONNECTED) return;
  if (busyRf) return;  // never stall active RF FIFO capture/scan

  if (!mqtt_.connected()) {
    uint32_t now = millis();
    if (lastReconnectMs_ == 0 || (uint32_t)(now - lastReconnectMs_) >= 10000) {
      lastReconnectMs_ = now;
      ensureConnected();
    }
    return;
  }

  mqtt_.loop();
  if (discoveryDirty_) {
    discoveryDirty_ = false;
    publishDiscovery();
  }
}

void MqttBridge::ensureConnected() {
  String clientId = "fantxtic-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  String lwtTopic = String(cfg_.baseTopic) + "/status";

  bool ok = false;
  if (cfg_.user[0]) {
    ok = mqtt_.connect(clientId.c_str(), cfg_.user, cfg_.pass,
                       lwtTopic.c_str(), 0, true, "offline");
  }
  else {
    ok = mqtt_.connect(clientId.c_str(), lwtTopic.c_str(), 0, true, "offline");
  }
  lastState_ = mqtt_.state();
  if (!ok) {
    Serial.printf("[mqtt] connect to %s:%u failed (rc=%d)\n",
                  cfg_.host, cfg_.port, lastState_);
    return;
  }

  Serial.printf("[mqtt] connected to %s:%u\n", cfg_.host, cfg_.port);
  mqtt_.publish(lwtTopic.c_str(), "online", true);

  // Subscribe to all Fantxtic command topics + Home Assistant birth topic.
  String subCmd = String(cfg_.baseTopic) + "/#";
  String subHa  = String(cfg_.haPrefix) + "/status";
  mqtt_.subscribe(subCmd.c_str());
  mqtt_.subscribe(subHa.c_str());

  discoveryDirty_ = true;
}

String MqttBridge::jsonEscape(const char* in) {
  String out;
  if (!in) return out;
  out.reserve(strlen(in) + 4);
  for (const char* p = in; *p; p++) {
    if (*p == '"' || *p == '\\') {
      out += '\\';
    }
    out += *p;
  }
  return out;
}

String MqttBridge::roomDeviceJson(const char* room, const char* rSlug) const {
  String mac = WiFi.macAddress();
  mac.replace(":", "");
  mac.toLowerCase();
  String ip = WiFi.localIP().toString();
  String safeRoom = jsonEscape(room);
  String d = "{\"ids\":[\"fantxtic_";
  d += mac;
  d += "_";
  d += rSlug;
  d += "\"],\"name\":\"";
  d += safeRoom;
  d += "\",\"sa\":\"";
  d += safeRoom;
  d += "\",\"mf\":\"Fantxtic\",\"mdl\":\"ESP32 CC1101\",\"sw\":\"";
  d += FW_VERSION;
  d += "\",\"cu\":\"http://";
  d += ip;
  d += "/\"}";
  return d;
}

void MqttBridge::publishDiscovery() {
  if (!mqtt_.connected() || !store_) return;

  String base = cfg_.baseTopic;
  String ha = cfg_.haPrefix;
  String avail = base + "/status";
  std::vector<String> activeTopics;

  char rooms[SIG_MAX_ROOMS][SIG_MAX_ROOM + 1];
  int nr = store_->listRooms(rooms, SIG_MAX_ROOMS);

  // 1) Smart Room Entities (Fan + Light) — one HA device per room so entities
  //    show as "<Room> Fan" / "<Room> Light" without a bridge name prefix.
  for (int r = 0; r < nr; r++) {
    char rSlug[24];
    slugify(rooms[r], rSlug, sizeof(rSlug));
    String dev = roomDeviceJson(rooms[r], rSlug);

    char tmp[SIG_MAX_NAME + 1];
    bool hasFanPwr  = findSignalCI(rooms[r], "fan power", tmp, sizeof(tmp));
    bool hasFanLow  = findSignalCI(rooms[r], "fan low", tmp, sizeof(tmp));
    bool hasFanMed  = findSignalCI(rooms[r], "fan medium", tmp, sizeof(tmp)) ||
                      findSignalCI(rooms[r], "fan med", tmp, sizeof(tmp));
    bool hasFanHigh = findSignalCI(rooms[r], "fan high", tmp, sizeof(tmp));
    bool has6Spd    = findSignalCI(rooms[r], "fan 1", tmp, sizeof(tmp)) ||
                      findSignalCI(rooms[r], "fan 2", tmp, sizeof(tmp)) ||
                      findSignalCI(rooms[r], "fan 3", tmp, sizeof(tmp)) ||
                      findSignalCI(rooms[r], "fan 4", tmp, sizeof(tmp)) ||
                      findSignalCI(rooms[r], "fan 5", tmp, sizeof(tmp)) ||
                      findSignalCI(rooms[r], "fan 6", tmp, sizeof(tmp));
    bool hasLight   = findSignalCI(rooms[r], "light power", tmp, sizeof(tmp));

    if (hasFanPwr || hasFanLow || hasFanMed || hasFanHigh || has6Spd) {
      String topic = ha + "/fan/fantxtic_" + rSlug + "_fan/config";
      String p = "{";
      p += "\"name\":\"Fan\",";
      p += "\"uniq_id\":\"fantxtic_" + String(rSlug) + "_fan\",";
      p += "\"avty_t\":\"" + avail + "\",";
      p += "\"cmd_t\":\"" + base + "/" + rSlug + "/fan/set\",";
      p += "\"stat_t\":\"" + base + "/" + rSlug + "/fan/state\",";
      p += "\"opt\":true,";
      if (has6Spd || hasFanLow || hasFanMed || hasFanHigh) {
        p += "\"pct_cmd_t\":\"" + base + "/" + rSlug + "/fan/speed/set\",";
        p += "\"pct_stat_t\":\"" + base + "/" + rSlug + "/fan/speed/state\",";
        p += "\"spd_rng_max\":"; p += has6Spd ? "6," : "3,";
      }
      p += "\"dev\":" + dev + "}";
      mqtt_.publish(topic.c_str(), p.c_str(), true);
      activeTopics.push_back(topic);
    }

    if (hasLight) {
      String topic = ha + "/light/fantxtic_" + rSlug + "_light/config";
      String p = "{";
      p += "\"name\":\"Light\",";
      p += "\"uniq_id\":\"fantxtic_" + String(rSlug) + "_light\",";
      p += "\"avty_t\":\"" + avail + "\",";
      p += "\"cmd_t\":\"" + base + "/" + rSlug + "/light/set\",";
      p += "\"stat_t\":\"" + base + "/" + rSlug + "/light/state\",";
      p += "\"opt\":true,";
      p += "\"dev\":" + dev + "}";
      mqtt_.publish(topic.c_str(), p.c_str(), true);
      activeTopics.push_back(topic);
    }
  }

  // 2) Individual MQTT `button` entity for EVERY saved signal in every room.
  std::unique_ptr<SignalInfo[]> infos(new SignalInfo[SIG_MAX_COUNT]);
  int ns = store_->list(infos.get(), SIG_MAX_COUNT);
  for (int i = 0; i < ns; i++) {
    char rSlug[24], nSlug[24];
    slugify(infos[i].room, rSlug, sizeof(rSlug));
    slugify(infos[i].name, nSlug, sizeof(nSlug));
    String dev = roomDeviceJson(infos[i].room, rSlug);

    String topic = ha + "/button/fantxtic_" + rSlug + "_" + nSlug + "/config";
    String p = "{";
    p += "\"name\":\"" + jsonEscape(infos[i].name) + "\",";
    p += "\"uniq_id\":\"fantxtic_" + String(rSlug) + "_" + String(nSlug) + "\",";
    p += "\"avty_t\":\"" + avail + "\",";
    p += "\"cmd_t\":\"" + base + "/" + rSlug + "/" + nSlug + "/press\",";
    p += "\"dev\":" + dev + "}";
    mqtt_.publish(topic.c_str(), p.c_str(), true);
    activeTopics.push_back(topic);
  }

  // 3) Clear retained discovery topics for any signals/rooms deleted or renamed.
  int cleared = 0;
  for (const auto& oldTopic : publishedTopics_) {
    bool stillActive = false;
    for (const auto& cur : activeTopics) {
      if (cur == oldTopic) {
        stillActive = true;
        break;
      }
    }
    if (!stillActive) {
      mqtt_.publish(oldTopic.c_str(), "", true);
      Serial.printf("[mqtt] cleared stale discovery %s\n", oldTopic.c_str());
      cleared++;
    }
  }
  publishedTopics_ = std::move(activeTopics);
  Serial.printf("[mqtt] published HA discovery (%d rooms, %d signals, %d cleared)\n",
                nr, ns, cleared);
}

void MqttBridge::notifySignalSent(const char* room, const char* name) {
  if (!mqtt_.connected() || !room || !name) return;
  char rSlug[24];
  slugify(room, rSlug, sizeof(rSlug));
  String base = cfg_.baseTopic;
  RoomState& st = stateForRoom(room);

  if (strcasecmp(name, "fan low") == 0) {
    st.fanOn = true; st.fanSpeed = 1;
    mqtt_.publish((base + "/" + rSlug + "/fan/state").c_str(), "ON", true);
    mqtt_.publish((base + "/" + rSlug + "/fan/speed/state").c_str(), "1", true);
  }
  else if (strcasecmp(name, "fan med") == 0 ||
           strcasecmp(name, "fan medium") == 0) {
    st.fanOn = true; st.fanSpeed = 2;
    mqtt_.publish((base + "/" + rSlug + "/fan/state").c_str(), "ON", true);
    mqtt_.publish((base + "/" + rSlug + "/fan/speed/state").c_str(), "2", true);
  }
  else if (strcasecmp(name, "fan high") == 0) {
    st.fanOn = true; st.fanSpeed = 3;
    mqtt_.publish((base + "/" + rSlug + "/fan/state").c_str(), "ON", true);
    mqtt_.publish((base + "/" + rSlug + "/fan/speed/state").c_str(), "3", true);
  }
  else if (strncasecmp(name, "fan ", 4) == 0 && name[4] >= '1' &&
           name[4] <= '6' && name[5] == 0) {
    st.fanOn = true; st.fanSpeed = (uint8_t)(name[4] - '0');
    mqtt_.publish((base + "/" + rSlug + "/fan/state").c_str(), "ON", true);
    mqtt_.publish((base + "/" + rSlug + "/fan/speed/state").c_str(),
                  String(st.fanSpeed).c_str(), true);
  }
  else if (strcasecmp(name, "fan power") == 0) {
    st.fanOn = !st.fanOn;
    mqtt_.publish((base + "/" + rSlug + "/fan/state").c_str(),
                  st.fanOn ? "ON" : "OFF", true);
    mqtt_.publish((base + "/" + rSlug + "/fan/speed/state").c_str(),
                  st.fanOn ? String(st.fanSpeed).c_str() : "0", true);
  }
  else if (strcasecmp(name, "light power") == 0) {
    st.lightOn = !st.lightOn;
    mqtt_.publish((base + "/" + rSlug + "/light/state").c_str(),
                  st.lightOn ? "ON" : "OFF", true);
  }
}

void MqttBridge::onMessage(char* topic, byte* payload, unsigned int length) {
  String t(topic);
  String msg;
  msg.reserve(length + 1);
  for (unsigned int i = 0; i < length; i++) msg += (char)payload[i];
  msg.trim();

  // Home Assistant restarted -> re-publish discovery configs!
  if (t == String(cfg_.haPrefix) + "/status") {
    if (msg.equalsIgnoreCase("online")) {
      Serial.println("[mqtt] HA online — republishing discovery");
      discoveryDirty_ = true;
    }
    return;
  }

  String base = String(cfg_.baseTopic) + "/";
  if (!t.startsWith(base)) return;
  String rel = t.substring(base.length());

  // Ignore our own status/state topics (which we subscribe to via base/#).
  if (rel == "status" || rel.endsWith("/state")) return;

  Serial.printf("[mqtt] rx %s = %s\n", rel.c_str(), msg.c_str());

  // 1) Generic direct JSON trigger: <base>/send
  if (rel == "send") {
    DynamicJsonDocument doc(256);
    if (!deserializeJson(doc, msg)) {
      const char* name = doc["name"] | "";
      const char* room = doc["room"] | SIG_DEFAULT_ROOM;
      uint8_t reps = doc["repeats"] | 0;
      if (name[0]) {
        enqueueCommand(CMD_SEND, name, reps, 0, 0, 0, 0, 0, room);
      }
    }
    return;
  }

  // Remaining command topics have form: <room_slug>/...
  int slash = rel.indexOf('/');
  if (slash <= 0) return;
  String rSlug = rel.substring(0, slash);
  String rest  = rel.substring(slash + 1);

  // Match room_slug back to its real room name.
  char rooms[SIG_MAX_ROOMS][SIG_MAX_ROOM + 1];
  int nr = store_->listRooms(rooms, SIG_MAX_ROOMS);
  const char* realRoom = nullptr;
  for (int i = 0; i < nr; i++) {
    char s[24];
    slugify(rooms[i], s, sizeof(s));
    if (rSlug == s) {
      realRoom = rooms[i];
      break;
    }
  }
  if (!realRoom) return;

  char exact[SIG_MAX_NAME + 1];
  RoomState& st = stateForRoom(realRoom);

  // 2) Smart room Fan ON/OFF: <room>/fan/set
  if (rest == "fan/set") {
    if (msg.equalsIgnoreCase("ON")) {
      char target[16] = {0};
      bool matched = false;
      if (findSignalCI(realRoom, "fan 1", exact, sizeof(exact))) {
        int s = st.fanSpeed >= 1 && st.fanSpeed <= 6 ? st.fanSpeed : 1;
        snprintf(target, sizeof(target), "fan %d", s);
        matched = findSignalCI(realRoom, target, exact, sizeof(exact)) ||
                  findSignalCI(realRoom, "fan 1", exact, sizeof(exact));
      }
      if (!matched) {
        if (st.fanSpeed == 3) {
          matched = findSignalCI(realRoom, "fan high", exact, sizeof(exact));
        }
        else if (st.fanSpeed == 2) {
          matched = findSignalCI(realRoom, "fan medium", exact, sizeof(exact)) ||
                    findSignalCI(realRoom, "fan med", exact, sizeof(exact));
        }
        else {
          matched = findSignalCI(realRoom, "fan low", exact, sizeof(exact));
        }
      }
      if (!matched) {
        matched = findSignalCI(realRoom, "fan low", exact, sizeof(exact)) ||
                  findSignalCI(realRoom, "fan power", exact, sizeof(exact));
      }
      if (!matched) return;
      st.fanOn = true;
      enqueueCommand(CMD_SEND, exact, 0, 0, 0, 0, 0, 0, realRoom);
    }
    else if (msg.equalsIgnoreCase("OFF")) {
      if (findSignalCI(realRoom, "fan power", exact, sizeof(exact))) {
        st.fanOn = true;
        enqueueCommand(CMD_SEND, exact, 0, 0, 0, 0, 0, 0, realRoom);
      }
    }
    return;
  }

  // 3) Smart room Fan speed (0..6 or 0..3): <room>/fan/speed/set
  if (rest == "fan/speed/set") {
    int spd = msg.toInt();
    if (spd <= 0) {
      if (findSignalCI(realRoom, "fan power", exact, sizeof(exact))) {
        st.fanOn = true;
        enqueueCommand(CMD_SEND, exact, 0, 0, 0, 0, 0, 0, realRoom);
      }
    }
    else {
      char target6[12];
      snprintf(target6, sizeof(target6), "fan %d", spd > 6 ? 6 : spd);
      bool matched = findSignalCI(realRoom, target6, exact, sizeof(exact));
      if (!matched) {
        if (spd >= 3) {
          matched = findSignalCI(realRoom, "fan high", exact, sizeof(exact));
        }
        else if (spd == 2) {
          matched = findSignalCI(realRoom, "fan medium", exact, sizeof(exact)) ||
                    findSignalCI(realRoom, "fan med", exact, sizeof(exact));
        }
        else {
          matched = findSignalCI(realRoom, "fan low", exact, sizeof(exact));
        }
      }
      if (matched) {
        enqueueCommand(CMD_SEND, exact, 0, 0, 0, 0, 0, 0, realRoom);
      }
    }
    return;
  }

  // 4) Smart room Light ON/OFF: <room>/light/set
  if (rest == "light/set") {
    if (findSignalCI(realRoom, "light power", exact, sizeof(exact))) {
      // Align optimistic state with requested ON/OFF before notifySignalSent flips it.
      if (msg.equalsIgnoreCase("ON")) st.lightOn = false;
      else if (msg.equalsIgnoreCase("OFF")) st.lightOn = true;
      enqueueCommand(CMD_SEND, exact, 0, 0, 0, 0, 0, 0, realRoom);
    }
    return;
  }

  // 5) Individual signal button press: <room>/<signal_slug>/press
  if (rest.endsWith("/press")) {
    String nSlug = rest.substring(0, rest.length() - 6);
    std::unique_ptr<SignalInfo[]> infos(new SignalInfo[SIG_MAX_COUNT]);
    int ns = store_->list(infos.get(), SIG_MAX_COUNT);
    for (int i = 0; i < ns; i++) {
      if (strcasecmp(infos[i].room, realRoom) != 0) continue;
      char s[24];
      slugify(infos[i].name, s, sizeof(s));
      if (nSlug == s) {
        enqueueCommand(CMD_SEND, infos[i].name, 0, 0, 0, 0, 0, 0, infos[i].room);
        return;
      }
    }
  }
}
