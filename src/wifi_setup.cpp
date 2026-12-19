/*
wifi_setup.cpp - Fantxtic
Wi-Fi station manager with fallback AP provisioning portal.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#include "wifi_setup.h"
#include "config.h"
#include <WiFi.h>
#include <Preferences.h>
#include <ArduinoJson.h>

static const uint32_t WIFI_TEST_TIMEOUT_MS = 30000;

// ---------------------------------------------------------------------------
// Async scan cache — WiFi.scanNetworks(true) runs on the Wi-Fi task; the
// HTTP handler polls WiFi.scanComplete() (non-blocking) and serves cached
// results, so the web task never stalls for the ~2 s scan.
// ---------------------------------------------------------------------------
namespace {
struct ScanEntry { char ssid[33]; int8_t rssi; uint8_t ch; };
const int SCAN_MAX = 24;
ScanEntry g_rateScan[SCAN_MAX];
int       g_scanCount   = 0;
bool      g_scanActive  = false;
bool      g_scanEverRun = false;
uint32_t  g_scanDoneMs  = 0;

void cacheScanResults(int16_t n) {
  g_scanCount = 0;
  if (n > 0) {
    for (int i = 0; i < n; i++) {
      String s = WiFi.SSID(i);
      int l = s.length() > 32 ? 32 : s.length();
      if (l == 0) continue;  // skip hidden / mesh-backhaul BSSIDs
      char name[33];
      memcpy(name, s.c_str(), l);
      name[l] = 0;
      int8_t rssi = WiFi.RSSI(i);
      uint8_t ch  = WiFi.channel(i);

      // Deduplicate multi-AP / mesh SSIDs, keeping the strongest signal.
      int dup = -1;
      for (int j = 0; j < g_scanCount; j++) {
        if (strcmp(g_rateScan[j].ssid, name) == 0) {
          dup = j;
          break;
        }
      }
      if (dup >= 0) {
        if (rssi > g_rateScan[dup].rssi) {
          g_rateScan[dup].rssi = rssi;
          g_rateScan[dup].ch   = ch;
        }
      }
      else if (g_scanCount < SCAN_MAX) {
        memcpy(g_rateScan[g_scanCount].ssid, name, l + 1);
        g_rateScan[g_scanCount].rssi = rssi;
        g_rateScan[g_scanCount].ch   = ch;
        g_scanCount++;
      }
    }
    // Sort strongest RSSI first.
    for (int i = 1; i < g_scanCount; i++) {
      ScanEntry cur = g_rateScan[i];
      int j = i - 1;
      while (j >= 0 && g_rateScan[j].rssi < cur.rssi) {
        g_rateScan[j + 1] = g_rateScan[j];
        j--;
      }
      g_rateScan[j + 1] = cur;
    }
  }
  g_scanDoneMs  = millis();
  g_scanEverRun = true;
  g_scanActive  = false;
  WiFi.scanDelete();
}
}  // namespace

// ---------------------------------------------------------------------------
// NVS credential store
// ---------------------------------------------------------------------------
bool WifiSetup::loadCreds(String& ssid, String& pass) {
  Preferences prefs;
  if (!prefs.begin("wifi", true)) return false;
  ssid = prefs.getString("ssid", "");
  pass = prefs.getString("pass", "");
  prefs.end();
  return ssid.length() > 0;
}

bool WifiSetup::saveCreds(const String& ssid, const String& pass) {
  Preferences prefs;
  if (!prefs.begin("wifi", false)) return false;
  prefs.putString("ssid", ssid);
  prefs.putString("pass", pass);
  prefs.end();
  return true;
}

// ---------------------------------------------------------------------------
// Init: STA (NVS or defaults) + always-on setup AP
// ---------------------------------------------------------------------------
void WifiSetup::begin() {
  WiFi.mode(WIFI_AP_STA);
  WiFi.setHostname(WIFI_HOSTNAME);

  String ssid, pass;
  if (!loadCreds(ssid, pass)) {
    ssid = WIFI_SSID;
    pass = WIFI_PASSWORD;
    Serial.println("[wifi] no NVS creds — using config.h defaults");
  }
  else {
    Serial.printf("[wifi] using NVS creds for \"%s\"\n", ssid.c_str());
  }

  // Skip STA if creds are still the config.h placeholder — a background
  // retry loop toward a nonexistent SSID interferes with scanning.
  if (ssid.length() > 0 && ssid != WIFI_SSID) {
    WiFi.begin(ssid.c_str(), pass.c_str());
    Serial.printf("[wifi] connecting to \"%s\"", ssid.c_str());
    for (int i = 0; i < 30 && WiFi.status() != WL_CONNECTED; i++) {
      delay(500);
      Serial.print('.');
    }
    Serial.println();
    if (WiFi.status() == WL_CONNECTED) {
      Serial.printf("[wifi] connected, ip=%s rssi=%d\n",
                    WiFi.localIP().toString().c_str(), WiFi.RSSI());
    }
    else {
      Serial.println("[wifi] STA connect failed (will retry in background)");
    }
  }

  if (AP_FALLBACK_PASS[0] != 0) {
    WiFi.softAP(AP_FALLBACK_SSID, AP_FALLBACK_PASS);
  }
  else {
    WiFi.softAP(AP_FALLBACK_SSID);  // open setup AP (no password)
  }
  Serial.printf("[wifi] setup AP \"%s\" at %s -> open http://%s/cfg\n",
                AP_FALLBACK_SSID, WiFi.softAPIP().toString().c_str(),
                WiFi.softAPIP().toString().c_str());
}

// ---------------------------------------------------------------------------
// Handlers
// ---------------------------------------------------------------------------
void WifiSetup::handleScan(AsyncWebServerRequest* req) {
  if (g_scanActive) {
    // Poll the in-flight scan; never block here.
    int16_t n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) {
      req->send(200, "application/json", "{\"scanning\":true}");
      return;
    }
    if (n == WIFI_SCAN_FAILED) {
      g_scanActive = false;
      WiFi.scanDelete();
      req->send(200, "application/json",
                "{\"scanning\":false,\"error\":\"scan failed\"}");
      return;
    }
    cacheScanResults(n);  // scan finished — cache and serve below
  }
  else if (!g_scanEverRun || millis() - g_scanDoneMs > 5000) {
    // Kick a fresh async scan (runs on the Wi-Fi task).
    int16_t r = WiFi.scanNetworks(/*async=*/true, /*showHidden=*/true);
    if (r != WIFI_SCAN_RUNNING) {
      req->send(200, "application/json",
                "{\"scanning\":false,\"error\":\"scan failed\"}");
      return;
    }
    g_scanActive = true;
  }

  DynamicJsonDocument doc(2048);
  doc["scanning"] = g_scanActive;
  JsonArray arr = doc.createNestedArray("networks");
  for (int i = 0; i < g_scanCount; i++) {
    JsonObject o = arr.createNestedObject();
    o["name"] = g_rateScan[i].ssid;
    o["val"]  = g_rateScan[i].ssid;
    o["rssi"] = g_rateScan[i].rssi;
    o["ch"]   = g_rateScan[i].ch;
  }
  String out;
  serializeJson(doc, out);
  req->send(200, "application/json", out);
}

