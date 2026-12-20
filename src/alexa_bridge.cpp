/*
alexa_bridge.cpp - Fantxtic
Direct local Alexa integration via Philips Hue v1 bridge emulation.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#include "alexa_bridge.h"
#include "app_state.h"
#include <Preferences.h>
#include <ArduinoJson.h>
#include <memory>

static const IPAddress SSDP_MCAST(239, 255, 255, 250);
static const uint16_t SSDP_PORT = 1900;

namespace {
uint16_t hashDeviceUid(const char* room, uint8_t kind, const char* sig) {
  uint32_t h = 2166136261u;
  auto mix = [&](const char* s) {
    for (; s && *s; s++) {
      uint8_t c = (uint8_t)tolower((unsigned char)*s);
      h ^= c;
      h *= 16777619u;
    }
  };
  mix(room);
  h ^= kind;
  h *= 16777619u;
  mix(sig);
  uint16_t r = (uint16_t)((h >> 16) ^ (h & 0xFFFF));
  return r == 0 ? 1 : r;
}

bool isCoreFanSignal(const char* name) {
  return strcasecmp(name, "fan power") == 0 ||
         strcasecmp(name, "fan stop") == 0 ||
         strcasecmp(name, "fan off") == 0 ||
         strcasecmp(name, "fan low") == 0 ||
         strcasecmp(name, "fan med") == 0 ||
         strcasecmp(name, "fan medium") == 0 ||
         strcasecmp(name, "fan high") == 0 ||
         strcasecmp(name, "fan 1") == 0 ||
         strcasecmp(name, "fan 2") == 0 ||
         strcasecmp(name, "fan 3") == 0 ||
         strcasecmp(name, "fan 4") == 0 ||
         strcasecmp(name, "fan 5") == 0 ||
         strcasecmp(name, "fan 6") == 0;
}

bool isCoreLightPowerSignal(const char* name) {
  return strcasecmp(name, "light power") == 0 ||
         strcasecmp(name, "light on") == 0 ||
         strcasecmp(name, "light off") == 0;
}

void appendJsonEsc(String& out, const char* s) {
  for (const char* p = s; p && *p; p++) {
    if (*p == '"' || *p == '\\') out += '\\';
    out += *p;
  }
}
}  // namespace

bool AlexaBridge::loadEnabled() {
  bool en = true;  // enabled by default for instant "Alexa, discover devices"
  Preferences prefs;
  if (prefs.begin("alexa", true)) {
    en = prefs.getBool("en", true);
    prefs.end();
  }
  return en;
}

bool AlexaBridge::saveEnabled(bool en) {
  Preferences prefs;
  if (!prefs.begin("alexa", false)) return false;
  prefs.putBool("en", en);
  prefs.end();
  return true;
}

void AlexaBridge::begin(SignalStore& store, AsyncWebServer& server) {
  store_ = &store;
  if (!mutex_) mutex_ = xSemaphoreCreateMutex();
  enabled_ = loadEnabled();
  refreshDevices();
  attachRoutes(server);
  if (enabled_) startSsdp();
  Serial.printf("[alexa] ready: %s (%u virtual devices)\n",
                enabled_ ? "enabled" : "disabled", (unsigned)deviceCount_);
}

void AlexaBridge::setEnabled(bool en) {
  enabled_ = en;
  saveEnabled(en);
  if (enabled_) {
    refreshDevices();
    startSsdp();
  }
  else {
    stopSsdp();
  }
  Serial.printf("[alexa] %s\n", enabled_ ? "enabled" : "disabled");
}

void AlexaBridge::startSsdp() {
  if (ssdpOk_) return;
  if (udp_.listenMulticast(SSDP_MCAST, SSDP_PORT)) {
    udp_.onPacket([this](AsyncUDPPacket pkt) { handleSsdpPacket(pkt); });
    ssdpOk_ = true;
    Serial.println("[alexa] SSDP multicast listener started (239.255.255.250:1900)");
  }
  else {
    Serial.println("[alexa] SSDP multicast listen failed");
  }
}

void AlexaBridge::stopSsdp() {
  if (!ssdpOk_) return;
  udp_.close();
  ssdpOk_ = false;
  Serial.println("[alexa] SSDP listener stopped");
}

String AlexaBridge::macHexLower() const {
  String mac = WiFi.macAddress();
  mac.replace(":", "");
  mac.toLowerCase();
  return mac;
}

String AlexaBridge::bridgeId() const {
  String m = macHexLower();
  m.toUpperCase();
  if (m.length() == 12) {
    return m.substring(0, 6) + "FFFE" + m.substring(6);
  }
  return "001788FFFE123456";
}

bool AlexaBridge::findSignalCI(const char* room, const char* targetName,
                               char* outExact, size_t outSize) const {
  if (!store_) return false;
  std::unique_ptr<SignalInfo[]> infos(new SignalInfo[SIG_MAX_COUNT]);
  int n = store_->list(infos.get(), SIG_MAX_COUNT);
  for (int i = 0; i < n; i++) {
    if (strcasecmp(infos[i].room, room) == 0 &&
        strcasecmp(infos[i].name, targetName) == 0) {
      if (outExact && outSize > 0) {
        strncpy(outExact, infos[i].name, outSize - 1);
        outExact[outSize - 1] = 0;
      }
      return true;
    }
  }
  return false;
}

bool AlexaBridge::findAnySignalCI(const char* room, const char* const* names,
                                  size_t count, char* outExact,
                                  size_t outSize) const {
  for (size_t i = 0; i < count; i++) {
    if (findSignalCI(room, names[i], outExact, outSize)) return true;
  }
  return false;
}

void AlexaBridge::refreshDevices() {
  if (!store_ || !mutex_) return;

  // Read rooms and signals BEFORE taking mutex_ (keeps lock hold tiny and avoids
  // heap allocations while holding mutex_).
  char rooms[SIG_MAX_ROOMS][SIG_MAX_ROOM + 1];
  int nr = store_->listRooms(rooms, SIG_MAX_ROOMS);
  std::unique_ptr<SignalInfo[]> sigs(new SignalInfo[SIG_MAX_COUNT]);
  int ns = sigs ? store_->list(sigs.get(), SIG_MAX_COUNT) : 0;

  auto roomHas = [&](const char* room, const char* target) -> bool {
    for (int i = 0; i < ns; i++) {
      if (strcasecmp(sigs[i].room, room) == 0 &&
          strcasecmp(sigs[i].name, target) == 0) {
        return true;
      }
    }
    return false;
  };

  xSemaphoreTake(mutex_, portMAX_DELAY);

  std::unique_ptr<Device[]> oldDevs(new Device[MAX_DEVICES]);
  size_t oldCount = deviceCount_;
  if (oldDevs && oldCount > 0) {
    memcpy(oldDevs.get(), devices_, oldCount * sizeof(Device));
  }

  auto restoreState = [&](Device& d) {
    if (!oldDevs) return;
    for (size_t i = 0; i < oldCount; i++) {
      if (strcasecmp(oldDevs[i].room, d.room) == 0 &&
          oldDevs[i].kind == d.kind &&
          strcasecmp(oldDevs[i].signal, d.signal) == 0) {
        d.on = oldDevs[i].on;
        d.bri = oldDevs[i].bri;
        d.lastAlexaMs = oldDevs[i].lastAlexaMs;
        return;
      }
    }
  };

  deviceCount_ = 0;

  for (int r = 0; r < nr; r++) {
    const char* rm = rooms[r];
    bool has6Spd = roomHas(rm, "fan 1") || roomHas(rm, "fan 2") ||
                   roomHas(rm, "fan 3") || roomHas(rm, "fan 4") ||
                   roomHas(rm, "fan 5") || roomHas(rm, "fan 6");
    bool has3Spd = roomHas(rm, "fan low") || roomHas(rm, "fan med") ||
                   roomHas(rm, "fan medium") || roomHas(rm, "fan high");
    bool hasFanPwr = roomHas(rm, "fan power") || roomHas(rm, "fan stop") ||
                     roomHas(rm, "fan off");
    bool hasLight = roomHas(rm, "light power") || roomHas(rm, "light on") ||
                    roomHas(rm, "light off");

    if ((hasFanPwr || has3Spd || has6Spd) && deviceCount_ < MAX_DEVICES) {
      Device& d = devices_[deviceCount_++];
      memset(&d, 0, sizeof(d));
      d.id = (uint8_t)deviceCount_;
      snprintf(d.name, sizeof(d.name), "%s Fan", rm);
      strncpy(d.room, rm, SIG_MAX_ROOM);
      d.kind = DEV_FAN;
      d.fanSpeeds = has6Spd ? 6 : (has3Spd ? 3 : 0);
      d.uidHash = hashDeviceUid(rm, DEV_FAN, "");
      d.on = false;
      d.bri = 85;
      restoreState(d);
    }

    if (hasLight && deviceCount_ < MAX_DEVICES) {
      Device& d = devices_[deviceCount_++];
      memset(&d, 0, sizeof(d));
      d.id = (uint8_t)deviceCount_;
      snprintf(d.name, sizeof(d.name), "%s Light", rm);
      strncpy(d.room, rm, SIG_MAX_ROOM);
      d.kind = DEV_LIGHT;
      d.uidHash = hashDeviceUid(rm, DEV_LIGHT, "");
      d.on = false;
      d.bri = 254;
      restoreState(d);
    }

    // Expose every additional button (Fan Reverse, Light Higher/Lower, custom
    // outlets/blinds/fireplaces, etc.) as its own directly addressable Alexa
    // device "<Room> <Button>".
    for (int i = 0; i < ns && deviceCount_ < MAX_DEVICES; i++) {
      if (strcasecmp(sigs[i].room, rm) != 0) continue;
      if (isCoreFanSignal(sigs[i].name) || isCoreLightPowerSignal(sigs[i].name)) {
        continue;
      }
      Device& d = devices_[deviceCount_++];
      memset(&d, 0, sizeof(d));
      d.id = (uint8_t)deviceCount_;
      snprintf(d.name, sizeof(d.name), "%s %s", rm, sigs[i].name);
      strncpy(d.room, rm, SIG_MAX_ROOM);
      strncpy(d.signal, sigs[i].name, SIG_MAX_NAME);
      d.kind = DEV_BUTTON;
      d.uidHash = hashDeviceUid(rm, DEV_BUTTON, sigs[i].name);
      d.on = false;
      d.bri = 254;
      restoreState(d);
    }
  }
  xSemaphoreGive(mutex_);
}

size_t AlexaBridge::listDevices(Device* out, size_t max) const {
  if (!mutex_) return 0;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  size_t n = deviceCount_ < max ? deviceCount_ : max;
  memcpy(out, devices_, n * sizeof(Device));
  xSemaphoreGive(mutex_);
  return n;
}

void AlexaBridge::notifySignalSent(const char* room, const char* name) {
  if (!mutex_ || !room || !name) return;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  uint32_t now = millis();
  for (size_t i = 0; i < deviceCount_; i++) {
    Device& d = devices_[i];
    if (strcasecmp(d.room, room) != 0) continue;
    // Never clobber state set by an Alexa PUT within the last 3 seconds.
    if ((uint32_t)(now - d.lastAlexaMs) < 3000) continue;

    if (d.kind == DEV_FAN) {
      if (strcasecmp(name, "fan low") == 0)         { d.on = true; d.bri = 85; }
      else if (strcasecmp(name, "fan med") == 0 ||
               strcasecmp(name, "fan medium") == 0) { d.on = true; d.bri = 170; }
      else if (strcasecmp(name, "fan high") == 0)   { d.on = true; d.bri = 254; }
      else if (strcasecmp(name, "fan 1") == 0)      { d.on = true; d.bri = 42; }
      else if (strcasecmp(name, "fan 2") == 0)      { d.on = true; d.bri = 85; }
      else if (strcasecmp(name, "fan 3") == 0)      { d.on = true; d.bri = 127; }
      else if (strcasecmp(name, "fan 4") == 0)      { d.on = true; d.bri = 170; }
      else if (strcasecmp(name, "fan 5") == 0)      { d.on = true; d.bri = 212; }
      else if (strcasecmp(name, "fan 6") == 0)      { d.on = true; d.bri = 254; }
      else if (strcasecmp(name, "fan stop") == 0 ||
               strcasecmp(name, "fan off") == 0)    { d.on = false; }
      else if (strcasecmp(name, "fan power") == 0)  { d.on = !d.on; }
    }
    else if (d.kind == DEV_LIGHT) {
      if (strcasecmp(name, "light on") == 0)        { d.on = true; }
      else if (strcasecmp(name, "light off") == 0)  { d.on = false; }
      else if (strcasecmp(name, "light power") == 0){ d.on = !d.on; }
    }
  }
  xSemaphoreGive(mutex_);
}

void AlexaBridge::handleSsdpPacket(AsyncUDPPacket& pkt) {
  if (!enabled_ || WiFi.status() != WL_CONNECTED) return;
  size_t len = pkt.length();
  if (len == 0 || len > 512) return;
  char buf[513];
  memcpy(buf, pkt.data(), len);
  buf[len] = 0;

  if (strstr(buf, "M-SEARCH") == nullptr) return;
  const char* st = nullptr;
  if (strstr(buf, "device:basic:1") != nullptr) {
    st = "urn:schemas-upnp-org:device:basic:1";
  }
  else if (strstr(buf, "upnp:rootdevice") != nullptr) {
    st = "upnp:rootdevice";
  }
  else if (strstr(buf, "ssdp:all") != nullptr) {
    st = "urn:schemas-upnp-org:device:basic:1";
  }
  else {
    return;
  }

  String ip = WiFi.localIP().toString();
  String mac = macHexLower();
  String bid = bridgeId();

  String resp;
  resp.reserve(340);
  resp += "HTTP/1.1 200 OK\r\n";
  resp += "EXT:\r\n";
  resp += "CACHE-CONTROL: max-age=100\r\n";
  resp += "LOCATION: http://" + ip + ":80/description.xml\r\n";
  resp += "SERVER: FreeRTOS/6.0.5, UPnP/1.0, IpBridge/1.17.0\r\n";
  resp += "hue-bridgeid: " + bid + "\r\n";
  resp += "ST: "; resp += st; resp += "\r\n";
  resp += "USN: uuid:2f402f80-da50-11e1-9b23-" + mac + "::upnp:rootdevice\r\n\r\n";

  udp_.writeTo((const uint8_t*)resp.c_str(), resp.length(),
               pkt.remoteIP(), pkt.remotePort());
}

void AlexaBridge::handleDescriptionXml(AsyncWebServerRequest* req) {
  if (!enabled_) {
    req->send(404, "text/plain", "Alexa bridge disabled");
    return;
  }
  String ip = WiFi.localIP().toString();
  String mac = macHexLower();
  String xml;
  xml.reserve(900);
  xml += "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n";
  xml += "<root xmlns=\"urn:schemas-upnp-org:device-1-0\">\n";
  xml += "<specVersion><major>1</major><minor>0</minor></specVersion>\n";
  xml += "<URLBase>http://" + ip + ":80/</URLBase>\n";
  xml += "<device>\n";
  xml += "<deviceType>urn:schemas-upnp-org:device:Basic:1</deviceType>\n";
  xml += "<friendlyName>Fantxtic (" + ip + ")</friendlyName>\n";
  xml += "<manufacturer>Royal Philips Electronics</manufacturer>\n";
  xml += "<manufacturerURL>http://www.philips.com</manufacturerURL>\n";
  xml += "<modelDescription>Philips hue Personal Wireless Lighting</modelDescription>\n";
  xml += "<modelName>Philips hue bridge 2012</modelName>\n";
  xml += "<modelNumber>929000226503</modelNumber>\n";
  xml += "<modelURL>http://www.meethue.com</modelURL>\n";
  xml += "<serialNumber>" + mac + "</serialNumber>\n";
  xml += "<UDN>uuid:2f402f80-da50-11e1-9b23-" + mac + "</UDN>\n";
  xml += "</device>\n</root>\n";
  req->send(200, "text/xml", xml);
}

String AlexaBridge::buildConfigJson() const {
  String mac = WiFi.macAddress();
  mac.toLowerCase();
  String ip = WiFi.localIP().toString();
  String j;
  j.reserve(280);
  j += "{\"name\":\"Fantxtic\",\"datastoreversion\":\"98\",";
  j += "\"swversion\":\"1941132070\",\"apiversion\":\"1.40.0\",";
  j += "\"mac\":\"" + mac + "\",\"bridgeid\":\"" + bridgeId() + "\",";
  j += "\"ipaddress\":\"" + ip + "\",\"factorynew\":false,";
  j += "\"replacesbridgeid\":null,\"modelid\":\"BSB002\"}";
  return j;
}

String AlexaBridge::buildLightJson(const Device& d) const {
  String mac = WiFi.macAddress();
  mac.toLowerCase();
  char uid[32];
  snprintf(uid, sizeof(uid), "%s:%02x:%02x-0b", mac.c_str(),
           (unsigned)((d.uidHash >> 8) & 0xFF),
           (unsigned)(d.uidHash & 0xFF));

  // Momentary stateless buttons (simplex RF): hold the requested state for
  // 2.5 s so Echo's immediate verification GET succeeds with zero error, then
  // auto-reset back to OFF so every subsequent press/voice trigger is clean.
  bool effOn = d.on;
  if (d.kind == DEV_BUTTON && effOn &&
      (uint32_t)(millis() - d.lastAlexaMs) > 2500) {
    effOn = false;
  }

  String j;
  j.reserve(280);
  if (d.kind == DEV_BUTTON) {
    j += "{\"state\":{\"on\":";
    j += effOn ? "true" : "false";
    j += ",\"alert\":\"none\",\"mode\":\"homeautomation\",\"reachable\":true},";
    j += "\"type\":\"On/Off plug-in unit\",";
    j += "\"name\":\""; appendJsonEsc(j, d.name); j += "\",";
    j += "\"modelid\":\"LOM001\",";
    j += "\"manufacturername\":\"Philips\",";
    j += "\"productname\":\"Fantxtic RF Button\",";
    j += "\"uniqueid\":\""; j += uid; j += "\",";
    j += "\"swversion\":\"1.50.2\"}";
  }
  else {
    j += "{\"state\":{\"on\":";
    j += effOn ? "true" : "false";
    j += ",\"bri\":";
    j += String((unsigned)(d.bri == 0 ? 1 : d.bri));
    j += ",\"alert\":\"none\",\"mode\":\"homeautomation\",\"reachable\":true},";
    j += "\"type\":\"Dimmable light\",";
    j += "\"name\":\""; appendJsonEsc(j, d.name); j += "\",";
    j += "\"modelid\":\"LWB010\",";
    j += "\"manufacturername\":\"Philips\",";
    j += "\"productname\":\"Fantxtic RF\",";
    j += "\"uniqueid\":\""; j += uid; j += "\",";
    j += "\"swversion\":\"5.105.0.21169\"}";
  }
  return j;
}

void AlexaBridge::handleHueApi(AsyncWebServerRequest* req) {
  if (!enabled_) {
    req->send(404, "application/json", "{\"error\":\"alexa bridge disabled\"}");
    return;
  }

  String url = req->url();
  // Safety guard: never intercept Fantxtic's own /api/v1/* endpoints.
  if (url.startsWith("/api/v1/")) {
    req->send(404, "application/json", "{\"ok\":false,\"error\":\"not found\"}");
    return;
  }

  auto sendJson = [&](int code, const String& body) {
    AsyncWebServerResponse* r =
        req->beginResponse(code, "application/json", body);
    r->addHeader("Connection", "close");
    req->send(r);
  };

  // 1) POST /api -> Hue bridge pairing (always grants local username).
  if (req->method() == HTTP_POST && (url == "/api" || url == "/api/")) {
    sendJson(200, "[{\"success\":{\"username\":\"fantxtic-alexa\"}}]");
    return;
  }

  // 2) Bridge config health-check: GET /api/config or GET /api/<user>/config
  if (url.endsWith("/config") || url.endsWith("/config/")) {
    sendJson(200, buildConfigJson());
    return;
  }

  // 3) Groups/schedules/scenes stubs (Echo sometimes polls these on discovery)
  if (url.endsWith("/groups") || url.endsWith("/schedules") ||
      url.endsWith("/scenes") || url.endsWith("/sensors") ||
      url.endsWith("/rules")) {
    sendJson(200, "{}");
    return;
  }

  int lightsPos = url.indexOf("/lights");
  if (lightsPos < 0) {
    // Full bridge dump: refresh device list for discovery.
    refreshDevices();
    xSemaphoreTake(mutex_, portMAX_DELAY);
    String j = "{\"lights\":{";
    for (size_t i = 0; i < deviceCount_; i++) {
      if (i > 0) j += ',';
      j += '"' + String((unsigned)devices_[i].id) + "\":";
      j += buildLightJson(devices_[i]);
    }
    j += "},\"config\":";
    j += buildConfigJson();
    j += "}";
    xSemaphoreGive(mutex_);
    sendJson(200, j);
    return;
  }

  String after = url.substring(lightsPos + 7);  // after "/lights"
  if (after.length() == 0 || after == "/") {
    // GET /api/<user>/lights -> discovery list
    refreshDevices();
    xSemaphoreTake(mutex_, portMAX_DELAY);
    String j = "{";
    for (size_t i = 0; i < deviceCount_; i++) {
      if (i > 0) j += ',';
      j += '"' + String((unsigned)devices_[i].id) + "\":";
      j += buildLightJson(devices_[i]);
    }
    j += "}";
    xSemaphoreGive(mutex_);
    sendJson(200, j);
    return;
  }

  // Extract numeric <id> after "/lights/"
  if (after[0] == '/') after = after.substring(1);
  int slash = after.indexOf('/');
  String idStr = slash >= 0 ? after.substring(0, slash) : after;
  String sub   = slash >= 0 ? after.substring(slash + 1) : "";
  int id = idStr.toInt();

  if (id < 1 || (size_t)id > deviceCount_) {
    sendJson(404, "[{\"error\":{\"type\":3,\"address\":\"" + url +
                  "\",\"description\":\"resource not available\"}}]");
    return;
  }

  // 4) GET /api/<user>/lights/<id> -> Echo state verification (NO refreshDevices!)
  if (sub.length() == 0 && req->method() == HTTP_GET) {
    xSemaphoreTake(mutex_, portMAX_DELAY);
    String j = buildLightJson(devices_[id - 1]);
    xSemaphoreGive(mutex_);
    sendJson(200, j);
    return;
  }

  // 5) PUT /api/<user>/lights/<id>/state -> control Fan, Light, or Button!
  if (sub == "state" && (req->method() == HTTP_PUT || req->method() == HTTP_POST)) {
    // Handle BOTH standard JSON body (onBody) AND form-urlencoded body params
    // (Echo Gen 3/4/5 sometimes sends JSON with form-urlencoded Content-Type!).
    String rawBody;
    if (bodyLen_ > 0) {
      rawBody = String(bodyBuf_);
      bodyLen_ = 0;
    }
    else if (req->params() > 0) {
      const AsyncWebParameter* p = req->getParam(0);
      if (p) {
        rawBody = p->name();
        if (p->value().length() > 0) {
          rawBody += "=";
          rawBody += p->value();
        }
      }
    }

    DynamicJsonDocument doc(256);
    if (rawBody.length() > 0) {
      deserializeJson(doc, rawBody);
    }

    bool hasOn = doc.containsKey("on");
    bool hasBri = doc.containsKey("bri");
    bool hasTrans = doc.containsKey("transitiontime");
    bool wantOn = hasOn ? doc["on"].as<bool>() : true;
    int wantBri = hasBri ? doc["bri"].as<int>() : -1;
    int wantTrans = hasTrans ? doc["transitiontime"].as<int>() : 4;

    xSemaphoreTake(mutex_, portMAX_DELAY);
    Device dev = devices_[id - 1];
    uint8_t prevBri = dev.bri;
    if (hasBri) {
      int clamped = wantBri < 1 ? 1 : (wantBri > 254 ? 254 : wantBri);
      dev.bri = (uint8_t)clamped;
    }
    if (hasOn) dev.on = wantOn;
    else if (hasBri) dev.on = (wantBri > 0);
    dev.lastAlexaMs = millis();
    devices_[id - 1] = dev;
    xSemaphoreGive(mutex_);

    char exact[SIG_MAX_NAME + 1] = {0};
    if (dev.kind == DEV_FAN) {
      if (!dev.on || wantBri == 0) {
        static const char* const kOff[] = {"fan stop", "fan off", "fan power"};
        findAnySignalCI(dev.room, kOff, 3, exact, sizeof(exact));
      }
      else {
        uint8_t b = hasBri ? (uint8_t)(wantBri < 1 ? 1 : (wantBri > 254 ? 254 : wantBri))
                           : dev.bri;
        if (dev.fanSpeeds == 6) {
          // 6-speed mapping across 1..254
          int spd = ((int)(b - 1) * 6) / 254 + 1;
          if (spd < 1) spd = 1;
          if (spd > 6) spd = 6;
          char target[12];
          snprintf(target, sizeof(target), "fan %d", spd);
          if (!findSignalCI(dev.room, target, exact, sizeof(exact))) {
            static const char* const kFb[] = {"fan 1", "fan power"};
            findAnySignalCI(dev.room, kFb, 2, exact, sizeof(exact));
          }
        }
        else {
          // 3-speed mapping across 1..254: Low (1-85), Med/Medium (86-170), High (171-254)
          if (b <= 85) {
            static const char* const kLow[] = {"fan low", "fan power"};
            findAnySignalCI(dev.room, kLow, 2, exact, sizeof(exact));
          }
          else if (b <= 170) {
            static const char* const kMed[] = {"fan medium", "fan med", "fan low", "fan power"};
            findAnySignalCI(dev.room, kMed, 4, exact, sizeof(exact));
          }
          else {
            static const char* const kHigh[] = {"fan high", "fan power"};
            findAnySignalCI(dev.room, kHigh, 2, exact, sizeof(exact));
          }
        }
      }
    }
    else if (dev.kind == DEV_LIGHT) {
      if (hasBri && dev.on && !hasOn) {
        if (wantBri >= (int)prevBri) {
          static const char* const kUp[] = {"light higher", "light high", "light up", "light power"};
          findAnySignalCI(dev.room, kUp, 4, exact, sizeof(exact));
        }
        else {
          static const char* const kDn[] = {"light lower", "light low", "light down", "light power"};
          findAnySignalCI(dev.room, kDn, 4, exact, sizeof(exact));
        }
      }
      else if (dev.on) {
        static const char* const kOn[] = {"light on", "light power"};
        findAnySignalCI(dev.room, kOn, 2, exact, sizeof(exact));
      }
      else {
        static const char* const kOff[] = {"light off", "light power"};
        findAnySignalCI(dev.room, kOff, 2, exact, sizeof(exact));
      }
    }
    else {
      // DEV_BUTTON: trigger the exact saved button signal on either On or Off.
      if (dev.signal[0] && findSignalCI(dev.room, dev.signal, exact, sizeof(exact))) {
        // matched exact signal
      }
    }

    if (exact[0]) {
      enqueueCommand(CMD_SEND, exact, 0, 0, 0, 0, 0, 0, dev.room);
    }

    Serial.printf("[alexa] %s -> on=%d bri=%d (sent %s/%s)\n",
                  dev.name, dev.on ? 1 : 0, (int)dev.bri, dev.room,
                  exact[0] ? exact : "none");

    // Hue v1 spec: return a success entry for every state field sent by Echo.
    String resp = "[";
    bool first = true;
    auto pushField = [&](const String& entry) {
      if (!first) resp += ',';
      resp += entry;
      first = false;
    };
    if (hasOn) {
      pushField("{\"success\":{\"/lights/" + String(id) + "/state/on\":" +
                (dev.on ? "true" : "false") + "}}");
    }
    if (hasBri) {
      pushField("{\"success\":{\"/lights/" + String(id) + "/state/bri\":" +
                String((unsigned)dev.bri) + "}}");
    }
    if (hasTrans) {
      pushField("{\"success\":{\"/lights/" + String(id) +
                "/state/transitiontime\":" + String(wantTrans) + "}}");
    }
    if (first) {
      pushField("{\"success\":{\"/lights/" + String(id) + "/state/on\":" +
                (dev.on ? "true" : "false") + "}}");
    }
    resp += "]";
    sendJson(200, resp);
    return;
  }

  sendJson(404, "{\"error\":\"unsupported Hue route\"}");
}

void AlexaBridge::attachRoutes(AsyncWebServer& server) {
  server.on("/description.xml", HTTP_GET,
            [this](AsyncWebServerRequest* req) { handleDescriptionXml(req); });
  // Registered AFTER all /api/v1/* routes so it only handles Hue /api* paths.
  server.on("/api", HTTP_ANY,
            [this](AsyncWebServerRequest* req) { handleHueApi(req); },
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t index, size_t) {
              if (index == 0) bodyLen_ = 0;
              if (bodyLen_ < sizeof(bodyBuf_) - 1) {
                size_t avail = (sizeof(bodyBuf_) - 1) - bodyLen_;
                size_t take = len < avail ? len : avail;
                memcpy(bodyBuf_ + bodyLen_, data, take);
                bodyLen_ += take;
                bodyBuf_[bodyLen_] = 0;
              }
            });
}
