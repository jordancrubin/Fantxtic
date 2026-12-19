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

void AlexaBridge::refreshDevices() {
  if (!store_ || !mutex_) return;
  xSemaphoreTake(mutex_, portMAX_DELAY);

  Device oldDevs[MAX_DEVICES];
  size_t oldCount = deviceCount_;
  memcpy(oldDevs, devices_, sizeof(oldDevs));

  auto restoreState = [&](Device& d) {
    for (size_t i = 0; i < oldCount; i++) {
      if (strcasecmp(oldDevs[i].room, d.room) == 0 && oldDevs[i].isFan == d.isFan) {
        d.on = oldDevs[i].on;
        d.bri = oldDevs[i].bri;
        return;
      }
    }
  };

  deviceCount_ = 0;
  char rooms[SIG_MAX_ROOMS][SIG_MAX_ROOM + 1];
  int nr = store_->listRooms(rooms, SIG_MAX_ROOMS);
  char tmp[SIG_MAX_NAME + 1];

  for (int r = 0; r < nr; r++) {
    bool hasFan = findSignalCI(rooms[r], "fan power", tmp, sizeof(tmp)) ||
                  findSignalCI(rooms[r], "fan low", tmp, sizeof(tmp)) ||
                  findSignalCI(rooms[r], "fan med", tmp, sizeof(tmp)) ||
                  findSignalCI(rooms[r], "fan high", tmp, sizeof(tmp));
    bool hasLight = findSignalCI(rooms[r], "light power", tmp, sizeof(tmp));

    if (hasFan && deviceCount_ < MAX_DEVICES) {
      Device& d = devices_[deviceCount_++];
      memset(&d, 0, sizeof(d));
      d.id = (uint8_t)deviceCount_;
      snprintf(d.name, sizeof(d.name), "%s Fan", rooms[r]);
      strncpy(d.room, rooms[r], SIG_MAX_ROOM);
      d.isFan = true;
      d.on = false;
      d.bri = 85;  // Low default (~33%)
      restoreState(d);
    }
    if (hasLight && deviceCount_ < MAX_DEVICES) {
      Device& d = devices_[deviceCount_++];
      memset(&d, 0, sizeof(d));
      d.id = (uint8_t)deviceCount_;
      snprintf(d.name, sizeof(d.name), "%s Light", rooms[r]);
      strncpy(d.room, rooms[r], SIG_MAX_ROOM);
      d.isFan = false;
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
  for (size_t i = 0; i < deviceCount_; i++) {
    Device& d = devices_[i];
    if (strcasecmp(d.room, room) != 0) continue;
    if (d.isFan) {
      if (strcasecmp(name, "fan low") == 0)       { d.on = true; d.bri = 85; }
      else if (strcasecmp(name, "fan med") == 0)  { d.on = true; d.bri = 170; }
      else if (strcasecmp(name, "fan high") == 0) { d.on = true; d.bri = 254; }
      else if (strcasecmp(name, "fan power") == 0 &&
               (uint32_t)(millis() - d.lastAlexaMs) > 1500) {
        d.on = !d.on;
      }
    }
    else {
      if (strcasecmp(name, "light power") == 0 &&
          (uint32_t)(millis() - d.lastAlexaMs) > 1500) {
        d.on = !d.on;
      }
    }
  }
  xSemaphoreGive(mutex_);
}

void AlexaBridge::handleSsdpPacket(AsyncUDPPacket& pkt) {
  if (!enabled_ || WiFi.status() != WL_CONNECTED) return;
  // Copy into null-terminated buffer to check M-SEARCH cleanly.
  size_t len = pkt.length();
  if (len == 0 || len > 512) return;
  char buf[513];
  memcpy(buf, pkt.data(), len);
  buf[len] = 0;

  if (strstr(buf, "M-SEARCH") == nullptr) return;
  if (strstr(buf, "upnp:rootdevice") == nullptr &&
      strstr(buf, "ssdp:all") == nullptr &&
      strstr(buf, "device:basic:1") == nullptr) {
    return;
  }

  String ip = WiFi.localIP().toString();
  String mac = macHexLower();
  String bid = bridgeId();

  String resp;
  resp.reserve(320);
  resp += "HTTP/1.1 200 OK\r\n";
  resp += "EXT:\r\n";
  resp += "CACHE-CONTROL: max-age=100\r\n";
  resp += "LOCATION: http://" + ip + ":80/description.xml\r\n";
  resp += "SERVER: FreeRTOS/6.0.5, UPnP/1.0, IpBridge/1.17.0\r\n";
  resp += "hue-bridgeid: " + bid + "\r\n";
  resp += "ST: urn:schemas-upnp-org:device:basic:1\r\n";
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

String AlexaBridge::buildLightJson(const Device& d) const {
  String mac = WiFi.macAddress();
  mac.toLowerCase();
  char uid[32];
  snprintf(uid, sizeof(uid), "%s:00:%02x-0b", mac.c_str(), (unsigned)d.id);

  String j;
  j.reserve(260);
  j += "{\"state\":{\"on\":";
  j += d.on ? "true" : "false";
  j += ",\"bri\":";
  j += String((unsigned)d.bri);
  j += ",\"alert\":\"none\",\"mode\":\"homeautomation\",\"reachable\":true},";
  j += "\"type\":\"Dimmable light\",";
  j += "\"name\":\""; j += d.name; j += "\",";
  j += "\"modelid\":\"LWB010\",";
  j += "\"manufacturername\":\"Signify Netherlands B.V.\",";
  j += "\"productname\":\"Fantxtic RF\",";
  j += "\"uniqueid\":\""; j += uid; j += "\",";
  j += "\"swversion\":\"1.50.2\"}";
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

  // 1) POST /api -> Hue bridge pairing (always grants local username).
  if (req->method() == HTTP_POST && (url == "/api" || url == "/api/")) {
    req->send(200, "application/json",
              "[{\"success\":{\"username\":\"fantxtic-alexa\"}}]");
    return;
  }

  // Refresh device list so newly saved rooms/signals appear on discovery.
  refreshDevices();

  // Parse path after /api/<username>/...
  // Expected forms:
  //   GET /api/<user>/lights
  //   GET /api/<user>/lights/<id>
  //   PUT /api/<user>/lights/<id>/state
  //   GET /api/<user>  (full bridge dump)
  int lightsPos = url.indexOf("/lights");
  if (lightsPos < 0) {
    // Full bridge state dump: {"lights":{...}}
    xSemaphoreTake(mutex_, portMAX_DELAY);
    String j = "{\"lights\":{";
    for (size_t i = 0; i < deviceCount_; i++) {
      if (i > 0) j += ',';
      j += '"' + String((unsigned)devices_[i].id) + "\":";
      j += buildLightJson(devices_[i]);
    }
    j += "}}";
    xSemaphoreGive(mutex_);
    req->send(200, "application/json", j);
    return;
  }

  String after = url.substring(lightsPos + 7);  // after "/lights"
  if (after.length() == 0 || after == "/") {
    // GET /api/<user>/lights -> list all devices
    xSemaphoreTake(mutex_, portMAX_DELAY);
    String j = "{";
    for (size_t i = 0; i < deviceCount_; i++) {
      if (i > 0) j += ',';
      j += '"' + String((unsigned)devices_[i].id) + "\":";
      j += buildLightJson(devices_[i]);
    }
    j += "}";
    xSemaphoreGive(mutex_);
    req->send(200, "application/json", j);
    return;
  }

  // Extract numeric <id> after "/lights/"
  if (after[0] == '/') after = after.substring(1);
  int slash = after.indexOf('/');
  String idStr = slash >= 0 ? after.substring(0, slash) : after;
  String sub   = slash >= 0 ? after.substring(slash + 1) : "";
  int id = idStr.toInt();

  if (id < 1 || (size_t)id > deviceCount_) {
    req->send(404, "application/json",
              "[{\"error\":{\"type\":3,\"address\":\"" + url +
              "\",\"description\":\"resource not available\"}}]");
    return;
  }

  // 2) GET /api/<user>/lights/<id>
  if (sub.length() == 0 && req->method() == HTTP_GET) {
    xSemaphoreTake(mutex_, portMAX_DELAY);
    String j = buildLightJson(devices_[id - 1]);
    xSemaphoreGive(mutex_);
    req->send(200, "application/json", j);
    return;
  }

  // 3) PUT /api/<user>/lights/<id>/state -> control Fan or Light!
  if (sub == "state" && (req->method() == HTTP_PUT || req->method() == HTTP_POST)) {
    DynamicJsonDocument doc(256);
    if (bodyLen_ > 0) {
      deserializeJson(doc, bodyBuf_);
      bodyLen_ = 0;
    }

    bool hasOn = doc.containsKey("on");
    bool hasBri = doc.containsKey("bri");
    bool wantOn = hasOn ? doc["on"].as<bool>() : true;
    int wantBri = hasBri ? doc["bri"].as<int>() : -1;

    xSemaphoreTake(mutex_, portMAX_DELAY);
    Device dev = devices_[id - 1];
    if (hasBri) {
      if (wantBri < 0) wantBri = 0;
      if (wantBri > 254) wantBri = 254;
      dev.bri = (uint8_t)(wantBri == 0 ? 1 : wantBri);
    }
    if (hasOn) dev.on = wantOn;
    else if (hasBri) dev.on = (wantBri > 0);
    dev.lastAlexaMs = millis();
    devices_[id - 1] = dev;
    xSemaphoreGive(mutex_);

    char exact[SIG_MAX_NAME + 1] = {0};
    if (dev.isFan) {
      if (!dev.on || wantBri == 0) {
        if (findSignalCI(dev.room, "fan power", exact, sizeof(exact))) {
          enqueueCommand(CMD_SEND, exact, 0, 0, 0, 0, 0, 0, dev.room);
        }
      }
      else {
        // Map Hue brightness 1..254 to discrete Low / Med / High:
        //   1..85 (1-33%)  => fan low
        //   86..170 (34-66%) => fan med
        //   171..254 (67-100%) => fan high
        uint8_t b = hasBri ? (uint8_t)wantBri : dev.bri;
        const char* spd = b <= 85 ? "fan low" : b <= 170 ? "fan med" : "fan high";
        if (!findSignalCI(dev.room, spd, exact, sizeof(exact))) {
          if (!findSignalCI(dev.room, "fan low", exact, sizeof(exact))) {
            findSignalCI(dev.room, "fan power", exact, sizeof(exact));
          }
        }
        if (exact[0]) {
          enqueueCommand(CMD_SEND, exact, 0, 0, 0, 0, 0, 0, dev.room);
        }
      }
    }
    else {
      if (findSignalCI(dev.room, "light power", exact, sizeof(exact))) {
        enqueueCommand(CMD_SEND, exact, 0, 0, 0, 0, 0, 0, dev.room);
      }
    }

    Serial.printf("[alexa] %s -> on=%d bri=%d (sent %s/%s)\n",
                  dev.name, dev.on ? 1 : 0, (int)dev.bri, dev.room,
                  exact[0] ? exact : "none");

    String resp = "[";
    bool first = true;
    if (hasOn) {
      resp += "{\"success\":{\"/lights/" + String(id) + "/state/on\":" +
              (dev.on ? "true" : "false") + "}}";
      first = false;
    }
    if (hasBri) {
      if (!first) resp += ',';
      resp += "{\"success\":{\"/lights/" + String(id) + "/state/bri\":" +
              String((unsigned)dev.bri) + "}}";
    }
    if (resp == "[") {
      resp += "{\"success\":{\"/lights/" + String(id) + "/state/on\":" +
              (dev.on ? "true" : "false") + "}}";
    }
    resp += "]";
    req->send(200, "application/json", resp);
    return;
  }

  req->send(404, "application/json", "{\"error\":\"unsupported Hue route\"}");
}

void AlexaBridge::attachRoutes(AsyncWebServer& server) {
  server.on("/description.xml", HTTP_GET,
            [this](AsyncWebServerRequest* req) { handleDescriptionXml(req); });
  // Registered AFTER all /api/v1/* routes so it only handles Hue /api* paths.
  server.on("/api", HTTP_ANY,
            [this](AsyncWebServerRequest* req) { handleHueApi(req); },
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) {
              bodyLen_ = len < sizeof(bodyBuf_) - 1 ? len : sizeof(bodyBuf_) - 1;
              memcpy(bodyBuf_, data, bodyLen_);
              bodyBuf_[bodyLen_] = 0;
            });
}