void WifiSetup::handleConnect(AsyncWebServerRequest* req) {
  // Runs after the body handler has staged the JSON payload.
  DynamicJsonDocument doc(192);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON body {ssid, pass}\"}");
    return;
  }
  String ssid = doc["ssid"] | "";
  String pass = doc["pass"] | "";
  if (ssid.length() == 0 || ssid.length() > 32) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"bad ssid length\"}");
    return;
  }
  if (!saveCreds(ssid, pass)) {
    req->send(500, "application/json",
              "{\"ok\":false,\"error\":\"NVS write failed\"}");
    return;
  }
  WiFi.begin(ssid.c_str(), pass.c_str());
  testing_ = true;
  testStartMs_ = millis();
  Serial.printf("[wifi] provisioning -> \"%s\"\n", ssid.c_str());
  req->send(200, "application/json", "{\"ok\":true,\"status\":\"WAIT\"}");
}

void WifiSetup::handleStatus(AsyncWebServerRequest* req) {
  if (testing_) {
    if (WiFi.status() == WL_CONNECTED) {
      testing_ = false;
      DynamicJsonDocument doc(256);
      doc["status"] = "SUCCESS";
      doc["ip"]     = WiFi.localIP().toString();
      doc["rssi"]   = WiFi.RSSI();
      String out;
      serializeJson(doc, out);
      req->send(200, "application/json", out);
    }
    else if (millis() - testStartMs_ > WIFI_TEST_TIMEOUT_MS) {
      testing_ = false;
      req->send(200, "application/json", "{\"status\":\"FAIL\"}");
    }
    else {
      req->send(200, "application/json", "{\"status\":\"WAIT\"}");
    }
  }
  else {
    req->send(200, "application/json",
              WiFi.status() == WL_CONNECTED
                  ? "{\"status\":\"CONNECTED\"}"
                  : "{\"status\":\"IDLE\"}");
  }
}

void WifiSetup::handleCfgPage(AsyncWebServerRequest* req) {
  // Built-in setup page: scan dropdown + password + connect + status poll.
  // No external assets.
  static const char PAGE[] PROGMEM = R"rawliteral(<!DOCTYPE html><html><head><meta charset="utf-8"><title>Fantxtic WiFi Setup</title><meta name="viewport" content="width=device-width, initial-scale=1">
<style>body{font-family:sans-serif;background:#f0f0f0;text-align:center;}h1{color:#333;}
.card{background:white;padding:20px;border-radius:8px;box-shadow:0 2px 4px rgba(0,0,0,0.1);display:inline-block;margin-top:20px;min-width:300px;}
select,input,button{width:100%;padding:10px;margin:10px 0;border-radius:4px;border:1px solid #ccc;box-sizing:border-box;}
button{background:#007bff;color:white;border:none;cursor:pointer;}button:hover{background:#0056b3;}
#status{font-weight:bold;margin-top:15px;}
.ftr{margin-top:20px;font-size:.85em;color:#666;}.ftr a{color:#444;text-decoration:none;}.ftr a:hover{text-decoration:underline;}</style></head><body>
<div class="card"><img src="/logo.webp?v=2" alt="Fantxtic" style="width:72px;height:72px;border-radius:14px;margin-bottom:6px"><h1>WiFi Setup</h1>
<p>Connect Fantxtic to your home network.</p>
<form onsubmit="return connectWifi()">
  <select id="ssid" name="ssid"></select>
  <input type="password" id="pass" name="pass" placeholder="Password">
  <button type="submit">Connect</button>
</form>
<button onclick="fetchNetworks()" style="background:#6c757d">Rescan</button>
<div id="status"></div>
<p style="margin:12px 0 0;font-size:.82em"><a href="/?dashboard=1" style="color:#666">Open dashboard directly</a></p>
</div>
<footer class="ftr"><a href="https://www.youtube.com/@rubin-tech" target="_blank" rel="noopener">Rubintech 2026</a></footer>
<script>
let pollTimer=null;
function fetchNetworks(){
  document.getElementById('status').innerText='Scanning for networks...';
  clearTimeout(pollTimer);
  pollScan();
}
function pollScan(){
  fetch('/api/v1/wifi/scan').then(r=>r.json()).then(d=>{
    if(d.scanning){pollTimer=setTimeout(pollScan,800);return;}
    if(d.error){document.getElementById('status').innerText='Scan failed: '+d.error;return;}
    let sel=document.getElementById('ssid');sel.innerHTML='';
    (d.networks||[]).forEach(n=>{let o=document.createElement('option');o.value=n.val;o.innerText=n.name+' ('+n.rssi+' dBm)';sel.appendChild(o);});
    document.getElementById('status').innerText='Scan complete — '+sel.options.length+' networks.';
  }).catch(e=>{document.getElementById('status').innerText='Scan request failed.';});
}
function connectWifi(){
  let s=document.getElementById('ssid').value,p=document.getElementById('pass').value;
  if(!s){alert('Select a network.');return false;}
  document.getElementById('status').innerText='Connecting to '+s+'...';
  fetch('/api/v1/wifi',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({ssid:s,pass:p})})
   .then(r=>r.json()).then(()=>{
    let i=setInterval(()=>{
      fetch('/api/v1/wifi/status').then(r=>r.json()).then(st=>{
        if(st.status==='SUCCESS'){clearInterval(i);document.getElementById('status').innerHTML='<b>Connected!</b> IP '+st.ip+' — Fantxtic now at http://fantxtic.local';}
        else if(st.status==='FAIL'){clearInterval(i);document.getElementById('status').innerHTML='<b>Failed.</b> Check the password and retry.';}
      });
    },2000);
  }).catch(e=>{document.getElementById('status').innerText='Request failed.';});
  return false;
}
window.onload=fetchNetworks;
</script></body></html>)rawliteral";
  AsyncWebServerResponse* res = req->beginResponse(
      200, "text/html; charset=utf-8",
      reinterpret_cast<const uint8_t*>(PAGE), sizeof(PAGE) - 1);
  req->send(res);
}

// ---------------------------------------------------------------------------
// Wiring
// ---------------------------------------------------------------------------
void WifiSetup::attach(AsyncWebServer& server) {
  server.on("/cfg", HTTP_GET,
            [this](AsyncWebServerRequest* req) { handleCfgPage(req); });
  server.on("/api/v1/wifi/scan", HTTP_GET,
            [this](AsyncWebServerRequest* req) { handleScan(req); });
  server.on("/api/v1/wifi", HTTP_POST,
            [this](AsyncWebServerRequest* req) { handleConnect(req); },
            nullptr,
            [this](AsyncWebServerRequest* /*req*/, uint8_t* data, size_t len,
                   size_t /*index*/, size_t /*total*/) {
              // Stage JSON body {"ssid":"..","pass":".."}; handleConnect()
              // runs afterwards and sends the single response.
              bodyLen_ = len < sizeof(bodyBuf_) - 1 ? len : sizeof(bodyBuf_) - 1;
              memcpy(bodyBuf_, data, bodyLen_);
              bodyBuf_[bodyLen_] = 0;
            });
  server.on("/api/v1/wifi/status", HTTP_GET,
            [this](AsyncWebServerRequest* req) { handleStatus(req); });
  Serial.println("[wifi] setup endpoints: /cfg, /api/v1/wifi{,/scan,/status}");
}