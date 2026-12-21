/*
web_ui.cpp - Fantxtic
Web dashboard, REST API, room manager, MQTT/Alexa config, and web OTA.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#include "web_ui.h"
#include "app_state.h"
#include "config.h"
#include "logo_asset.h"
#include "mqtt_bridge.h"
#include <WiFi.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <Update.h>
#include <esp_ota_ops.h>
#include <cctype>
#include <memory>

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
namespace {

const char* captureStateStr(int s) {
  switch (s) {
    case 1: return "capturing";
    case 2: return "complete";
    case 3: return "overflow";
    default: return "idle";
  }
}

bool validName(const char* n) {
  size_t l = strlen(n);
  if (l == 0 || l > SIG_MAX_NAME) return false;
  for (size_t i = 0; i < l; i++) {
    char c = n[i];
    if (!isalnum((unsigned char)c) && c != '_' && c != '-' && c != ' ')
      return false;
  }
  return true;
}

bool validApplianceName(const char* n) {
  size_t l = strlen(n);
  if (l == 0 || l > SIG_MAX_APPLIANCE) return false;
  for (size_t i = 0; i < l; i++) {
    char c = n[i];
    if (!isalnum((unsigned char)c) && c != '_' && c != '-' && c != ' ' &&
        c != '/' && c != '&')
      return false;
  }
  return true;
}

bool hexToBytes(const char* hex, uint8_t* out, size_t maxLen, size_t& outLen) {
  size_t hl = strlen(hex);
  if (hl == 0 || hl % 2 != 0) return false;
  outLen = hl / 2;
  if (outLen > maxLen) return false;
  for (size_t i = 0; i < outLen; i++) {
    if (!isxdigit((unsigned char)hex[2 * i]) ||
        !isxdigit((unsigned char)hex[2 * i + 1]))
      return false;
    int v;
    sscanf(hex + 2 * i, "%2x", &v);
    out[i] = (uint8_t)v;
  }
  return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// Root dashboard
// ---------------------------------------------------------------------------
void WebUi::handleRoot(AsyncWebServerRequest* req) {
  // When Wi-Fi is not connected yet (first boot / factory reset on the open
  // setup AP), send http://192.168.4.1/ straight to the Wi-Fi setup page
  // unless the user explicitly requested /?dashboard=1.
  if (WiFi.status() != WL_CONNECTED && !req->hasParam("dashboard")) {
    req->redirect("/cfg");
    return;
  }
  static const char PAGE[] PROGMEM = R"rawliteral(<!DOCTYPE html><html><head><meta charset="utf-8"><title>Fantxtic</title><meta name="viewport" content="width=device-width, initial-scale=1"><link rel="icon" type="image/webp" href="/logo.webp?v=2">
<style>
body{font-family:system-ui,sans-serif;background:#111418;color:#e6e6e6;margin:0;padding:16px;max-width:720px;margin:0 auto}
.hdr{display:flex;align-items:center;gap:14px;margin-bottom:14px;padding-bottom:12px;border-bottom:1px solid #2a313c}
.hdr img{width:64px;height:64px;border-radius:14px;border:1px solid #2a313c;flex-shrink:0;box-shadow:0 2px 10px rgba(0,0,0,.35)}
.hdr-txt{min-width:0;flex:1}
h1{font-size:1.45em;margin:0 0 4px}
.sub{color:#8a93a0;font-size:.85em;margin-bottom:16px;line-height:1.5}
.hdr .sub{margin-bottom:0}
.card{background:#1b2027;border:1px solid #2a313c;border-radius:10px;padding:14px 16px;margin-bottom:14px}
.card h2{font-size:.95em;margin:0 0 10px;color:#9fb3c8;text-transform:uppercase;letter-spacing:.06em}
button{background:#2563eb;color:#fff;border:none;border-radius:6px;padding:8px 14px;cursor:pointer;font-size:.9em}
button:hover{background:#1d4ed8}
button.gray{background:#374151}button.gray:hover{background:#4b5563}
button.red{background:#b91c1c}button.red:hover{background:#991b1b}
button.green{background:#15803d}button.green:hover{background:#166534}
button:disabled{opacity:.4;cursor:not-allowed}
input,select{background:#0f1319;border:1px solid #2a313c;color:#e6e6e6;border-radius:6px;padding:7px 9px;font-size:.9em}
.tab{background:#0f1319;border:1px solid #2a313c;color:#9fb3c8;border-radius:999px;padding:4px 12px;font-size:.82em;cursor:pointer}
.tab.active{background:#2563eb;border-color:#2563eb;color:#fff}
.nav{display:flex;gap:8px;flex-wrap:wrap}
.nav-btn{background:#1b2027;border:1px solid #2a313c;color:#9fb3c8;border-radius:8px;padding:8px 18px;font-size:.92em;font-weight:600;cursor:pointer}
.nav-btn:hover{background:#242b35;color:#e6e6e6}
.nav-btn.active{background:#2563eb;border-color:#2563eb;color:#fff}
.room-hdr td{background:#111722;color:#cbd5e1;font-weight:700;font-size:.82em;text-transform:uppercase;letter-spacing:.06em;padding:7px 10px;border-top:2px solid #334155;border-bottom:1px solid #2a313c}
.room-gap td{height:28px;padding:0;border:none;background:transparent}
.app-gap td{height:12px;padding:0;border:none;background:transparent}
.app-hdr td{background:#161d27;color:#cbd5e1;font-size:.84em;padding:6px 10px;border-top:1px solid #2a313c;border-bottom:1px solid #2a313c}
.app-hdr.active td{background:#132338;border-left:3px solid #2563eb}
.sig-indent td:first-child{padding-left:20px}
.app-link{background:none;border:none;color:#93c5fd;font-weight:700;padding:0;cursor:pointer;font-size:1em;text-align:left}
.app-link:hover{color:#bfdbfe;text-decoration:underline;background:none}
.tab.danger{color:#fca5a5;border-color:#7f1d1d}
.tab.danger:hover{background:#7f1d1d;color:#fff}
.row{display:flex;gap:8px;align-items:center;flex-wrap:wrap}
table{width:100%;border-collapse:collapse;font-size:.9em}
th,td{text-align:left;padding:6px 8px;border-bottom:1px solid #2a313c}
.state{font-weight:700}
.state.capturing{color:#f59e0b}.state.complete{color:#22c55e}.state.overflow{color:#ef4444}.state.idle{color:#8a93a0}
#log{font-size:.8em;color:#8a93a0;min-height:1.2em}
.ftr{margin-top:18px;padding-top:12px;border-top:1px solid #2a313c;text-align:center;font-size:.8em;color:#64748b}
.ftr a{color:#9fb3c8;text-decoration:none}.ftr a:hover{text-decoration:underline;color:#e6e6e6}
.modal-bg{display:none;position:fixed;inset:0;background:rgba(0,0,0,.72);z-index:100;align-items:center;justify-content:center;padding:16px}
.modal-bg.open{display:flex}
.modal{background:#1b2027;border:1px solid #2a313c;border-radius:12px;max-width:600px;width:100%;padding:16px 18px;box-shadow:0 12px 40px rgba(0,0,0,.6)}
.modal-lg{max-width:760px;max-height:92vh;overflow-y:auto}
.step-box{background:#121720;border:1px solid #2a313c;border-radius:8px;padding:10px 12px;margin-bottom:10px}
.step-title{font-size:.8em;font-weight:700;color:#93c5fd;text-transform:uppercase;letter-spacing:.05em;margin-bottom:8px}
.modal-hdr{display:flex;align-items:center;justify-content:space-between;margin-bottom:10px}
.modal-hdr h3{margin:0;font-size:1.05em;color:#e6e6e6}
.ico-btn{background:transparent;border:none;color:#64748b;padding:2px 5px;font-size:.85em;border-radius:4px;cursor:pointer;vertical-align:middle}
.ico-btn:hover{background:#242b35;color:#e6e6e6}
.hex-box{font-family:monospace;font-size:.82em;color:#9fb3c8;background:#0f1319;border:1px solid #2a313c;border-radius:6px;padding:10px;word-break:break-all;line-height:1.55;max-height:220px;overflow:auto}
.badge{display:inline-block;background:#0f1319;border:1px solid #2a313c;border-radius:999px;padding:2px 10px;font-size:.8em;color:#9fb3c8}
.ant-bar{display:flex;flex-wrap:wrap;gap:8px 12px;align-items:center;background:#121720;border:1px solid #2a313c;border-radius:8px;padding:8px 12px;margin-bottom:12px;font-size:.84em;color:#cbd5e1}
.mq-grid{display:grid;grid-template-columns:86px minmax(0,1fr) 76px minmax(0,1fr);gap:8px 10px;align-items:center;margin-top:10px}
.mq-grid label{font-size:.86em;color:#9fb3c8}
.mq-grid input{width:100%;box-sizing:border-box}
@media(max-width:540px){.mq-grid{grid-template-columns:86px minmax(0,1fr)}}
details summary{cursor:pointer;color:#9fb3c8;font-size:.9em}
label{font-size:.9em;color:#c3cad4}
</style></head><body>
<div class="hdr">
 <img src="/logo.webp?v=2" alt="Fantxtic logo">
 <div class="nav">
  <button class="nav-btn active" id="navCap" onclick="showTab('capture')">Device Capture</button>
  <button class="nav-btn" id="navCfg" onclick="showTab('config')">Config</button>
 </div>
</div>

<div id="tabCapture">
<div class="card"><h2>Capture</h2>
 <div class="ant-bar" id="antBar">
  <span style="font-weight:700;color:#93c5fd;text-transform:uppercase;font-size:.85em;letter-spacing:.05em">Live Antenna</span>
  <span id="antTuning">loading…</span>
  <span class="badge" id="antRssi" title="Press a remote button — RSSI should jump well above -80 dBm">RSSI: —</span>
  <span class="badge" id="antSigs">0 signals</span>
 </div>
 <div class="row" style="margin-bottom:8px">
  <label style="font-size:.82em;color:#9fb3c8;min-width:66px">Room</label>
  <select id="capRoom" onchange="onRoomSelect(this)" title="Room"></select>
  <button class="gray" style="padding:6px 10px;font-size:.82em" onclick="promptAddRoom(document.getElementById('capRoom'))">+ Add Room</button>
  <button class="red" id="btnDelRoom" style="padding:6px 10px;font-size:.82em" onclick="deleteRoom(selectedRoom)" title="Delete selected room">Delete Room</button>
 </div>
 <div class="row" style="margin-bottom:10px">
  <label style="font-size:.82em;color:#9fb3c8;min-width:66px">Appliance</label>
  <select id="capApp" onchange="onAppSelect(this)" title="Appliance (stores frequency, baud rate, modulation, TX power)"></select>
  <button class="green" id="btnAddApp" style="padding:6px 10px;font-size:.82em" onclick="openApplianceModal(false)" title="Add & configure a new appliance">+ Add Appliance</button>
  <button class="gray" id="btnEditApp" style="padding:6px 10px;font-size:.82em" onclick="if(selectedApp)openApplianceModal(true,selectedRoom,selectedApp)" title="Edit appliance name, frequency, baud rate, modulation, or TX power">Edit</button>
  <button class="red" id="btnDelApp" style="padding:6px 10px;font-size:.82em" onclick="if(selectedApp)deleteAppliance(selectedRoom,selectedApp)" title="Delete selected appliance">Delete Appliance</button>
  <span class="badge" id="capAppRf" style="display:none;color:#93c5fd;border-color:#1e3a8a"></span>
 </div>
 <div class="row">
  <span class="state idle" id="capState">idle</span>
  <span class="badge" id="capBytes">0 bytes</span>
  <span class="badge" id="capDiag" title="RX FIFO overflow flushes / peak RSSI seen during capture"></span>
  <button id="btnCap" onclick="toggleCapture()" disabled>Start</button>
  <button class="gray" onclick="cancelCapture()">Cancel</button>
  <span id="capLockHint" style="font-size:.82em;color:#f59e0b">Select or add a configured appliance to enable capture</span>
 </div>
 <div class="row" id="saveRow" style="display:none;margin-top:10px">
  <input id="capName" placeholder="button name (e.g. fan power)" maxlength="16" style="min-width:190px">
  <button class="green" id="btnSaveCap" onclick="saveCapture()">Save button</button>
  <span id="saveHint" style="display:none;font-size:.8em;color:#f59e0b"></span>
  <span class="badge" id="capVerify"></span>
 </div>
 <div id="capHex" style="display:none;margin-top:8px;font-family:monospace;font-size:.8em;color:#9fb3c8;background:#0f1319;border:1px solid #2a313c;border-radius:6px;padding:8px;word-break:break-all;line-height:1.5"></div>
</div>

<div class="card"><h2>Signals</h2>
 <div class="row" id="roomTabs" style="margin-bottom:10px"></div>
 <table><thead><tr><th>Name</th><th>Bytes</th><th>Repeats</th><th></th></tr></thead>
 <tbody id="sigRows"></tbody></table>
 <details style="margin-top:10px"><summary>Import raw signal (hex)</summary>
  <div class="row" style="margin-top:8px">
   <select id="impRoom" onchange="onRoomSelect(this)" title="Room"></select>
   <select id="impApp" onchange="onAppSelect(this)" title="Appliance"></select>
   <input id="impName" placeholder="button name" maxlength="16">
   <input id="impHex" placeholder="A1B2C3…" style="flex:1;min-width:140px">
   <input id="impRep" type="number" value="1" min="1" max="50" style="width:64px">
   <button onclick="importSignal()">Import</button>
  </div>
 </details>
</div>
</div>

<div id="tabConfig" style="display:none">
<div class="card"><h2>Network &amp; Wi-Fi</h2>
 <div class="row" style="justify-content:space-between">
  <div class="row">
   <span class="badge" id="cfgWifiIp" style="color:#93c5fd;border-color:#1e3a8a">IP: loading…</span>
   <span class="badge" id="cfgWifiRssi">Wi-Fi: —</span>
   <span class="badge" id="cfgWifiAp">Setup AP: 192.168.4.1</span>
   <span class="badge" id="cfgStorage">Storage: —</span>
  </div>
  <a href="/cfg" style="background:#374151;color:#fff;padding:6px 12px;border-radius:6px;text-decoration:none;font-size:.85em">Wi-Fi Setup</a>
 </div>
</div>

<div class="card"><h2>Alexa (Direct Local Discovery)</h2>
 <div class="sub">Emulates a local Philips Hue bridge on your LAN — no cloud, skill, or Home Assistant needed. Say <b>“Alexa, discover devices”</b> on any Echo on the same Wi-Fi. For fans, brightness maps to speed (1–33% Low, 34–66% Med, 67–100% High).</div>
 <div class="row">
  <label><input type="checkbox" id="alxEn" onchange="saveAlexa()"> Enable local Alexa</label>
  <span class="badge" id="alxState">loading…</span>
 </div>
 <div id="alxDevs" class="sub" style="margin-top:8px;margin-bottom:0"></div>
</div>

<div class="card"><h2>MQTT (Home Assistant &amp; Alexa)</h2>
 <div class="sub">Auto-discovers a <b>Fan</b> (3-speed) and <b>Light</b> per room plus every saved signal as a <b>Button</b> in Home Assistant (which exposes them straight to Alexa).</div>
 <div class="row">
  <label><input type="checkbox" id="mqEn"> Enable MQTT</label>
  <span class="badge" id="mqState">disabled</span>
 </div>
 <div class="mq-grid">
  <label for="mqHost">Broker</label>
  <input id="mqHost" placeholder="192.168.x.x">
  <label for="mqPort">Port</label>
  <input id="mqPort" type="number" value="1883">
  <label for="mqUser">User</label>
  <input id="mqUser" placeholder="(optional)">
  <label for="mqPass">Pass</label>
  <input id="mqPass" type="password" placeholder="(unchanged)">
  <label for="mqBase">Base topic</label>
  <input id="mqBase" value="fantxtic">
  <label for="mqHa">HA prefix</label>
  <input id="mqHa" value="homeassistant">
 </div>
 <div class="row" style="margin-top:10px">
  <button class="green" onclick="saveMqtt()">Save &amp; Connect</button>
  <button class="gray" onclick="republishMqtt()">Republish Discovery</button>
 </div>
</div>

<div class="card"><h2>Hardware Pins (CC1101 &amp; Display)</h2>
 <div class="sub">Remap the CC1101 SPI GPIOs for any ESP32 board (no recompile needed). Saving reboots the board cleanly; flash pins (6–11) and invalid outputs (34–39) are blocked automatically.</div>
 <div class="row">
  <label>SCK <input id="pinSck" type="number" min="0" max="39" style="width:62px"></label>
  <label>MISO <input id="pinMiso" type="number" min="0" max="39" style="width:62px"></label>
  <label>MOSI <input id="pinMosi" type="number" min="0" max="39" style="width:62px"></label>
  <label>CSN <input id="pinCsn" type="number" min="0" max="39" style="width:62px"></label>
  <label>GDO0 <input id="pinGdo0" type="number" min="-1" max="39" style="width:62px" title="-1 = unused"></label>
 </div>
 <div class="row" style="margin-top:8px">
  <label><input type="checkbox" id="pinTft" checked> Enable T-Display TFT (auto-disabled if pins overlap 18/19/5/16/23/4/14)</label>
 </div>
 <div class="row" style="margin-top:10px">
  <button class="green" onclick="savePins()">Save Pins &amp; Reboot</button>
  <button class="gray" onclick="pinPreset(25,26,27,32,33,true)">T-Display Default</button>
  <button class="gray" onclick="pinPreset(18,19,23,5,4,false)">ESP32 Std VSPI (Headless)</button>
  <button class="gray" onclick="testRadio()">Test Radio (CC1101)</button>
 </div>
 <div class="sub" style="margin-top:8px;margin-bottom:0"><b>Tip:</b> Set <code>GDO0</code> to <code>-1</code> if unwired. Send <code>resetpins</code> over USB Serial (115200) anytime to restore defaults.</div>
</div>

<div class="card"><h2>Web Password (Basic Auth)</h2>
 <div class="sub">Protect the dashboard and API with your browser's built-in password prompt (auto-filled by Keychain / password managers). Local Alexa &amp; MQTT keep working unaffected.</div>
 <div class="row">
  <span class="badge" id="authState">disabled</span>
 </div>
 <div class="row" style="margin-top:8px">
  <label>User <input id="authUser" value="admin" maxlength="23" style="width:110px"></label>
  <label>Password <input id="authPass" type="password" placeholder="new password" maxlength="47" style="width:150px"></label>
  <label>Confirm <input id="authPass2" type="password" placeholder="confirm" maxlength="47" style="width:150px"></label>
 </div>
 <div class="row" style="margin-top:10px">
  <button class="green" onclick="saveAuth(false)">Set Password</button>
  <button class="gray" onclick="saveAuth(true)">Disable Password</button>
 </div>
 <div class="sub" style="margin-top:8px;margin-bottom:0"><b>Lost password?</b> Hold the ESP32 <b>BOOT</b> button (<code>GPIO0</code>) for <b>10 seconds</b>, or send <code>resetpass</code> over USB Serial (115200 baud) — clears only the web password and keeps all Wi-Fi &amp; saved signals intact.</div>
</div>

<div class="card"><h2>Firmware Update (OTA)</h2>
 <div class="sub" id="otaInfo">Select a compiled <code>firmware.bin</code> to update over Wi-Fi (no USB required).</div>
 <div class="row" style="margin-bottom:10px">
  <button class="gray" id="btnChkUpd" onclick="checkForUpdate(false)">Check for Updates</button>
  <span id="updStatus" style="font-size:.86em;color:#8a93a0"></span>
 </div>
 <div id="updBox" style="display:none;margin-bottom:10px;padding:10px 12px;border-radius:8px;background:#0f1319;border:1px solid #2a313c;font-size:.86em;line-height:1.55"></div>
 <div class="row">
  <input type="file" id="otaFile" accept=".bin,application/octet-stream">
  <button class="green" id="btnOta" onclick="uploadOta()">Upload &amp; Flash</button>
  <span class="badge" id="otaProg"></span>
 </div>
 <div id="otaBarWrap" style="display:none;margin-top:8px;background:#0f1319;border:1px solid #2a313c;border-radius:6px;height:10px;overflow:hidden">
  <div id="otaBar" style="height:100%;width:0%;background:#22c55e;transition:width .15s"></div>
 </div>
</div>

<div class="card" style="border-color:#7f1d1d"><h2 style="color:#fca5a5">Factory Reset</h2>
 <div class="sub">Erase <b>all</b> saved Wi-Fi credentials, RF signals, rooms, RF/MQTT/Alexa settings, custom GPIO pins, and web password, then reboot into the open <b>Fantxtic-Setup</b> access point.</div>
 <div class="row">
  <button class="red" onclick="factoryReset()">Factory Reset Device</button>
 </div>
 <div class="sub" style="margin-top:8px;margin-bottom:0"><b>Hardware fallback:</b> Hold the ESP32 <b>BOOT</b> button (<code>GPIO0</code>) for <b>20 seconds</b> (10 s clears password; keep holding to 20 s to wipe everything), or send <code>factoryreset</code> over USB Serial (115200 baud).</div>
</div>
</div>

<div id="log"></div>
<footer class="ftr">v1.2.1 · <a href="https://www.youtube.com/@rubin-tech" target="_blank" rel="noopener">Rubintech 2026</a></footer>

<div class="modal-bg" id="sigModal" onclick="if(event.target===this)closeInspect()">
 <div class="modal">
  <div class="modal-hdr">
   <h3 id="insTitle">Inspect signal</h3>
   <button class="gray" style="padding:4px 10px" onclick="closeInspect()">&times;</button>
  </div>
  <div class="row" style="margin-bottom:10px">
   <select id="insRoom" title="Room" style="max-width:130px" onchange="syncInspectAppliances()"></select>
   <select id="insApp" title="Appliance" style="max-width:160px"></select>
   <input id="insName" maxlength="16" placeholder="button name" style="flex:1;min-width:110px" onkeydown="if(event.key==='Enter')saveInspectRename()">
   <button class="green" onclick="saveInspectRename()">Save</button>
  </div>
  <div class="row" style="margin-bottom:10px">
   <span class="badge" id="insMeta"></span>
  </div>
  <div id="insFrames" style="display:none;margin-bottom:10px;font-family:monospace;font-size:.82em;color:#86efac;background:#0f1319;border:1px solid #15803d;border-radius:6px;padding:8px;line-height:1.5"></div>
  <div class="hex-box" id="insHex"></div>
  <div class="row" style="margin-top:12px;justify-content:flex-end">
   <button class="gray" onclick="copyInspectHex()">Copy Hex</button>
   <button id="insSendBtn" onclick="sendInspect()">Send</button>
   <button class="gray" onclick="closeInspect()">Close</button>
  </div>
 </div>
</div>

<div class="modal-bg" id="appModal" onclick="if(event.target===this)closeApplianceModal()">
 <div class="modal modal-lg">
  <div class="modal-hdr">
   <h3 id="amTitle">Add Appliance</h3>
   <div class="row" style="gap:6px">
    <span class="badge" id="amRssi">RSSI: —</span>
    <button class="gray" style="padding:4px 10px" onclick="closeApplianceModal()">&times;</button>
   </div>
  </div>

  <div class="step-box">
   <div class="step-title">1. Appliance Identity</div>
   <div class="row">
    <span class="badge" id="amRoomBadge" style="color:#93c5fd;border-color:#1e3a8a">Room: —</span>
    <input id="amName" maxlength="24" placeholder="e.g. Ceiling Fan / Light" style="flex:1;min-width:190px" oninput="validateApplianceModal()">
   </div>
   <div class="row" id="amCopyRow" style="display:none;margin-top:8px">
    <label for="amCopyFrom" style="font-size:.82em;color:#9fb3c8">Copy RF settings from</label>
    <select id="amCopyFrom" style="flex:1;min-width:210px" onchange="copyFromAppliance(this)"></select>
   </div>
   <div id="amNameErr" style="display:none;margin-top:6px;font-size:.82em;color:#ef4444"></div>
  </div>

  <div class="step-box">
   <div class="step-title">2. Frequency (Find with RF Sweep or Enter Directly)</div>
   <div class="row" style="margin-bottom:8px">
    <label>Freq <input id="amFreq" type="number" step="0.01" placeholder="304.25" style="width:110px" oninput="validateApplianceModal()"> MHz</label>
    <button class="gray" style="padding:5px 10px;font-size:.82em" onclick="applyModalFreq()">Tune Radio</button>
    <span class="badge" id="amSweepMsg" style="color:#9fb3c8"></span>
   </div>
   <div class="row" style="margin-bottom:6px">
    <button class="green" style="padding:5px 10px;font-size:.82em" onclick="sweepCont(300,320,0.25)">▶ Cont 300–320</button>
    <button class="green" style="padding:5px 10px;font-size:.82em" onclick="sweepCont(300,464,0.5)">▶ Cont ALL bands</button>
    <button class="green" style="padding:5px 10px;font-size:.82em" onclick="sweepCont(387,464,0.5)">▶ Cont 387–464</button>
    <button class="gray" style="padding:5px 10px;font-size:.82em" onclick="sweepContStop()">■ Stop</button>
   </div>
   <div class="row" style="margin-bottom:6px">
    <button style="padding:5px 10px;font-size:.82em" onclick="sweep(300,320,0.25)">304 band</button>
    <button style="padding:5px 10px;font-size:.82em" onclick="sweep(425,445,0.25)">433 band</button>
    <button style="padding:5px 10px;font-size:.82em" onclick="sweepFineZoom()">Fine Zoom (±1 MHz @ 0.01)</button>
   </div>
   <details style="margin-top:4px"><summary style="font-size:.82em">Custom sweep range</summary>
    <div class="row" style="margin-top:6px">
     <label style="font-size:.82em">Start <input id="swStart" type="number" step="0.01" value="300" style="width:80px"> MHz</label>
     <label style="font-size:.82em">End <input id="swEnd" type="number" step="0.01" value="320" style="width:80px"> MHz</label>
     <label style="font-size:.82em">Step <input id="swStep" type="number" step="0.01" min="0.01" value="0.05" style="width:70px"> MHz</label>
     <button class="gray" style="padding:5px 10px;font-size:.82em" onclick="sweepCustom()">Run</button>
    </div>
   </details>
  </div>

  <div class="step-box">
   <div class="step-title">3. Modulation, Baud Rate &amp; TX Power</div>
   <div class="row" style="margin-bottom:8px">
    <label>Mod
     <select id="amMod" style="width:105px" onchange="validateApplianceModal()">
      <option value="0">OOK/ASK</option>
      <option value="1">2-FSK</option>
      <option value="2">GFSK</option>
     </select>
    </label>
    <label>Rate <input id="amDrate" type="number" step="0.0001" placeholder="9.6" style="width:100px" oninput="validateApplianceModal()"> kBaud</label>
    <label id="amDevWrap" style="display:none">Dev <input id="amDev" type="number" step="1" value="25" style="width:68px" oninput="validateApplianceModal()"> kHz</label>
    <label>TX Power
     <select id="amTxp" style="width:136px" onchange="validateApplianceModal()" title="CC1101 transmit power (+10 dBm is hardware maximum)">
      <option value="10">+10 dBm (Max)</option>
      <option value="7">+7 dBm (High)</option>
      <option value="5">+5 dBm (Med)</option>
      <option value="0">0 dBm (Short)</option>
      <option value="-10">-10 dBm</option>
      <option value="-15">-15 dBm</option>
      <option value="-20">-20 dBm</option>
      <option value="-30">-30 dBm (Min)</option>
     </select>
    </label>
   </div>
   <div class="row">
    <button class="green" id="btnScanAll" style="padding:5px 10px;font-size:.82em" onclick="startScan('all')">Auto-detect All (Mod + Rate)</button>
    <button id="btnScanCur" style="padding:5px 10px;font-size:.82em" onclick="startScan('current')">Scan current mod</button>
    <button class="gray" id="btnScanStop" style="padding:5px 10px;font-size:.82em;display:none" onclick="cancelScan()">Stop</button>
    <label style="font-size:.82em"><input type="checkbox" id="scanAutoApply" checked> Auto-fill if locked</label>
   </div>
   <div id="scanBanner" style="margin-top:8px;font-size:.85em"></div>
   <div style="overflow-x:auto">
    <table id="scanTable" style="display:none;margin-top:8px;font-size:.82em"><thead><tr><th>Mod</th><th>Rate</th><th>Score</th><th>Verdict</th><th>Bytes</th><th>Peak/Base</th><th>Hex</th><th></th></tr></thead>
    <tbody id="scanRows"></tbody></table>
   </div>
  </div>

  <div class="row" style="justify-content:space-between;margin-top:10px">
   <span id="amReady" style="font-size:.84em;color:#f59e0b"></span>
   <div class="row">
    <button class="gray" onclick="closeApplianceModal()">Cancel</button>
    <button class="green" id="btnSaveApp" onclick="saveApplianceModal()" disabled>Save Appliance</button>
   </div>
  </div>
 </div>
</div>
<script>
function esc(s){return String(s).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));}
function log(m){document.getElementById('log').innerText=m;}
async function api(url,opts){const r=await fetch(url,opts);return r.json();}
let settingsTouched=false;
let lastLoopMs=-1;
let allRooms=[];
let allAppliances=[];
let selectedRoom='';
let selectedApp='';
let activeRoomTab='All';
let lastSignalsList=[];
function isValidRfFreq(f){
 return (f>=300.0&&f<=348.5)||(f>=387.0&&f<=464.0);
}
function isAppReady(a){
 return !!(a&&isValidRfFreq(Number(a.freq))&&Number(a.drate)>=0.6&&Number(a.drate)<=500&&a.mod>=0&&a.mod<=2);
}
function fmtTxp(p){
 const n=(p===undefined||p===null)?10:Number(p);
 return (n>0?'+':'')+n+' dBm';
}
function fmtAppRf(a){
 if(!a)return '';
 const m=a.mod===1?'2-FSK':a.mod===2?'GFSK':'OOK';
 return Number(a.freq).toFixed(2)+' MHz \u00b7 '+Number(a.drate).toFixed(1)+' kB \u00b7 '+m+' \u00b7 '+fmtTxp(a.txPower);
}
function appsInRoom(rm){
 return allAppliances.filter(a=>(a.room||'Lab')===rm);
}
function findApp(rm,name){
 return allAppliances.find(a=>(a.room||'Lab')===rm&&a.name===name)||null;
}
function analyzeSignalHex(hx){
 let bits='';
 for(let i=0;i+1<hx.length;i+=2)bits+=parseInt(hx.slice(i,i+2),16).toString(2).padStart(8,'0');
 const frames=[];
 let cur=0;
 while(cur<bits.length){
  const i=bits.indexOf('1',cur);
  if(i<0)break;
  let g=bits.indexOf('0000000000000000000000000000000000000000',i);
  if(g<0)g=bits.length;
  const fr=bits.slice(i,g).replace(/0+$/,'');
  if(fr.length>80){
   const pulses=[];
   let j=0;
   while(j<fr.length){
    if(fr[j]==='1'){
     let k=j;while(k<fr.length&&fr[k]==='1')k++;
     pulses.push(k-j);j=k;
    }
    else{
     j++;
    }
   }
   const code=pulses.map(p=>p>=5?'1':'0').join('');
   const hexCode='0x'+BigInt('0b'+code).toString(16).toUpperCase();
   frames.push({bits:pulses.length,code:code,hex:hexCode});
  }
  cur=g+40;
 }
 const counts={};
 let bestCode='',bestCount=0;
 frames.forEach(f=>{
  counts[f.code]=(counts[f.code]||0)+1;
  if(counts[f.code]>bestCount){bestCount=counts[f.code];bestCode=f.code;}
 });
 return {frames:frames,bestCode:bestCode,bestCount:bestCount};
}
let lastCapQuality=null;
function syncRoomControls(){
 if(!allRooms.includes(selectedRoom))selectedRoom=allRooms[0]||'';
 if(activeRoomTab!=='All'&&!allRooms.includes(activeRoomTab))activeRoomTab='All';
 ['capRoom','impRoom'].forEach(id=>{
  const sel=document.getElementById(id);
  if(!sel||document.activeElement===sel)return;
  sel.innerHTML='';
  if(!allRooms.length){
   const o=document.createElement('option');o.value='';o.textContent='(No rooms)';sel.appendChild(o);
  }
  else{
   allRooms.forEach(r=>{
    const o=document.createElement('option');o.value=r;o.textContent=r;sel.appendChild(o);
   });
  }
  sel.value=selectedRoom;
 });
 syncApplianceControls();
 const tabs=document.getElementById('roomTabs');
 if(tabs){
  tabs.innerHTML='';
  ['All',...allRooms].forEach(r=>{
   const b=document.createElement('button');
   b.className='tab'+(activeRoomTab===r?' active':'');
   b.textContent=r;
   b.onclick=()=>{
    activeRoomTab=r;
    if(r!=='All'){
     selectedRoom=r;
     const ra=appsInRoom(r);
     if(!ra.some(a=>a.name===selectedApp))selectedApp='';
    }
    syncRoomControls();renderSignals(true);
   };
   tabs.appendChild(b);
  });
 }
 const drb=document.getElementById('btnDelRoom');
 if(drb){
  drb.disabled=!selectedRoom;
  drb.title=selectedRoom?'Delete room "'+selectedRoom+'"':'No rooms to delete';
 }
 const aab=document.getElementById('btnAddApp');
 if(aab){
  aab.disabled=!selectedRoom;
  aab.title=selectedRoom?'Add appliance in "'+selectedRoom+'"':'Add a room first';
 }
}
function syncApplianceControls(){
 const ra=appsInRoom(selectedRoom);
 if(selectedApp&&!ra.some(a=>a.name===selectedApp))selectedApp='';
 ['capApp','impApp'].forEach(id=>{
  const sel=document.getElementById(id);
  if(!sel||document.activeElement===sel)return;
  sel.innerHTML='';
  const none=document.createElement('option');
  none.value='';none.textContent='(No appliance)';sel.appendChild(none);
  ra.forEach(a=>{
   const o=document.createElement('option');
   o.value=a.name;
   o.textContent=a.name+' ('+fmtAppRf(a)+')';
   sel.appendChild(o);
  });
  sel.value=selectedApp;
 });
 const cur=selectedApp?findApp(selectedRoom,selectedApp):null;
 const ready=!!(selectedRoom&&cur&&isAppReady(cur));
 const eab=document.getElementById('btnEditApp');
 if(eab){
  eab.disabled=!cur;
  eab.title=cur?'Edit "'+cur.name+'" RF settings or name':'Select an appliance to edit';
 }
 const dab=document.getElementById('btnDelApp');
 if(dab){
  dab.disabled=!selectedApp;
  dab.title=selectedApp?'Delete appliance "'+selectedApp+'"':'Select an appliance to delete';
 }
 const rfBadge=document.getElementById('capAppRf');
 if(rfBadge){
  if(cur){
   rfBadge.style.display='';
   rfBadge.textContent=fmtAppRf(cur);
  }
  else{
   rfBadge.style.display='none';
  }
 }
 const capBtn=document.getElementById('btnCap');
 const capSt=document.getElementById('capState')?document.getElementById('capState').innerText:'idle';
 if(capBtn){
  capBtn.disabled=(!ready&&capSt!=='capturing');
  capBtn.title=ready?'Start capturing for "'+selectedRoom+' / '+selectedApp+'"':'Select or add a configured appliance (freq, baud rate, modulation) first';
 }
 const lockHint=document.getElementById('capLockHint');
 if(lockHint){
  if(ready){
   lockHint.style.display='none';
  }
  else{
   lockHint.style.display='';
   lockHint.textContent=!selectedRoom?'Add a Room and Appliance to enable capture':'Select or add a configured Appliance to enable capture';
  }
 }
 const sb=document.getElementById('btnSaveCap');
 const sh=document.getElementById('saveHint');
 if(sb){
  sb.disabled=!ready;
  sb.title=ready?'Save button into "'+selectedRoom+' / '+selectedApp+'"':'Select or add a configured Room and Appliance to save';
 }
 if(sh){
  if(!ready){
   sh.style.display='';
   sh.textContent=!selectedRoom?'Add a Room & Appliance to save':'Select or add an Appliance to save';
  }
  else{
   sh.style.display='none';
  }
 }
}
async function promptAddRoom(targetSel){
 const raw=prompt('New room name (letters, numbers, spaces, max 16):');
 if(!raw||!raw.trim()){
  if(targetSel)targetSel.value=selectedRoom;
  return;
 }
 const r=raw.trim();
 const res=await api('/api/v1/rooms',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({room:r})});
 if(res.ok){
  if(res.rooms)allRooms=res.rooms;
  else if(!allRooms.includes(r))allRooms.push(r);
  selectedRoom=r;
  selectedApp='';
  activeRoomTab=r;
  syncRoomControls();
  renderSignals();
  log('Added & selected room "'+r+'".');
 }
 else{
  if(targetSel)targetSel.value=selectedRoom;
  log('Add room failed: '+(res.error||'bad name'));
 }
}
async function deleteRoom(rm){
 if(!rm)return;
 const sigs=lastSignalsList.filter(s=>(s.room||'Lab')===rm).length;
 const apps=appsInRoom(rm).length;
 let needConfirm=false;
 if(sigs||apps){
  needConfirm=true;
  const typed=prompt('WARNING: This permanently deletes room "'+rm+'", '+apps+' appliance(s), and '+sigs+' saved button(s).\n\nType "'+rm+'" to confirm:');
  if(typed!==rm){log('Delete room cancelled.');return;}
 }
 else{
  if(!confirm('Delete empty room "'+rm+'"?'))return;
 }
 const res=await api('/api/v1/rooms?room='+encodeURIComponent(rm)+(needConfirm?'&confirm=1':''),{method:'DELETE'});
 if(res.ok){
  allRooms=res.rooms||[];
  allAppliances=allAppliances.filter(a=>(a.room||'Lab')!==rm);
  lastSignalsList=lastSignalsList.filter(s=>(s.room||'Lab')!==rm);
  activeRoomTab='All';
  selectedRoom=allRooms[0]||'';
  selectedApp='';
  syncRoomControls();
  renderSignals(true);
  log('Deleted room "'+rm+'".');
  refreshSignals(true);
  loadAlexa();
 }
 else{
  log('Delete room failed: '+(res.error||'cannot delete'));
 }
}
let amMode='add';
let amRoom='';
let amOrigName='';
let amSweepStarted=false;
let amSweepArmed=false;
let amScanArmed=false;
let amLastSweepPeak='';
let amLastScanLockedSig='';
function isAppModalOpen(){
 const m=document.getElementById('appModal');
 return !!(m&&m.classList.contains('open'));
}
function openApplianceModal(isEdit,rm,name){
 const targetRoom=rm||selectedRoom;
 if(!targetRoom){log('Add a room first.');return;}
 amMode=isEdit?'edit':'add';
 amRoom=targetRoom;
 amOrigName=isEdit?(name||''):'';
 amSweepStarted=false;
 amSweepArmed=false;
 amScanArmed=false;
 amLastSweepPeak='';
 amLastScanLockedSig='';
 const existing=isEdit?findApp(targetRoom,amOrigName):null;
 document.getElementById('amTitle').textContent=isEdit?('Edit Appliance \u2014 '+targetRoom+' / '+amOrigName):('Add Appliance in "'+targetRoom+'"');
 document.getElementById('amRoomBadge').textContent='Room: '+targetRoom;
 document.getElementById('amName').value=existing?existing.name:'';
 document.getElementById('amFreq').value=existing?Number(existing.freq).toFixed(2):'';
 document.getElementById('amDrate').value=existing?Number(existing.drate).toFixed(4).replace(/0+$/,'').replace(/\.$/,''):'';
 document.getElementById('amMod').value=existing?String(existing.mod):'0';
 document.getElementById('amDev').value=existing?Number(existing.dev||25).toFixed(0):'25';
 document.getElementById('amTxp').value=existing?String(existing.txPower!==undefined?existing.txPower:10):'10';
 const copyRow=document.getElementById('amCopyRow');
 const copySel=document.getElementById('amCopyFrom');
 if(copyRow&&copySel){
  if(!isEdit&&allAppliances.length>0){
   copySel.innerHTML='';
   const ph=document.createElement('option');
   ph.value='';ph.textContent='(Start fresh — or pick an existing appliance to copy)';
   copySel.appendChild(ph);
   allAppliances.forEach((a,idx)=>{
    const o=document.createElement('option');
    o.value=String(idx);
    o.textContent=(a.room||'Lab')+' / '+a.name+' ('+fmtAppRf(a)+')';
    copySel.appendChild(o);
   });
   copySel.value='';
   copyRow.style.display='';
  }
  else{
   copyRow.style.display='none';
  }
 }
 const ms=document.getElementById('amSweepMsg');
 ms.style.color='#9fb3c8';
 ms.textContent='Run sweep or enter MHz';
 document.getElementById('scanBanner').innerHTML='';
 document.getElementById('scanRows').innerHTML='';
 document.getElementById('scanTable').style.display='none';
 document.getElementById('btnScanAll').disabled=false;
 document.getElementById('btnScanCur').disabled=false;
 document.getElementById('btnScanStop').style.display='none';
 document.getElementById('btnSaveApp').textContent=isEdit?'Save Changes':'Save Appliance';
 // Clear any prior completed rate-scan state on the device so this modal starts fresh.
 api('/api/v1/ratescan/cancel',{method:'POST'}).catch(()=>{});
 validateApplianceModal();
 document.getElementById('appModal').classList.add('open');
 setTimeout(()=>document.getElementById('amName').focus(),50);
}
function copyFromAppliance(sel){
 if(!sel||sel.value==='')return;
 const a=allAppliances[parseInt(sel.value,10)];
 if(!a)return;
 document.getElementById('amFreq').value=Number(a.freq).toFixed(2);
 document.getElementById('amDrate').value=Number(a.drate).toFixed(4).replace(/0+$/,'').replace(/\.$/,'');
 document.getElementById('amMod').value=String(a.mod);
 document.getElementById('amDev').value=Number(a.dev||25).toFixed(0);
 document.getElementById('amTxp').value=String(a.txPower!==undefined?a.txPower:10);
 const nameEl=document.getElementById('amName');
 if(!nameEl.value.trim()){
  const taken=appsInRoom(amRoom).some(x=>x.name.toLowerCase()===a.name.toLowerCase());
  if(!taken)nameEl.value=a.name;
 }
 const ms=document.getElementById('amSweepMsg');
 if(ms){
  ms.style.color='#93c5fd';
  ms.textContent='Copied RF profile from '+(a.room||'Lab')+' / '+a.name;
 }
 validateApplianceModal();
}
function closeApplianceModal(){
 const m=document.getElementById('appModal');
 if(m)m.classList.remove('open');
 const hadScan=amScanArmed;
 amSweepArmed=false;
 amScanArmed=false;
 if(amSweepStarted){
  amSweepStarted=false;
  api('/api/v1/sweepcont/stop',{method:'POST'}).catch(()=>{});
 }
 const bStop=document.getElementById('btnScanStop');
 if(hadScan||(bStop&&bStop.style.display!=='none')){
  api('/api/v1/ratescan/cancel',{method:'POST'}).catch(()=>{});
 }
}
function validateApplianceModal(){
 const name=document.getElementById('amName').value.trim();
 const freq=parseFloat(document.getElementById('amFreq').value);
 const drate=parseFloat(document.getElementById('amDrate').value);
 const mod=parseInt(document.getElementById('amMod').value,10);
 const txp=parseInt(document.getElementById('amTxp').value,10);
 const devWrap=document.getElementById('amDevWrap');
 if(devWrap)devWrap.style.display=(mod===1||mod===2)?'':'none';

 const nameValid=/^[A-Za-z0-9 _\-\/&]{1,24}$/.test(name);
 const dup=name&&appsInRoom(amRoom).some(a=>a.name.toLowerCase()===name.toLowerCase()&&!(amMode==='edit'&&a.name.toLowerCase()===amOrigName.toLowerCase()));
 const nameErr=document.getElementById('amNameErr');
 if(dup){
  nameErr.style.display='';
  nameErr.textContent='An appliance named "'+name+'" already exists in "'+amRoom+'".';
 }
 else if(name&&!nameValid){
  nameErr.style.display='';
  nameErr.textContent='Allowed characters: A-Z, a-z, 0-9, space, _ - / & (max 24).';
 }
 else{
  nameErr.style.display='none';
 }

 const freqOk=isValidRfFreq(freq);
 const rateOk=(drate>=0.6&&drate<=500.0);
 const modOk=(mod===0||mod===1||mod===2);
 const allOk=(nameValid&&!dup&&freqOk&&rateOk&&modOk);

 const readyEl=document.getElementById('amReady');
 if(allOk){
  readyEl.style.color='#22c55e';
  readyEl.textContent='\u2713 Ready: '+freq.toFixed(2)+' MHz \u00b7 '+drate+' kB \u00b7 '+modLabel(mod)+' \u00b7 '+fmtTxp(txp);
 }
 else{
  const missing=[];
  if(!nameValid||dup)missing.push('unique name');
  if(!freqOk)missing.push('frequency (300\u2013348.5 or 387\u2013464 MHz)');
  if(!rateOk)missing.push('baud rate (0.6\u2013500 kB)');
  readyEl.style.color='#f59e0b';
  readyEl.textContent='Required before saving: '+missing.join(', ');
 }
 document.getElementById('btnSaveApp').disabled=!allOk;
 return allOk;
}
async function applyModalFreq(){
 const f=parseFloat(document.getElementById('amFreq').value);
 if(!isValidRfFreq(f)){log('Enter a valid frequency (300\u2013348.5 or 387\u2013464 MHz).');return;}
 const d=parseFloat(document.getElementById('amDrate').value)||9.6;
 const m=parseInt(document.getElementById('amMod').value,10)||0;
 const dev=parseFloat(document.getElementById('amDev').value)||25;
 const txp=parseInt(document.getElementById('amTxp').value,10);
 const r=await api('/api/v1/settings',{method:'POST',headers:{'Content-Type':'application/json'},
  body:JSON.stringify({freq:f,drate:d,mod:m,dev:dev,txPower:isNaN(txp)?10:txp})});
 log(r.ok?'Tuned CC1101 to '+f.toFixed(2)+' MHz.':'Tune failed: '+(r.error||''));
}
async function saveApplianceModal(){
 if(!validateApplianceModal())return;
 const name=document.getElementById('amName').value.trim();
 const freq=parseFloat(document.getElementById('amFreq').value);
 const drate=parseFloat(document.getElementById('amDrate').value);
 const mod=parseInt(document.getElementById('amMod').value,10);
 const dev=parseFloat(document.getElementById('amDev').value)||25;
 const txp=parseInt(document.getElementById('amTxp').value,10);
 const btn=document.getElementById('btnSaveApp');
 btn.disabled=true;
 const url=(amMode==='edit')?'/api/v1/appliances/update':'/api/v1/appliances';
 const body=(amMode==='edit')
  ?{room:amRoom,name:amOrigName,newName:name,freq:freq,drate:drate,mod:mod,dev:dev,txPower:isNaN(txp)?10:txp}
  :{room:amRoom,name:name,freq:freq,drate:drate,mod:mod,dev:dev,txPower:isNaN(txp)?10:txp};
 const res=await api(url,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});
 if(res.ok){
  if(res.appliances)allAppliances=res.appliances;
  selectedRoom=amRoom;
  selectedApp=name;
  closeApplianceModal();
  syncRoomControls();
  renderSignals(true);
  refreshSignals(true);
  setTimeout(refresh,350);
  log((amMode==='edit'?'Updated':'Created')+' appliance "'+amRoom+' / '+name+'" ('+freq.toFixed(2)+' MHz \u00b7 '+drate+' kB \u00b7 '+modLabel(mod)+' \u00b7 '+fmtTxp(txp)+') \u2014 ready to capture!');
 }
 else{
  btn.disabled=false;
  alert('Save appliance failed: '+(res.error||'invalid settings'));
  log('Save appliance failed: '+(res.error||''));
 }
}
async function selectAppliance(rm,name,scrollTop){
 selectedRoom=rm;
 selectedApp=name||'';
 syncRoomControls();
 renderSignals();
 if(!name)return;
 const res=await api('/api/v1/appliances/select',{
  method:'POST',
  headers:{'Content-Type':'application/json'},
  body:JSON.stringify({room:rm,name:name})
 });
 if(res.ok){
  settingsTouched=false;
  const a=res.appliance||findApp(rm,name);
  log('\u2713 Tuned to "'+rm+' / '+name+'"'+(a?' ('+fmtAppRf(a)+') — ready to capture!':''));
  setTimeout(refresh,350);
  if(scrollTop)window.scrollTo({top:0,behavior:'smooth'});
 }
 else{
  log('Appliance select failed: '+(res.error||''));
 }
}
async function deleteAppliance(rm,name){
 const cnt=lastSignalsList.filter(s=>(s.room||'Lab')===rm&&(s.appliance||'')===name).length;
 let needConfirm=false;
 if(cnt){
  needConfirm=true;
  const typed=prompt('WARNING: This permanently deletes appliance "'+rm+' / '+name+'" AND all '+cnt+' saved button(s).\n\nType "'+name+'" to confirm:');
  if(typed!==name){log('Delete appliance cancelled.');return;}
 }
 else{
  if(!confirm('Delete empty appliance "'+rm+' / '+name+'"?'))return;
 }
 const res=await api('/api/v1/appliances?room='+encodeURIComponent(rm)+'&name='+encodeURIComponent(name)+(needConfirm?'&confirm=1':''),{method:'DELETE'});
 if(res.ok){
  if(selectedRoom===rm&&selectedApp===name)selectedApp='';
  allAppliances=allAppliances.filter(a=>!((a.room||'Lab')===rm&&a.name===name));
  lastSignalsList=lastSignalsList.filter(s=>!((s.room||'Lab')===rm&&(s.appliance||'')===name));
  syncRoomControls();
  renderSignals(true);
  log('Deleted appliance "'+rm+' / '+name+'".');
  refreshSignals(true);
  loadAlexa();
 }
 else{
  log('Delete appliance failed: '+(res.error||''));
 }
}
function onRoomSelect(sel){
 if(sel.value==='__add__'){promptAddRoom(sel);return;}
 selectedRoom=sel.value;
 selectedApp='';
 syncRoomControls();
}
function onAppSelect(sel){
 if(sel.value==='__add__'){openApplianceModal(false);return;}
 selectedApp=sel.value;
 ['capApp','impApp'].forEach(id=>{const s=document.getElementById(id);if(s&&s!==sel)s.value=selectedApp;});
 syncApplianceControls();
 renderSignals();
 if(selectedApp)selectAppliance(selectedRoom,selectedApp,false);
}

async function refresh(){
 try{
  const d=await api('/api/v1/status');
  const w=d.wifi;
  const ipEl=document.getElementById('cfgWifiIp');
  const wrEl=document.getElementById('cfgWifiRssi');
  const apEl=document.getElementById('cfgWifiAp');
  if(ipEl)ipEl.textContent=w.connected?('IP: '+w.ip):('AP Only: '+w.apIp);
  if(wrEl){
   wrEl.textContent=w.connected?('Wi-Fi: '+w.rssi+' dBm'):'Wi-Fi: disconnected';
   wrEl.style.color=w.connected?(w.rssi>=-65?'#22c55e':w.rssi>=-78?'#f59e0b':'#ef4444'):'#8a93a0';
  }
  if(apEl)apEl.textContent='Setup AP: '+w.apIp;
  const stEl=document.getElementById('cfgStorage');
  if(stEl&&d.storage&&d.storage.total>0){
   const pct=Math.round(d.storage.used*100/d.storage.total);
   stEl.textContent='Storage: '+d.signals+'/'+(d.storage.maxSignals||48)+' signals ('+pct+'% NVS)';
   stEl.style.color=pct>=90?'#ef4444':pct>=75?'#f59e0b':'#9fb3c8';
  }
  const atEl=document.getElementById('antTuning');
  const arEl=document.getElementById('antRssi');
  const asEl=document.getElementById('antSigs');
  if(atEl){
   atEl.textContent=d.rf.freq.toFixed(2)+' MHz @ '+d.rf.drate.toFixed(4).replace(/0+$/,'').replace(/\.$/,'')+' kBaud · '
    +(d.rf.modulation===1?'2-FSK':d.rf.modulation===2?'GFSK':'OOK')+' · '+fmtTxp(d.rf.txPower)
    +(d.rf.sweepCont?'  [SWEEP RUNNING]':'');
  }
  if(arEl){
   arEl.textContent='RSSI: '+d.rf.rssi+' dBm';
   arEl.style.color=d.rf.rssi>=-80?'#22c55e':'#9fb3c8';
   arEl.style.borderColor=d.rf.rssi>=-80?'#15803d':'#2a313c';
  }
  if(asEl)asEl.textContent=d.signals+' signal'+(d.signals===1?'':'s');
  if(isAppModalOpen()){
   const mr=document.getElementById('amRssi');
   if(mr)mr.textContent='RSSI: '+d.rf.rssi+' dBm';
   if(amSweepArmed){
    const ms=document.getElementById('amSweepMsg');
    if(ms){
     if(d.rf.sweepCont){
      ms.style.color='#22c55e';
      ms.textContent=(d.last&&d.last.action&&/^sweep /i.test(d.last.action))?d.last.action:'Sweeping\u2026 hold remote button';
     }
     else if(d.last&&d.last.action&&/^sweep (peak|lock)/i.test(d.last.action)){
      ms.style.color='#22c55e';
      ms.textContent=d.last.action;
     }
    }
    if(d.last&&d.last.action&&/^sweep (peak|lock)/i.test(d.last.action)){
     const fStr=d.rf.freq.toFixed(2);
     const sig=d.last.action+'|'+fStr;
     if(sig!==amLastSweepPeak){
      amLastSweepPeak=sig;
      const fi=document.getElementById('amFreq');
      if(fi&&document.activeElement!==fi){
       fi.value=fStr;
       validateApplianceModal();
      }
     }
    }
   }
  }
  const st=d.capture.state;
  const el=document.getElementById('capState');
  el.innerText=st; el.className='state '+st;
  document.getElementById('capBytes').innerText=d.capture.bytes+' bytes';
  const hx=n=>'0x'+(+n).toString(16).padStart(2,'0');
  document.getElementById('capDiag').innerText=(st==='capturing'||st==='complete')
    ?('gate '+d.capture.gate+' · peak '+d.capture.peakRssi+' dBm · '+d.capture.overflows+' flush'+(d.capture.overflows===1?'':'es')
      +' · marc '+hx(d.capture.marc)+' rxb '+d.capture.rxb
      +' mdm '+hx(d.capture.mdmcfg2)+' pkt '+hx(d.capture.pktctrl0)
      +(d.capture.resets>0?' · RESETS '+d.capture.resets:''))
    :'';
  document.getElementById('btnCap').innerText=st==='capturing'?'Capturing…':'Start';
  document.getElementById('saveRow').style.display=st==='complete'?'flex':'none';
  const ch=document.getElementById('capHex');
  const cv=document.getElementById('capVerify');
  if(st==='complete'&&d.capture.hex){
   const qa=analyzeSignalHex(d.capture.hex);
   lastCapQuality=qa;
   const exactReps=qa.bestCount;
   const reps=d.capture.repeats||0, pct=d.capture.repeatPct||0, per=d.capture.periodBits||0;
   const verified=(exactReps>=3)||(qa.frames.length===0&&reps>=3);
   if(verified){
    cv.innerText='\u2713 '+(exactReps>=3?exactReps:reps)+'\u00d7 verified'
     +(exactReps>=3?' (exact identical frames)':' ('+Math.round(per/8)+'B frame \u00b7 '+pct+'% match)');
    cv.style.color='#22c55e'; cv.style.borderColor='#15803d';
   }
   else{
    cv.innerText='\u2717 only '+(qa.frames.length?exactReps:reps)+'\u00d7 identical frame'
     +((qa.frames.length?exactReps:reps)===1?'':'s')+' (want 3\u00d7 \u2014 re-capture)';
    cv.style.color='#ef4444'; cv.style.borderColor='#b91c1c';
   }
   let html='';
   if(qa.frames.length){
    qa.frames.forEach((f,idx)=>{
     const ok=(f.code===qa.bestCode&&qa.bestCount>=2);
     html+='<div style="color:'+(ok?'#86efac':'#fca5a5')+'">Frame '+(idx+1)+' ('+f.bits+' bits): '+f.hex+' ['+f.code+']'+(ok?'':' \u26a0')+'</div>';
    });
    html+='<div style="margin-top:6px;color:#64748b">Raw ('+d.capture.bytes+' B): '+esc(d.capture.hex)+'</div>';
   }
   else if(per>=20&&reps>=2){
    const raw=d.capture.hex.slice((d.capture.trimOffset||0)*2);
    const bytes=[];
    for(let i=0;i+1<raw.length;i+=2)bytes.push(parseInt(raw.slice(i,i+2),16));
    const totalBits=bytes.length*8;
    const getB=idx=>(bytes[idx>>3]>>(7-(idx&7)))&1;
    const sliceHex=(bitOff,nBits)=>{
     let s='';
     for(let b=0;b<nBits;b+=8){
      let v=0;
      for(let j=0;j<8&&(b+j)<nBits;j++){if(bitOff+b+j<totalBits)v|=(getB(bitOff+b+j)<<(7-j));}
      s+=v.toString(16).toUpperCase().padStart(2,'0');
     }
     return s;
    };
    const showN=Math.min(reps,4);
    for(let k=0;k<showN&&(k+1)*per<=totalBits;k++){
     let bestOff=k*per;
     if(k>0){
      let bestM=-1;
      for(let dd=-2;dd<=2;dd++){
       const off=k*per+dd;
       if(off<0||off+per>totalBits)continue;
       let m=0;for(let j=0;j<per;j++)if(getB(j)===getB(off+j))m++;
       if(m>bestM){bestM=m;bestOff=off;}
      }
     }
     html+='<div style="color:'+(reps>=3?'#86efac':'#fde68a')+'">Frame '+(k+1)+': '+sliceHex(bestOff,per)+'</div>';
    }
    html+='<div style="margin-top:6px;color:#64748b">Raw ('+d.capture.bytes+' B): '+esc(d.capture.hex)+'</div>';
   }
   else{
    html='<div>Raw ('+d.capture.bytes+' B): '+esc(d.capture.hex)+'</div>';
   }
   ch.style.display=''; ch.innerHTML=html;
  }
  else{
   ch.style.display='none'; cv.innerText=''; lastCapQuality=null;
  }
  if(d.last.action)log((d.last.ok?'\u2713 ':'\u2717 ')+d.last.action);
  // Heartbeat: if the device's loop timer didn't advance since the last
  // refresh, the firmware is wedged (frozen task) — say so loudly.
  if(lastLoopMs>=0&&d.loopMs===lastLoopMs)log('⚠ STALE: device loop is frozen — power-cycle the board');
  lastLoopMs=d.loopMs;
  syncApplianceControls();
  if(d.ota&&d.ota.slot){
   if(d.ota.version)currentFwVer=d.ota.version;
   document.getElementById('otaInfo').innerText='Running v'+(d.ota.version||'1.2.1')+' (slot '+d.ota.slot+') · built '+d.ota.built+' — upload firmware.bin to flash over Wi-Fi.';
  }
  if(d.ghOta&&d.ghOta.state){
   updateGhOtaUi(d.ghOta);
  }
  if(d.mqtt){
   const ms=document.getElementById('mqState');
   if(!d.mqtt.enabled){ms.innerText='disabled';ms.style.color='#8a93a0';}
   else if(d.mqtt.connected){ms.innerText='\u2713 connected';ms.style.color='#22c55e';}
   else{ms.innerText='disconnected (rc '+d.mqtt.state+')';ms.style.color='#f59e0b';}
  }
  if(st==='complete'&&!document.getElementById('capName').value)
   document.getElementById('capName').value='signal'+(d.signals+1);
 }catch(e){}
}
let editingSigKey=null;
function isTableInputFocused(){
 const tb=document.getElementById('sigRows');
 const ae=document.activeElement;
 return !!(tb&&ae&&tb.contains(ae)&&(ae.tagName==='INPUT'||ae.tagName==='SELECT'));
}
function renderSignals(force){
 const tb=document.getElementById('sigRows');
 if(!tb)return;
 if(!force&&(editingSigKey||isTableInputFocused()))return;
 tb.innerHTML='';
 const list=activeRoomTab==='All'?lastSignalsList:lastSignalsList.filter(s=>(s.room||'Lab')===activeRoomTab);
 const visApps=activeRoomTab==='All'?allAppliances:appsInRoom(activeRoomTab);
 if(!list.length&&!visApps.length){
  tb.innerHTML='<tr><td colspan="4" style="color:#8a93a0">No appliances or buttons in '+(activeRoomTab==='All'?'any room':esc(activeRoomTab))+' yet.</td></tr>';
  return;
 }
 const appendSigRow=(s,indented)=>{
  const tr=document.createElement('tr');
  if(indented)tr.className='sig-indent';
  const safeN=esc(s.name).replace(/'/g,"\\u0027");
  const safeR=esc(s.room||'Lab').replace(/'/g,"\\u0027");
  const qa=s.hex?analyzeSignalHex(s.hex):{frames:[],bestCount:0};
  const bad=(qa.frames.length>0&&qa.bestCount<3);
  const nameHtml=bad
   ?'<b style="color:#ef4444">'+esc(s.name)+'</b> <span class="badge" style="color:#ef4444;border-color:#b91c1c" title="Only '+qa.bestCount+' identical frame(s) found — click Inspect or re-capture">\u26a0 '+qa.bestCount+'\u00d7</span>'
   :'<b>'+esc(s.name)+'</b>';
  tr.innerHTML='<td>'+nameHtml+' <button class="ico-btn" title="Rename button" onclick="startRename(this,\''+safeN+'\',\''+safeR+'\')">\u270e</button></td><td>'+s.len+'</td>'
   +'<td><input type="number" min="1" max="50" value="'+s.repeats+'" style="width:58px" onchange="setRep(\''+safeN+'\',\''+safeR+'\',this.value)"></td>'
   +'<td style="white-space:nowrap"><button onclick="sendSig(\''+safeN+'\',\''+safeR+'\')">Send</button> '
   +'<button class="gray" onclick="inspectSig(\''+safeN+'\',\''+safeR+'\')">Inspect</button> '
   +'<button class="red" onclick="delSig(\''+safeN+'\',\''+safeR+'\')">Delete</button></td>';
  tb.appendChild(tr);
 };
 const appendGap=(cls)=>{const g=document.createElement('tr');g.className=cls;g.innerHTML='<td colspan="4"></td>';tb.appendChild(g);};
 const roomsOrder=activeRoomTab==='All'
  ?[...new Set([...visApps.map(a=>a.room||'Lab'),...list.map(s=>s.room||'Lab')])]
  :[activeRoomTab];
 roomsOrder.forEach((rm,rIdx)=>{
  const group=list.filter(s=>(s.room||'Lab')===rm);
  const rApps=appsInRoom(rm);
  if(activeRoomTab==='All'){
   if(rIdx>0)appendGap('room-gap');
   const hr=document.createElement('tr');hr.className='room-hdr';
   hr.innerHTML='<td colspan="4">'+esc(rm)+' ('+group.length+')</td>';
   tb.appendChild(hr);
  }
  const appNames=[...rApps.map(a=>a.name)];
  group.forEach(s=>{if(s.appliance&&!appNames.includes(s.appliance))appNames.push(s.appliance);});
  appNames.forEach((an,aIdx)=>{
   if(aIdx>0)appendGap('app-gap');
   const appObj=findApp(rm,an);
   const aSigs=group.filter(s=>(s.appliance||'')===an);
   const safeR=esc(rm).replace(/'/g,"\\u0027");
   const safeA=esc(an).replace(/'/g,"\\u0027");
   const isSel=(selectedRoom===rm&&selectedApp===an);
   const ah=document.createElement('tr');
   ah.className='app-hdr'+(isSel?' active':'');
   const rfTag=appObj?' <span class="badge" style="font-size:.76em;color:#93c5fd;border-color:#1e3a8a">'+esc(fmtAppRf(appObj))+'</span>':'';
   ah.innerHTML='<td colspan="4"><div class="row" style="justify-content:space-between">'
    +'<div><button class="app-link" title="Click to select & tune CC1101 to this appliance for capturing" onclick="selectAppliance(\''+safeR+'\',\''+safeA+'\',true)">'+esc(an)+'</button>'
    +(appObj?' <button class="ico-btn" title="Edit appliance RF settings or name" onclick="openApplianceModal(true,\''+safeR+'\',\''+safeA+'\')">\u2699</button>':'')+rfTag
    +' <span style="color:#64748b;font-size:.82em">('+aSigs.length+' button'+(aSigs.length===1?'':'s')+')</span></div>'
    +'<div class="row" style="gap:4px"><button class="gray" style="padding:3px 9px;font-size:.8em" onclick="selectAppliance(\''+safeR+'\',\''+safeA+'\',true)">'+(isSel?'\u2713 Selected':'Capture here')+'</button>'
    +'</div></div></td>';
   tb.appendChild(ah);
   aSigs.forEach(s=>appendSigRow(s,true));
  });
  const ungrouped=group.filter(s=>!(s.appliance||''));
  if(ungrouped.length){
   if(appNames.length){
    appendGap('app-gap');
    const gh=document.createElement('tr');gh.className='app-hdr';
    gh.innerHTML='<td colspan="4" style="color:#8a93a0">Unassigned buttons ('+ungrouped.length+')</td>';
    tb.appendChild(gh);
   }
   ungrouped.forEach(s=>appendSigRow(s,appNames.length>0));
  }
 });
}
function startRename(btn,name,room){
 const td=btn.closest('td');
 if(!td)return;
 editingSigKey=(room||'Lab')+'\0'+name;
 td.innerHTML='';
 const inp=document.createElement('input');
 inp.type='text';inp.maxLength=16;inp.value=name;inp.style.width='130px';
 const ok=document.createElement('button');
 ok.className='green';ok.textContent='\u2713';ok.style.padding='5px 9px';ok.style.marginLeft='4px';
 const cx=document.createElement('button');
 cx.className='gray';cx.textContent='\u00d7';cx.style.padding='5px 9px';cx.style.marginLeft='4px';
 const finish=()=>{editingSigKey=null;renderSignals();};
 const commit=()=>{
  const nn=inp.value.trim();
  if(!nn||nn===name){finish();return;}
  renameSig(name,room||'Lab',nn,room||'Lab').then(done=>{editingSigKey=null;if(done)refreshSignals();else renderSignals();});
 };
 ok.onmousedown=e=>e.preventDefault();
 cx.onmousedown=e=>e.preventDefault();
 ok.onclick=commit;
 cx.onclick=finish;
 inp.onkeydown=e=>{if(e.key==='Enter')commit();else if(e.key==='Escape')finish();};
 td.appendChild(inp);td.appendChild(ok);td.appendChild(cx);
 inp.focus();inp.select();
}
async function renameSig(oldName,oldRoom,newName,newRoom,newApp){
 const body={name:oldName,room:oldRoom||'Lab',newName:newName,newRoom:newRoom||oldRoom||'Lab'};
 if(newApp!==undefined)body.newAppliance=newApp;
 const res=await api('/api/v1/signals/rename',{
  method:'POST',
  headers:{'Content-Type':'application/json'},
  body:JSON.stringify(body)
 });
 if(res.ok){
  log('Updated "'+(oldRoom||'Lab')+' / '+oldName+'" \u2192 "'+(newRoom||oldRoom||'Lab')+(newApp?' / '+newApp:'')+' / '+newName+'"');
  loadAlexa();
  return true;
 }
 else{
  log('Rename failed: '+(res.error||'bad name or already exists'));
  return false;
 }
}
async function refreshSignals(force){
 try{
  if(!force&&(editingSigKey||isTableInputFocused()))return;
  const d=await api('/api/v1/signals');
  allRooms=d.rooms||[];
  allAppliances=d.appliances||[];
  lastSignalsList=d.signals||[];
  syncRoomControls();
  renderSignals(force);
 }catch(e){}
}
function toggleCapture(){
 const st=document.getElementById('capState').innerText;
 if(st!=='capturing'){
  const cur=selectedApp?findApp(selectedRoom,selectedApp):null;
  if(!selectedRoom||!cur||!isAppReady(cur)){
   log('Select or add a configured appliance (frequency, baud rate, modulation) first.');
   return;
  }
 }
 api(st==='capturing'?'/api/v1/capture/cancel':'/api/v1/capture/start',{method:'POST'});
 setTimeout(refresh,300);
}
function cancelCapture(){api('/api/v1/capture/cancel',{method:'POST'});setTimeout(refresh,300);}
function saveCapture(){
 const n=document.getElementById('capName').value.trim();
 const rm=document.getElementById('capRoom').value||selectedRoom||'';
 const app=document.getElementById('capApp').value||selectedApp||'';
 if(!rm||!app){log('Select or add a Room and Appliance first before saving.');return;}
 if(!n){log('Enter a button name first.');return;}
 if(rm==='__add__'){promptAddRoom(document.getElementById('capRoom'));return;}
 if(app==='__add__'){openApplianceModal(false);return;}
 if(lastCapQuality&&lastCapQuality.frames.length>0&&lastCapQuality.bestCount<3){
  if(!confirm('Warning: only '+lastCapQuality.bestCount+' identical frame(s) found (want 3\u00d7 for reliable replay). Save "'+rm+' / '+n+'" anyway?'))return;
 }
 api('/api/v1/capture/save',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({name:n,room:rm,appliance:app})})
  .then(d=>{log(d.ok?'Saved "'+rm+(app?' / '+app:'')+' / '+n+'"':'Save failed: '+(d.error||''));if(d.ok){document.getElementById('capName').value='';refreshSignals();loadAlexa();}setTimeout(refresh,300);});
}
let insCurrent=null;
function syncInspectAppliances(forceApp){
 const rm=document.getElementById('insRoom').value||'Lab';
 const ia=document.getElementById('insApp');
 const prev=(forceApp!==undefined)?forceApp:ia.value;
 ia.innerHTML='';
 const none=document.createElement('option');none.value='';none.textContent='(No appliance)';ia.appendChild(none);
 const ra=appsInRoom(rm);
 ra.forEach(a=>{const o=document.createElement('option');o.value=a.name;o.textContent=a.name;ia.appendChild(o);});
 if(prev&&!ra.some(a=>a.name===prev)){const o=document.createElement('option');o.value=prev;o.textContent=prev;ia.appendChild(o);}
 ia.value=prev||'';
}
function inspectSig(name,room){
 const rm=room||'Lab';
 const s=lastSignalsList.find(x=>x.name===name&&(x.room||'Lab')===rm);
 if(!s)return;
 insCurrent=s;
 document.getElementById('insTitle').innerText=rm+(s.appliance?' / '+s.appliance:'')+' / '+s.name;
 const ir=document.getElementById('insRoom');
 ir.innerHTML='';
 allRooms.forEach(r=>{const o=document.createElement('option');o.value=r;o.textContent=r;ir.appendChild(o);});
 if(!allRooms.includes(rm)){const o=document.createElement('option');o.value=rm;o.textContent=rm;ir.appendChild(o);}
 ir.value=rm;
 syncInspectAppliances(s.appliance||'');
 document.getElementById('insName').value=s.name;
 document.getElementById('insHex').innerText=s.hex||'(empty)';
 const qa=analyzeSignalHex(s.hex||'');
 const metaEl=document.getElementById('insMeta');
 const fEl=document.getElementById('insFrames');
 if(qa.frames.length){
  const good=(qa.bestCount>=3);
  metaEl.innerText=s.len+' bytes \u00b7 repeats x'+s.repeats+' \u00b7 '
   +(good?('\u2713 '+qa.bestCount+'\u00d7 identical'):('\u26a0 only '+qa.bestCount+'\u00d7 identical (re-capture recommended)'));
  metaEl.style.color=good?'#22c55e':'#ef4444';
  metaEl.style.borderColor=good?'#15803d':'#b91c1c';
  fEl.style.display='';
  fEl.style.borderColor=good?'#15803d':'#b91c1c';
  fEl.innerHTML=qa.frames.map((f,idx)=>{
   const ok=(f.code===qa.bestCode&&qa.bestCount>=2);
   return '<div style="color:'+(ok?'#86efac':'#fca5a5')+'">Frame '+(idx+1)+' ('+f.bits+' bits): '+f.hex+' ['+f.code+']'+(ok?'':' \u26a0')+'</div>';
  }).join('');
 }
 else{
  metaEl.innerText=s.len+' bytes \u00b7 repeats x'+s.repeats;
  metaEl.style.color='#9fb3c8';
  metaEl.style.borderColor='#2a313c';
  fEl.style.display='none';
 }
 document.getElementById('sigModal').classList.add('open');
}
function closeInspect(){
 document.getElementById('sigModal').classList.remove('open');
 insCurrent=null;
}
function copyInspectHex(){
 if(!insCurrent||!insCurrent.hex)return;
 if(navigator.clipboard&&navigator.clipboard.writeText){
  navigator.clipboard.writeText(insCurrent.hex).then(()=>log('Copied hex for "'+insCurrent.name+'" to clipboard.'));
 }
 else{
  const ta=document.createElement('textarea');ta.value=insCurrent.hex;document.body.appendChild(ta);ta.select();document.execCommand('copy');document.body.removeChild(ta);
  log('Copied hex for "'+insCurrent.name+'" to clipboard.');
 }
}
function sendInspect(){
 if(!insCurrent)return;
 sendSig(insCurrent.name,insCurrent.room||'Lab');
}
async function saveInspectRename(){
 if(!insCurrent)return;
 const oldN=insCurrent.name;
 const oldR=insCurrent.room||'Lab';
 const oldA=insCurrent.appliance||'';
 const newN=document.getElementById('insName').value.trim();
 const newR=document.getElementById('insRoom').value||oldR;
 const newA=document.getElementById('insApp').value||'';
 if(!newN){log('Enter a button name.');return;}
 if(newN===oldN&&newR===oldR&&newA===oldA){log('No changes to save.');return;}
 const ok=await renameSig(oldN,oldR,newN,newR,newA);
 if(ok){
  insCurrent.name=newN;
  insCurrent.room=newR;
  insCurrent.appliance=newA;
  document.getElementById('insTitle').innerText=newR+(newA?' / '+newA:'')+' / '+newN;
  refreshSignals();
 }
}
document.addEventListener('keydown',e=>{if(e.key==='Escape'){closeInspect();closeApplianceModal();}});
function sendSig(name,room){
 api('/api/v1/send',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({name:name,room:room||'Lab'})})
  .then(d=>log(d.ok?'Sending "'+(room||'Lab')+' / '+name+'"…':'Send failed: '+(d.error||'')));
 setTimeout(refresh,1500);
}
function setRep(name,room,val){
 const r=parseInt(val)||1;
 api('/api/v1/signals/repeats',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({name:name,room:room||'Lab',repeats:r})})
  .then(d=>log(d.ok?'Set "'+(room||'Lab')+' / '+name+'" repeats to '+r:'Update failed: '+(d.error||'')));
}
function delSig(name,room){
 const rm=room||'Lab';
 if(!confirm('Delete "'+rm+' / '+name+'"?'))return;
 api('/api/v1/signals?name='+encodeURIComponent(name)+'&room='+encodeURIComponent(rm),{method:'DELETE'})
  .then(d=>{
   if(d.ok){
    lastSignalsList=lastSignalsList.filter(s=>!(s.name===name&&(s.room||'Lab')===rm));
    renderSignals(true);
    log('Deleted "'+rm+' / '+name+'"');
    refreshSignals(true);
    loadAlexa();
    setTimeout(refresh,300);
   }
   else{
    log('Delete failed');
   }
  });
}
function importSignal(){
 const n=document.getElementById('impName').value.trim(),
       rm=document.getElementById('impRoom').value||selectedRoom||'',
       app=document.getElementById('impApp').value||selectedApp||'',
       h=document.getElementById('impHex').value.trim(),
       r=parseInt(document.getElementById('impRep').value)||1;
 if(!rm){log('Add a room first before importing.');return;}
 if(!n||!h){log('Name and hex required.');return;}
 if(rm==='__add__'){promptAddRoom(document.getElementById('impRoom'));return;}
 if(app==='__add__'){openApplianceModal(false);return;}
 api('/api/v1/signals',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({name:n,room:rm,appliance:app,data:h,repeats:r})})
  .then(d=>{log(d.ok?'Imported "'+rm+(app?' / '+app:'')+' / '+n+'"':'Import failed: '+(d.error||''));if(d.ok){document.getElementById('impHex').value='';refreshSignals();}});
}
function sweepCont(a,b,s){
 amSweepStarted=true;
 amSweepArmed=true;
 amLastSweepPeak='';
 const ms=document.getElementById('amSweepMsg');
 if(ms){ms.style.color='#f59e0b';ms.textContent='Starting sweep '+a+'\u2013'+b+' MHz\u2026';}
 log('Continuous sweep '+a+'\u2013'+b+' MHz — hold a remote button until the peak locks. Auto-stops after 2 min.');
 api('/api/v1/sweepcont/start',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({start:a,end:b,step:s})})
  .then(d=>{if(!d.ok)log('Continuous sweep failed: '+(d.error||''));});
}
function sweepContStop(){
 amSweepStarted=false;
 api('/api/v1/sweepcont/stop',{method:'POST'})
  .then(d=>{if(!d.ok)log('Stop failed: '+(d.error||''));else log('Continuous sweep stopped.');});
}
function sweep(a,b,s){
 amSweepArmed=true;
 amLastSweepPeak='';
 const ms=document.getElementById('amSweepMsg');
 if(ms){ms.style.color='#f59e0b';ms.textContent='Sweeping '+a+'\u2013'+b+' MHz\u2026 press remote now';}
 log('Sweeping '+a+'\u2013'+b+' MHz (step '+s+' MHz + 0.01 MHz fine zoom)\u2026 press remote buttons now.');
 api('/api/v1/sweep',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({start:a,end:b,step:s})})
  .then(d=>{if(!d.ok)log('Sweep failed: '+(d.error||''));});
 setTimeout(refresh,2500);
}
function sweepFineZoom(){
 const f=parseFloat(document.getElementById('amFreq').value)||304.25;
 const bMin=(f>=387)?387.0:300.0;
 const bMax=(f>=387)?464.0:348.5;
 const a=Math.max(bMin,Math.round((f-1.0)*100)/100);
 const b=Math.min(bMax,Math.round((f+1.0)*100)/100);
 document.getElementById('swStart').value=a.toFixed(2);
 document.getElementById('swEnd').value=b.toFixed(2);
 document.getElementById('swStep').value='0.01';
 sweep(a,b,0.01);
}
function testRadio(){
 log('Testing CC1101…');
 api('/api/v1/radiotest',{method:'POST'})
  .then(d=>{if(!d.ok)log('Test failed: '+(d.error||''));});
 setTimeout(refresh,1200);
}
function modLabel(m){return m===1?'2-FSK':m===2?'GFSK':'OOK';}
async function refreshScan(){
 try{
  if(!isAppModalOpen()||!amScanArmed)return;
  const d=await api('/api/v1/ratescan/status');
  const ban=document.getElementById('scanBanner');
  const tbl=document.getElementById('scanTable');
  const rows=document.getElementById('scanRows');
  const bAll=document.getElementById('btnScanAll');
  const bCur=document.getElementById('btnScanCur');
  const bStop=document.getElementById('btnScanStop');
  if(d.state===0){
   ban.innerHTML='';tbl.style.display='none';
   bAll.disabled=false;bCur.disabled=false;bStop.style.display='none';
   return;
  }
  const running=(d.state===1);
  bAll.disabled=running;bCur.disabled=running;
  bStop.style.display=running?'':'none';
  const res=d.results||[];
  const bestR=(res.length>0&&d.best<res.length)?res[d.best]:null;
  if(running){
   let txt='<span class="badge" style="color:#f59e0b">Scanning '+d.done+'/'+d.total
    +' · '+modLabel(d.currentMod)+' @ '+d.currentKb.toFixed(1)+' kB · '
    +d.liveBytes+' B · '+d.liveRssi+' dBm (base '+d.liveBaseline+')</span>';
   if(bestR&&bestR.score>=50){
    txt+=' <span class="badge" style="color:#22c55e">Best so far: '+modLabel(bestR.mod)+' '+bestR.rate.toFixed(1)+' kB ('+bestR.score+')</span>';
   }
   ban.innerHTML=txt;
  }
  else if(bestR&&d.locked){
   ban.innerHTML='<span class="badge" style="color:#22c55e;border-color:#15803d">\u2713 LOCKED: '
    +modLabel(bestR.mod)+' @ '+bestR.rate.toFixed(4)+' kBaud · score '+bestR.score
    +(bestR.periodBits?' · '+bestR.periodBits+'-bit repeating frame':'')
    +(d.autoApplied?' — filled in below!':' — click Use to fill')+'</span>';
   if(isAppModalOpen()&&d.autoApplied){
    const lsig=bestR.mod+'|'+bestR.rate+'|'+bestR.score+'|'+d.done;
    if(lsig!==amLastScanLockedSig){
     amLastScanLockedSig=lsig;
     document.getElementById('amMod').value=String(bestR.mod);
     document.getElementById('amDrate').value=bestR.rate.toFixed(4).replace(/0+$/,'').replace(/\.$/,'');
     document.getElementById('amDev').value=(bestR.dev||25).toFixed(0);
     validateApplianceModal();
    }
   }
  }
  else{
   ban.innerHTML='<span class="badge" style="color:#f59e0b">Scan finished — no clear repeating signal locked'
    +(bestR?' (best score '+bestR.score+' at '+modLabel(bestR.mod)+' '+bestR.rate.toFixed(1)+' kB)':'')
    +'. Try holding the remote closer and pressing continuously.</span>';
  }
  tbl.style.display=res.length?'':'none';rows.innerHTML='';
  res.forEach((r,i)=>{
   const tr=document.createElement('tr');
   const isBest=(i===d.best&&r.score>=50);
   if(isBest)tr.style.background='#0f291e';
   const vLabel=(r.verdict==='LOCKED')?(isBest?'LOCKED':'valid'):r.verdict;
   const vColor=isBest?'#22c55e':vLabel==='valid'?'#93c5fd':r.verdict==='weak'?'#f59e0b':'#8a93a0';
   const vText=esc(vLabel)+(r.periodBits?' '+r.periodBits+'b':'');
   tr.innerHTML='<td>'+modLabel(r.mod)+'</td>'
    +'<td>'+r.rate.toFixed(1)+(isBest?' \u2605':'')+'</td>'
    +'<td style="font-weight:700;color:'+vColor+'">'+r.score+'</td>'
    +'<td style="color:'+vColor+'">'+vText+'</td>'
    +'<td>'+r.bytes+'</td>'
    +'<td>'+r.peak+'/'+r.baseline+'</td>'
    +'<td style="font-family:monospace;font-size:.82em">'+(r.hex||'\u2014')+'</td>'
    +'<td>'+(r.bytes>0?'<button class="gray" onclick="useCandidate('+r.mod+','+(r.dev||25)+','+r.rate+')">Use</button>':'')+'</td>';
   rows.appendChild(tr);
  });
 }catch(e){}
}
async function startScan(mode){
 const f=parseFloat(document.getElementById('amFreq').value);
 if(!isValidRfFreq(f)){
  alert('Enter or sweep a valid Frequency (300\u2013348.5 or 387\u2013464 MHz) in Step 2 before running Auto-detect.');
  return;
 }
 if(amSweepStarted){
  amSweepStarted=false;
  await api('/api/v1/sweepcont/stop',{method:'POST'}).catch(()=>{});
 }
 const m=parseInt(document.getElementById('amMod').value,10)||0;
 const dev=parseFloat(document.getElementById('amDev').value)||25;
 const dr=parseFloat(document.getElementById('amDrate').value)||9.6;
 const txp=parseInt(document.getElementById('amTxp').value,10);
 await api('/api/v1/settings',{method:'POST',headers:{'Content-Type':'application/json'},
  body:JSON.stringify({freq:f,drate:dr,mod:m,dev:dev,txPower:isNaN(txp)?10:txp})}).catch(()=>{});
 amLastScanLockedSig='';
 amScanArmed=true;
 const autoApply=document.getElementById('scanAutoApply').checked;
 api('/api/v1/ratescan/start',{method:'POST',headers:{'Content-Type':'application/json'},
  body:JSON.stringify({mode:mode||'all',autoApply:autoApply,dev:dev})})
  .then(d=>{log(d.ok?'Auto-detect scan running at '+f.toFixed(2)+' MHz — hold or press your remote button now!':'Scan failed: '+(d.error||''));});
 setTimeout(refreshScan,400);
}
function cancelScan(){
 api('/api/v1/ratescan/cancel',{method:'POST'})
  .then(d=>{log(d.ok?'Scan cancelled.':'Cancel failed');});
 setTimeout(refreshScan,300);
}
function useCandidate(modIdx,devKhz,kb){
 document.getElementById('amMod').value=String(modIdx);
 document.getElementById('amDrate').value=kb.toFixed(4).replace(/0+$/,'').replace(/\.$/,'');
 document.getElementById('amDev').value=(devKhz||25).toFixed(0);
 validateApplianceModal();
 const f=parseFloat(document.getElementById('amFreq').value)||304.25;
 const txp=parseInt(document.getElementById('amTxp').value,10);
 api('/api/v1/settings',{method:'POST',headers:{'Content-Type':'application/json'},
  body:JSON.stringify({freq:f,drate:kb,mod:modIdx,dev:devKhz||25,txPower:isNaN(txp)?10:txp})})
  .then(r=>{log(r.ok?'Selected '+modLabel(modIdx)+' @ '+kb.toFixed(4)+' kBaud — click Save Appliance when ready.':'Apply failed: '+(r.error||''));setTimeout(refresh,400);});
}
function sweepCustom(){
 sweep(parseFloat(document.getElementById('swStart').value),
       parseFloat(document.getElementById('swEnd').value),
       parseFloat(document.getElementById('swStep').value));
}
let currentFwVer='1.2.1';
let updAutoChecked=false;
let latestOtaUrl='';
let latestOtaTag='';
let latestOtaSize=0;
let ghOtaFastPoll=null;
let ghOtaLastState=0;
function compareSemver(a,b){
 const pa=String(a||'0').replace(/^[vV]/,'').split('.').map(x=>parseInt(x,10)||0);
 const pb=String(b||'0').replace(/^[vV]/,'').split('.').map(x=>parseInt(x,10)||0);
 const n=Math.max(pa.length,pb.length);
 for(let i=0;i<n;i++){
  const va=pa[i]||0,vb=pb[i]||0;
  if(va!==vb)return va>vb?1:-1;
 }
 return 0;
}
function updateGhOtaUi(g){
 const btn=document.getElementById('btnOta');
 const btnGh=document.getElementById('btnGhOta');
 const prog=document.getElementById('otaProg');
 const wrap=document.getElementById('otaBarWrap');
 const bar=document.getElementById('otaBar');
 if(!prog||!wrap||!bar)return;
 if(g.state===1){
  wrap.style.display='';
  bar.style.background='#22c55e';
  bar.style.width=(g.pct||0)+'%';
  prog.innerText=g.msg||('Downloading '+(g.pct||0)+'%');
  if(btn)btn.disabled=true;
  if(btnGh)btnGh.disabled=true;
 }
 else if(g.state===2){
  wrap.style.display='';
  bar.style.background='#22c55e';
  bar.style.width='100%';
  prog.innerText='Flashed! Rebooting\u2026';
  if(btn)btn.disabled=true;
  if(btnGh)btnGh.disabled=true;
  if(ghOtaLastState!==2){
   if(ghOtaFastPoll){clearInterval(ghOtaFastPoll);ghOtaFastPoll=null;}
   log('GitHub OTA flashed ('+Math.round((g.written||0)/1024)+' KB)! Rebooting — reloading in 7 s\u2026');
   setTimeout(()=>location.reload(),7000);
  }
 }
 else if(g.state===3){
  wrap.style.display='';
  bar.style.background='#ef4444';
  prog.innerText='Error: '+(g.msg||'OTA failed');
  if(btn)btn.disabled=false;
  if(btnGh)btnGh.disabled=false;
  if(ghOtaLastState!==3){
   if(ghOtaFastPoll){clearInterval(ghOtaFastPoll);ghOtaFastPoll=null;}
   log('GitHub OTA failed: '+(g.msg||'unknown error'));
  }
 }
 ghOtaLastState=g.state;
}
async function installGithubOta(){
 if(!latestOtaUrl)return;
 const kb=latestOtaSize?(' (~'+Math.round(latestOtaSize/1024)+' KB)'):'';
 if(!confirm('Download and flash Fantxtic '+latestOtaTag+kb+' directly from GitHub over HTTPS and reboot?'))return;
 const btnGh=document.getElementById('btnGhOta');
 const btn=document.getElementById('btnOta');
 const prog=document.getElementById('otaProg');
 const wrap=document.getElementById('otaBarWrap');
 const bar=document.getElementById('otaBar');
 if(btnGh)btnGh.disabled=true;
 if(btn)btn.disabled=true;
 wrap.style.display='';
 bar.style.background='#22c55e';
 bar.style.width='0%';
 prog.innerText='Starting GitHub download\u2026';
 ghOtaLastState=0;
 const res=await api('/api/v1/ota/github',{
  method:'POST',
  headers:{'Content-Type':'application/json'},
  body:JSON.stringify({url:latestOtaUrl})
 });
 if(res.ok){
  log('Downloading Fantxtic '+latestOtaTag+' directly from GitHub\u2026');
  if(ghOtaFastPoll)clearInterval(ghOtaFastPoll);
  ghOtaFastPoll=setInterval(refresh,500);
 }
 else{
  prog.innerText='Error: '+(res.error||'failed to start');
  if(btnGh)btnGh.disabled=false;
  if(btn)btn.disabled=false;
  log('GitHub OTA failed: '+(res.error||''));
 }
}
async function checkForUpdate(silent){
 const btn=document.getElementById('btnChkUpd');
 const st=document.getElementById('updStatus');
 const box=document.getElementById('updBox');
 if(!btn||!st||!box)return;
 btn.disabled=true;
 st.style.color='#8a93a0';
 st.innerText='Checking GitHub releases\u2026';
 try{
  const r=await fetch('https://api.github.com/repos/jordancrubin/Fantxtic/releases/latest');
  if(!r.ok)throw new Error('GitHub HTTP '+r.status);
  const rel=await r.json();
  const tag=rel.tag_name||rel.name||'';
  if(!tag)throw new Error('No release tag found');
  const cmp=compareSemver(tag,currentFwVer);
  const assets=Array.isArray(rel.assets)?rel.assets:[];
  const otaAsset=assets.find(a=>/ota\.bin$/i.test(a.name))
   ||assets.find(a=>/^firmware\.bin$/i.test(a.name))
   ||assets.find(a=>/\.bin$/i.test(a.name)&&!/merged/i.test(a.name));
  const relUrl=rel.html_url||'https://github.com/jordancrubin/Fantxtic/releases';
  const pubDate=rel.published_at?new Date(rel.published_at).toLocaleDateString():'';
  latestOtaUrl=otaAsset?(otaAsset.browser_download_url||''):'';
  latestOtaTag=tag;
  latestOtaSize=otaAsset?(otaAsset.size||0):0;
  if(cmp>0){
   st.style.color='#22c55e';
   st.innerText='\u2605 Update available: '+tag+' (installed: v'+currentFwVer+')';
   box.style.display='';
   box.style.borderColor='#15803d';
   box.innerHTML='<div><b style="color:#86efac">'+esc(rel.name||tag)+'</b>'
    +(pubDate?' <span style="color:#8a93a0">('+esc(pubDate)+')</span>':'')+'</div>'
    +'<div class="row" style="margin-top:8px">'
    +(otaAsset?'<button class="green" id="btnGhOta" onclick="installGithubOta()">Install '+esc(tag)+' from GitHub</button>':'')
    +(otaAsset?'<a href="'+esc(otaAsset.browser_download_url)+'" style="color:#93c5fd;text-decoration:underline;font-size:.92em">Download '+esc(otaAsset.name)+'</a>':'')
    +'<a href="'+esc(relUrl)+'" target="_blank" rel="noopener" style="color:#93c5fd;text-decoration:underline;font-size:.92em">Release notes</a>'
    +'</div>'
    +'<div style="margin-top:6px;color:#8a93a0;font-size:.9em">Click <b>Install from GitHub</b> to pull &amp; flash directly on the ESP32, or download the <code>.bin</code> and upload manually below.</div>';
   if(!silent)log('Update available on GitHub: '+tag+' (running v'+currentFwVer+').');
  }
  else if(cmp===0){
   st.style.color='#22c55e';
   st.innerHTML='\u2713 Up to date (v'+esc(currentFwVer)+' matches GitHub '+esc(tag)+') · <a href="'+esc(relUrl)+'" target="_blank" rel="noopener" style="color:#93c5fd">Release notes</a>';
   box.style.display='none';
   if(!silent)log('Firmware is up to date (v'+currentFwVer+').');
  }
  else{
   st.style.color='#93c5fd';
   st.innerHTML='Running v'+esc(currentFwVer)+' (ahead of latest GitHub release '+esc(tag)+') · <a href="'+esc(relUrl)+'" target="_blank" rel="noopener" style="color:#93c5fd">Releases</a>';
   box.style.display='none';
   if(!silent)log('Running v'+currentFwVer+' (ahead of GitHub '+tag+').');
  }
 }
 catch(e){
  st.style.color='#f59e0b';
  st.innerText='Could not check GitHub ('+(e.message||'offline')+')';
  box.style.display='none';
  if(!silent)log('Update check failed: '+(e.message||'offline'));
 }
 finally{
  btn.disabled=false;
 }
}
function uploadOta(){
 const fi=document.getElementById('otaFile');
 if(!fi.files||!fi.files.length){log('Choose a firmware.bin file first.');return;}
 const file=fi.files[0];
 if(!confirm('Flash "'+file.name+'" ('+Math.round(file.size/1024)+' KB) over Wi-Fi and reboot?'))return;
 const btn=document.getElementById('btnOta'),prog=document.getElementById('otaProg'),
       wrap=document.getElementById('otaBarWrap'),bar=document.getElementById('otaBar');
 btn.disabled=true;wrap.style.display='';bar.style.width='0%';prog.innerText='0%';
 const fd=new FormData();fd.append('firmware',file,file.name);
 const xhr=new XMLHttpRequest();
 xhr.open('POST','/api/v1/ota',true);
 xhr.upload.onprogress=e=>{
  if(e.lengthComputable){
   const pct=Math.round(e.loaded*100/e.total);
   bar.style.width=pct+'%';prog.innerText=pct+'%';
  }
 };
 xhr.onload=()=>{
  try{
   const r=JSON.parse(xhr.responseText);
   if(r.ok){
    bar.style.width='100%';prog.innerText='Rebooting…';
    log('OTA flashed ('+r.bytes+' bytes). Device rebooting — reloading in 6 s…');
    setTimeout(()=>location.reload(),6000);
   }
   else{
    prog.innerText='Failed';btn.disabled=false;
    log('OTA failed: '+(r.error||'unknown error'));
   }
  }catch(e){prog.innerText='Error';btn.disabled=false;log('OTA response error');}
 };
 xhr.onerror=()=>{prog.innerText='Network error';btn.disabled=false;log('OTA upload failed');};
 xhr.send(fd);
}
async function loadAlexa(){
 try{
  const a=await api('/api/v1/alexa');
  document.getElementById('alxEn').checked=!!a.enabled;
  const st=document.getElementById('alxState');
  if(!a.enabled){st.innerText='disabled';st.style.color='#8a93a0';}
  else if(a.ssdp){st.innerText='\u2713 ready (SSDP + Hue API)';st.style.color='#22c55e';}
  else{st.innerText='waiting for Wi-Fi';st.style.color='#f59e0b';}
  const devs=a.devices||[];
  const el=document.getElementById('alxDevs');
  if(!devs.length){el.innerText='No rooms with fan/light signals yet.';return;}
  el.innerHTML='<b>Voice devices ('+devs.length+'):</b> '+devs.map(d=>{
   const tag=d.type==='fan'?(d.speeds===6?' (On/Off · 6-speed)':' (On/Off · 3-speed)'):d.type==='light'?' (On/Off · Dim)':' (Button)';
   return '<span class="badge" style="margin:2px 4px 2px 0">'+esc(d.name)+tag+'</span>';
  }).join('');
 }catch(e){}
}
function saveAlexa(){
 const en=document.getElementById('alxEn').checked;
 api('/api/v1/alexa',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({enabled:en})})
  .then(r=>{log(r.ok?(en?'Local Alexa enabled — say "Alexa, discover devices"':'Local Alexa disabled'):'Alexa update failed');loadAlexa();});
}
async function loadMqtt(){
 try{
  const m=await api('/api/v1/mqtt');
  document.getElementById('mqEn').checked=!!m.enabled;
  document.getElementById('mqHost').value=m.host||'';
  document.getElementById('mqPort').value=m.port||1883;
  document.getElementById('mqUser').value=m.user||'';
  document.getElementById('mqPass').placeholder=m.hasPass?'(saved — leave blank to keep)':'(optional)';
  document.getElementById('mqBase').value=m.baseTopic||'fantxtic';
  document.getElementById('mqHa').value=m.haPrefix||'homeassistant';
 }catch(e){}
}
function saveMqtt(){
 const body={
  enabled:document.getElementById('mqEn').checked,
  host:document.getElementById('mqHost').value.trim(),
  port:parseInt(document.getElementById('mqPort').value)||1883,
  user:document.getElementById('mqUser').value.trim(),
  pass:document.getElementById('mqPass').value,
  baseTopic:document.getElementById('mqBase').value.trim()||'fantxtic',
  haPrefix:document.getElementById('mqHa').value.trim()||'homeassistant'
 };
 api('/api/v1/mqtt',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)})
  .then(r=>{
   if(r.ok){document.getElementById('mqPass').value='';log('MQTT settings saved — connecting…');loadMqtt();setTimeout(refresh,1500);}
   else log('MQTT save failed: '+(r.error||''));
  });
}
function republishMqtt(){
 api('/api/v1/mqtt/republish',{method:'POST'})
  .then(r=>log(r.ok?'Queued Home Assistant MQTT discovery republish.':'Failed: '+(r.error||'')));
}
async function loadPins(){
 try{
  const p=await api('/api/v1/pins');
  document.getElementById('pinSck').value=p.sck;
  document.getElementById('pinMiso').value=p.miso;
  document.getElementById('pinMosi').value=p.mosi;
  document.getElementById('pinCsn').value=p.csn;
  document.getElementById('pinGdo0').value=p.gdo0;
  document.getElementById('pinTft').checked=!!p.tft;
 }catch(e){}
}
function pinPreset(sck,miso,mosi,csn,gdo0,tft){
 document.getElementById('pinSck').value=sck;
 document.getElementById('pinMiso').value=miso;
 document.getElementById('pinMosi').value=mosi;
 document.getElementById('pinCsn').value=csn;
 document.getElementById('pinGdo0').value=gdo0;
 document.getElementById('pinTft').checked=tft;
 log('Preset loaded — click "Save Pins & Reboot" to apply.');
}
function savePins(){
 const body={
  sck:parseInt(document.getElementById('pinSck').value),
  miso:parseInt(document.getElementById('pinMiso').value),
  mosi:parseInt(document.getElementById('pinMosi').value),
  csn:parseInt(document.getElementById('pinCsn').value),
  gdo0:parseInt(document.getElementById('pinGdo0').value),
  tft:document.getElementById('pinTft').checked
 };
 if(!confirm('Save CC1101 GPIO pins (SCK='+body.sck+', MISO='+body.miso+', MOSI='+body.mosi+', CSN='+body.csn+', GDO0='+body.gdo0+') and reboot?'))return;
 api('/api/v1/pins',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body)})
  .then(r=>{
   if(r.ok){log('Pins saved! Device rebooting — reloading in 5 s…');setTimeout(()=>location.reload(),5000);}
   else log('Pin save failed: '+(r.error||'invalid pins'));
  });
}
async function loadAuth(){
 try{
  const a=await api('/api/v1/auth');
  const st=document.getElementById('authState');
  document.getElementById('authUser').value=a.user||'admin';
  if(a.enabled){st.innerText='\u2713 protected (user: '+(a.user||'admin')+')';st.style.color='#22c55e';}
  else{st.innerText='disabled (open LAN access)';st.style.color='#8a93a0';}
 }catch(e){}
}
function saveAuth(disable){
 const u=document.getElementById('authUser').value.trim()||'admin';
 const p1=document.getElementById('authPass').value;
 const p2=document.getElementById('authPass2').value;
 if(!disable){
  if(!p1){log('Enter a password first (or click Disable Password).');return;}
  if(p1!==p2){log('Passwords do not match.');return;}
 }
 if(disable&&!confirm('Disable web password protection?'))return;
 api('/api/v1/auth',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({user:u,pass:disable?'':p1})})
  .then(r=>{
   if(r.ok){
    document.getElementById('authPass').value='';
    document.getElementById('authPass2').value='';
    log(disable?'Web password disabled.':'Web password saved! Your browser will prompt for it on the next request.');
    loadAuth();
   }
   else log('Password update failed: '+(r.error||''));
  });
}
function factoryReset(){
 if(!confirm('Factory reset Fantxtic? This will erase ALL Wi-Fi settings, saved signals, rooms, MQTT/Alexa config, GPIO pins, and web password.'))return;
 if(!confirm('Are you sure? The device will reboot into the open Fantxtic-Setup Wi-Fi AP.'))return;
 api('/api/v1/factory-reset',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({confirm:true})})
  .then(r=>{
   if(r.ok)log('Factory reset started — device is wiping NVS and rebooting into Fantxtic-Setup AP.');
   else log('Factory reset failed: '+(r.error||''));
  });
}
function showTab(t){
 const isCfg=(t==='config');
 document.getElementById('tabCapture').style.display=isCfg?'none':'';
 document.getElementById('tabConfig').style.display=isCfg?'':'none';
 document.getElementById('navCap').className='nav-btn'+(isCfg?'':' active');
 document.getElementById('navCfg').className='nav-btn'+(isCfg?' active':'');
 if(location.hash!==(isCfg?'#config':'#capture'))history.replaceState(null,'',isCfg?'#config':'#capture');
 if(isCfg&&!updAutoChecked){
  updAutoChecked=true;
  checkForUpdate(true);
 }
}
showTab(location.hash==='#config'?'config':'capture');
refresh();refreshSignals();loadMqtt();loadAlexa();loadAuth();loadPins();
setInterval(refresh,1500);
setInterval(refreshSignals,5000);
setInterval(refreshScan,1000);
refreshScan();
</script></body></html>)rawliteral";
  AsyncWebServerResponse* res = req->beginResponse(
      200, "text/html; charset=utf-8",
      reinterpret_cast<const uint8_t*>(PAGE), sizeof(PAGE) - 1);
  req->send(res);
}

// ---------------------------------------------------------------------------
// Status
// ---------------------------------------------------------------------------
void WebUi::handleStatus(AsyncWebServerRequest* req) {
  RadioStatus st;
  readStatus(st);
  bool conn = WiFi.status() == WL_CONNECTED;

  DynamicJsonDocument doc(2048);
  JsonObject w = doc.createNestedObject("wifi");
  w["connected"] = conn;
  w["ssid"] = conn ? WiFi.SSID() : "";
  w["ip"] = conn ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
  w["rssi"] = conn ? WiFi.RSSI() : 0;
  w["apIp"] = WiFi.softAPIP().toString();
  JsonObject rf = doc.createNestedObject("rf");
  rf["freq"] = st.freqMhz;
  rf["drate"] = st.drateKb;
  rf["rssi"] = st.rssiDbm;
  rf["modulation"] = st.modulation;
  rf["deviationKhz"] = st.deviationKhz;
  rf["txPower"] = st.txPower;
  rf["sweepCont"] = st.sweepCont;
  JsonObject cap = doc.createNestedObject("capture");
  cap["state"] = captureStateStr(st.captureState);
  cap["bytes"] = st.capturedBytes;
  cap["overflows"] = st.capOverflows;
  cap["peakRssi"] = st.capPeakRssi;
  cap["gate"] = st.capGate;
  cap["repeats"] = st.capRepeatCount;
  cap["repeatPct"] = st.capRepeatPct;
  cap["periodBits"] = st.capPeriodBits;
  cap["trimOffset"] = st.capTrimOffset;
  cap["hex"] = st.capHex;
  cap["mdmcfg2"] = st.capMdmCfg2;
  cap["pktctrl0"] = st.capPktCtrl0;
  cap["marc"] = st.capMarc;
  cap["rxb"] = st.capRxb;
  cap["resets"] = st.capResets;
  JsonObject last = doc.createNestedObject("last");
  last["action"] = st.lastAction;
  last["ok"] = st.lastActionOk;
  JsonObject ota = doc.createNestedObject("ota");
  const esp_partition_t* runPart = esp_ota_get_running_partition();
  ota["version"] = FW_VERSION;
  ota["slot"] = runPart ? runPart->label : "unknown";
  ota["built"] = __DATE__ " " __TIME__;
  GithubOtaStatus gh;
  readGithubOta(gh);
  JsonObject gho = doc.createNestedObject("ghOta");
  gho["state"] = gh.state;
  gho["pct"] = gh.pct;
  gho["written"] = gh.written;
  gho["total"] = gh.total;
  gho["msg"] = gh.msg;
  JsonObject mq = doc.createNestedObject("mqtt");
  mq["enabled"] = st.mqttEnabled;
  mq["connected"] = st.mqttConnected;
  mq["state"] = st.mqttState;
  doc["signals"] = st.signalCount;
  doc["loopMs"] = st.loopMs;
  size_t nvsUsed = 0, nvsTotal = 0;
  if (SignalStore::nvsStats(nvsUsed, nvsTotal)) {
    JsonObject stor = doc.createNestedObject("storage");
    stor["used"] = nvsUsed;
    stor["total"] = nvsTotal;
    stor["maxSignals"] = SIG_MAX_COUNT;
  }

  String out;
  serializeJson(doc, out);
  req->send(200, "application/json", out);
}

// ---------------------------------------------------------------------------
// Rooms & Signals
// ---------------------------------------------------------------------------
static void appendJsonEscaped(String& out, const char* s) {
  for (const char* p = s; p && *p; p++) {
    if (*p == '"' || *p == '\\') out += '\\';
    out += *p;
  }
}

void WebUi::handleRoomsGet(AsyncWebServerRequest* req) {
  char rooms[SIG_MAX_ROOMS][SIG_MAX_ROOM + 1];
  int nr = store_->listRooms(rooms, SIG_MAX_ROOMS);
  String j = "{\"rooms\":[";
  for (int i = 0; i < nr; i++) {
    if (i > 0) j += ',';
    j += '"'; appendJsonEscaped(j, rooms[i]); j += '"';
  }
  j += "]}";
  req->send(200, "application/json", j);
}

void WebUi::handleRoomAdd(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(128);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {room}\"}");
    return;
  }
  const char* room = doc["room"] | "";
  if (!validName(room)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"bad room name (A-Z a-z 0-9 _- space, max 16)\"}");
    return;
  }
  if (!store_->addRoom(room)) {
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"room list full or invalid\"}");
    return;
  }
  char rooms[SIG_MAX_ROOMS][SIG_MAX_ROOM + 1];
  int nr = store_->listRooms(rooms, SIG_MAX_ROOMS);
  String j = "{\"ok\":true,\"rooms\":[";
  for (int i = 0; i < nr; i++) {
    if (i > 0) j += ',';
    j += '"'; appendJsonEscaped(j, rooms[i]); j += '"';
  }
  j += "]}";
  req->send(200, "application/json", j);
}

void WebUi::handleRoomDelete(AsyncWebServerRequest* req) {
  if (!req->hasParam("room")) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"missing ?room=\"}");
    return;
  }
  String room = req->getParam("room")->value();
  if (room.length() == 0) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"empty room\"}");
    return;
  }
  bool confirmed = req->hasParam("confirm") &&
                   req->getParam("confirm")->value() == "1";
  if (!confirmed) {
    // Refuse to cascade-delete a non-empty room without explicit confirm=1.
    std::unique_ptr<ApplianceInfo[]> apps(new ApplianceInfo[SIG_MAX_APPLIANCES]);
    int na = store_->listAppliances(apps.get(), SIG_MAX_APPLIANCES);
    bool hasData = false;
    for (int i = 0; i < na; i++) {
      if (strcmp(apps[i].room, room.c_str()) == 0) {
        hasData = true;
        break;
      }
    }
    if (!hasData) {
      std::unique_ptr<SignalInfo[]> sigs(new SignalInfo[SIG_MAX_COUNT]);
      int ns = store_->list(sigs.get(), SIG_MAX_COUNT);
      for (int i = 0; i < ns; i++) {
        if (strcmp(sigs[i].room, room.c_str()) == 0) {
          hasData = true;
          break;
        }
      }
    }
    if (hasData) {
      req->send(409, "application/json",
                "{\"ok\":false,\"error\":\"room has appliances or buttons — confirm delete\"}");
      return;
    }
  }
  if (!store_->removeRoom(room.c_str())) {
    req->send(404, "application/json",
              "{\"ok\":false,\"error\":\"room not found\"}");
    return;
  }
  {
    xSemaphoreTake(g_statusMutex, portMAX_DELAY);
    g_status.signalCount = store_->count();
    xSemaphoreGive(g_statusMutex);
  }
  enqueueCommand(CMD_MQTT_REPUBLISH);
  if (alexa_) alexa_->refreshDevices();

  char rooms[SIG_MAX_ROOMS][SIG_MAX_ROOM + 1];
  int nr = store_->listRooms(rooms, SIG_MAX_ROOMS);
  String j = "{\"ok\":true,\"rooms\":[";
  for (int i = 0; i < nr; i++) {
    if (i > 0) j += ',';
    j += '"'; appendJsonEscaped(j, rooms[i]); j += '"';
  }
  j += "]}";
  req->send(200, "application/json", j);
}

static bool validRfFreq(double f) {
  return (f >= 300.0 && f <= 348.5) || (f >= 387.0 && f <= 464.0);
}

static void appendAppliancesJson(String& out, const ApplianceInfo* apps, int n) {
  out += '[';
  for (int i = 0; i < n; i++) {
    if (i > 0) out += ',';
    int8_t txp = apps[i].txPowerSet ? apps[i].txPower : 10;
    out += "{\"name\":\"";  appendJsonEscaped(out, apps[i].name);
    out += "\",\"room\":\""; appendJsonEscaped(out, apps[i].room);
    out += "\",\"freq\":";   out += String(apps[i].freqMhz, 2);
    out += ",\"drate\":";    out += String(apps[i].drateKb, 4);
    out += ",\"mod\":";      out += String((unsigned)apps[i].mod);
    out += ",\"dev\":";      out += String(apps[i].devKhz, 1);
    out += ",\"txPower\":";  out += String((int)txp);
    out += '}';
  }
  out += ']';
}

void WebUi::handleAppliancesGet(AsyncWebServerRequest* req) {
  std::unique_ptr<ApplianceInfo[]> apps(new ApplianceInfo[SIG_MAX_APPLIANCES]);
  int na = store_->listAppliances(apps.get(), SIG_MAX_APPLIANCES);
  String j = "{\"appliances\":";
  appendAppliancesJson(j, apps.get(), na);
  j += '}';
  req->send(200, "application/json", j);
}

void WebUi::handleApplianceSave(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(256);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {room, name, freq?, drate?, mod?, dev?}\"}");
    return;
  }
  const char* room = doc["room"] | "";
  const char* name = doc["name"] | "";
  if (!validName(room) || !validApplianceName(name)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"bad room or appliance name (A-Z a-z 0-9 _- / & space, max 24)\"}");
    return;
  }
  if (store_->applianceExists(room, name)) {
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"an appliance with that name already exists in this room\"}");
    return;
  }

  RadioStatus st;
  readStatus(st);
  ApplianceInfo app = {};
  strncpy(app.room, room, SIG_MAX_ROOM);
  strncpy(app.name, name, SIG_MAX_APPLIANCE);
  app.freqMhz    = doc.containsKey("freq")    ? doc["freq"].as<double>() : st.freqMhz;
  app.drateKb    = doc.containsKey("drate")   ? doc["drate"].as<double>() : st.drateKb;
  app.mod        = doc.containsKey("mod")     ? (uint8_t)(doc["mod"].as<int>()) : st.modulation;
  app.devKhz     = doc.containsKey("dev")     ? doc["dev"].as<double>() : st.deviationKhz;
  app.txPower    = Cc1101Radio::snapTxPower(doc.containsKey("txPower") ? (int8_t)(doc["txPower"].as<int>()) : st.txPower);
  app.txPowerSet = 1;
  if (!validRfFreq(app.freqMhz) ||
      app.drateKb < RF_MIN_DRATE_KB || app.drateKb > RF_MAX_DRATE_KB ||
      app.mod > 2) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"valid frequency (300-348.5 or 387-464 MHz), baud rate (0.6-500 kB), and modulation required\"}");
    return;
  }
  if (app.devKhz < 1.5 || app.devKhz > 380.0) app.devKhz = 25.0;

  if (!store_->saveAppliance(app, false)) {
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"appliance already exists or store full\"}");
    return;
  }

  // Immediately tune CC1101 to the newly created appliance so it is capture-ready.
  Preferences prefs;
  if (prefs.begin("rf", false)) {
    prefs.putDouble("freq", app.freqMhz);
    prefs.putDouble("drate", app.drateKb);
    prefs.putUChar("mod", app.mod);
    prefs.putDouble("dev", app.devKhz);
    prefs.putChar("txp", app.txPower);
    prefs.end();
  }
  enqueueCommand(CMD_APPLY_SETTINGS);

  std::unique_ptr<ApplianceInfo[]> apps(new ApplianceInfo[SIG_MAX_APPLIANCES]);
  int na = store_->listAppliances(apps.get(), SIG_MAX_APPLIANCES);
  String j = "{\"ok\":true,\"appliances\":";
  appendAppliancesJson(j, apps.get(), na);
  j += '}';
  req->send(200, "application/json", j);
}

void WebUi::handleApplianceSelect(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(192);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {room, name}\"}");
    return;
  }
  const char* room = doc["room"] | SIG_DEFAULT_ROOM;
  const char* name = doc["name"] | "";
  ApplianceInfo app;
  if (!store_->getAppliance(room, name, app)) {
    req->send(404, "application/json",
              "{\"ok\":false,\"error\":\"appliance not found\"}");
    return;
  }
  int8_t txp = Cc1101Radio::snapTxPower(app.txPowerSet ? app.txPower : 10);
  Preferences prefs;
  if (prefs.begin("rf", false)) {
    prefs.putDouble("freq", app.freqMhz);
    prefs.putDouble("drate", app.drateKb);
    prefs.putUChar("mod", app.mod);
    prefs.putDouble("dev", app.devKhz);
    prefs.putChar("txp", txp);
    prefs.end();
  }
  if (!enqueueCommand(CMD_APPLY_SETTINGS)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  String j = "{\"ok\":true,\"appliance\":{\"name\":\"";
  appendJsonEscaped(j, app.name);
  j += "\",\"room\":\"";  appendJsonEscaped(j, app.room);
  j += "\",\"freq\":";    j += String(app.freqMhz, 2);
  j += ",\"drate\":";     j += String(app.drateKb, 4);
  j += ",\"mod\":";       j += String((unsigned)app.mod);
  j += ",\"dev\":";       j += String(app.devKhz, 1);
  j += ",\"txPower\":";   j += String((int)txp);
  j += "}}";
  req->send(200, "application/json", j);
}

void WebUi::handleApplianceUpdate(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(320);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {room, name, newName, freq, drate, mod, dev, txPower}\"}");
    return;
  }
  const char* room    = doc["room"] | "";
  const char* oldName = doc["name"] | "";
  const char* newName = doc["newName"] | oldName;
  if (!validName(room) || !oldName[0] || !validApplianceName(newName)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"bad room or appliance name (A-Z a-z 0-9 _- / & space, max 24)\"}");
    return;
  }
  ApplianceInfo cur;
  if (!store_->getAppliance(room, oldName, cur)) {
    req->send(404, "application/json",
              "{\"ok\":false,\"error\":\"appliance not found\"}");
    return;
  }
  ApplianceInfo upd = {};
  strncpy(upd.room, room, SIG_MAX_ROOM);
  strncpy(upd.name, newName, SIG_MAX_APPLIANCE);
  upd.freqMhz    = doc.containsKey("freq")    ? doc["freq"].as<double>() : cur.freqMhz;
  upd.drateKb    = doc.containsKey("drate")   ? doc["drate"].as<double>() : cur.drateKb;
  upd.mod        = doc.containsKey("mod")     ? (uint8_t)(doc["mod"].as<int>()) : cur.mod;
  upd.devKhz     = doc.containsKey("dev")     ? doc["dev"].as<double>() : cur.devKhz;
  upd.txPower    = Cc1101Radio::snapTxPower(doc.containsKey("txPower") ? (int8_t)(doc["txPower"].as<int>()) : (cur.txPowerSet ? cur.txPower : 10));
  upd.txPowerSet = 1;
  if (!validRfFreq(upd.freqMhz) ||
      upd.drateKb < RF_MIN_DRATE_KB || upd.drateKb > RF_MAX_DRATE_KB ||
      upd.mod > 2) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"valid frequency (300-348.5 or 387-464 MHz), baud rate (0.6-500 kB), and modulation required\"}");
    return;
  }
  if (upd.devKhz < 1.5 || upd.devKhz > 380.0) upd.devKhz = 25.0;

  if (!store_->updateAppliance(room, oldName, upd)) {
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"appliance not found or new name already exists in this room\"}");
    return;
  }

  Preferences prefs;
  if (prefs.begin("rf", false)) {
    prefs.putDouble("freq", upd.freqMhz);
    prefs.putDouble("drate", upd.drateKb);
    prefs.putUChar("mod", upd.mod);
    prefs.putDouble("dev", upd.devKhz);
    prefs.putChar("txp", upd.txPower);
    prefs.end();
  }
  enqueueCommand(CMD_APPLY_SETTINGS);

  std::unique_ptr<ApplianceInfo[]> apps(new ApplianceInfo[SIG_MAX_APPLIANCES]);
  int na = store_->listAppliances(apps.get(), SIG_MAX_APPLIANCES);
  String j = "{\"ok\":true,\"appliances\":";
  appendAppliancesJson(j, apps.get(), na);
  j += '}';
  req->send(200, "application/json", j);
}

void WebUi::handleApplianceRename(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(256);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {room, name, newName}\"}");
    return;
  }
  const char* room = doc["room"] | "";
  const char* name = doc["name"] | "";
  const char* newName = doc["newName"] | "";
  if (!validName(room) || !name[0] || !validApplianceName(newName)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"bad room or appliance name (A-Z a-z 0-9 _- / & space, max 24)\"}");
    return;
  }
  if (!store_->renameAppliance(room, name, newName)) {
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"appliance not found or new name already exists in this room\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true}");
}

void WebUi::handleApplianceDelete(AsyncWebServerRequest* req) {
  if (!req->hasParam("name") || !req->hasParam("room")) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"missing ?room= or ?name=\"}");
    return;
  }
  String name = req->getParam("name")->value();
  String room = req->getParam("room")->value();
  if (name.length() == 0 || room.length() == 0) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"empty room or name\"}");
    return;
  }
  bool confirmed = req->hasParam("confirm") &&
                   req->getParam("confirm")->value() == "1";
  if (!confirmed && store_->countApplianceSignals(room.c_str(), name.c_str()) > 0) {
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"appliance has saved buttons — confirm delete\"}");
    return;
  }
  if (!store_->removeAppliance(room.c_str(), name.c_str(), true)) {
    req->send(404, "application/json",
              "{\"ok\":false,\"error\":\"appliance not found\"}");
    return;
  }
  {
    xSemaphoreTake(g_statusMutex, portMAX_DELAY);
    g_status.signalCount = store_->count();
    xSemaphoreGive(g_statusMutex);
  }
  enqueueCommand(CMD_MQTT_REPUBLISH);
  if (alexa_) alexa_->refreshDevices();
  req->send(200, "application/json", "{\"ok\":true}");
}

void WebUi::handleSignalsGet(AsyncWebServerRequest* req) {
  char rooms[SIG_MAX_ROOMS][SIG_MAX_ROOM + 1];
  int nr = store_->listRooms(rooms, SIG_MAX_ROOMS);

  std::unique_ptr<ApplianceInfo[]> apps(new ApplianceInfo[SIG_MAX_APPLIANCES]);
  int na = store_->listAppliances(apps.get(), SIG_MAX_APPLIANCES);

  std::unique_ptr<SignalInfo[]> infos(new SignalInfo[SIG_MAX_COUNT]);
  int n = store_->list(infos.get(), SIG_MAX_COUNT);

  String j;
  j.reserve(384 + na * 96 + n * 300);
  j += "{\"rooms\":[";
  for (int i = 0; i < nr; i++) {
    if (i > 0) j += ',';
    j += '"'; appendJsonEscaped(j, rooms[i]); j += '"';
  }
  j += "],\"appliances\":";
  appendAppliancesJson(j, apps.get(), na);
  j += ",\"signals\":[";
  uint8_t data[RF_MAX_PACKET_LEN];
  char hexBuf[RF_MAX_PACKET_LEN * 2 + 1];
  for (int i = 0; i < n; i++) {
    if (i > 0) j += ',';
    size_t len = 0;
    uint8_t reps = infos[i].repeats;
    hexBuf[0] = 0;
    if (store_->get(infos[i].name, data, sizeof(data), len, reps,
                    infos[i].room)) {
      char* hp = hexBuf;
      for (size_t b = 0; b < len && b < RF_MAX_PACKET_LEN; b++) {
        hp += sprintf(hp, "%02X", data[b]);
      }
      *hp = 0;
    }
    j += "{\"name\":\"";        appendJsonEscaped(j, infos[i].name);
    j += "\",\"room\":\"";      appendJsonEscaped(j, infos[i].room);
    j += "\",\"appliance\":\""; appendJsonEscaped(j, infos[i].appliance);
    j += "\",\"len\":";         j += String((unsigned)infos[i].len);
    j += ",\"repeats\":";       j += String((unsigned)infos[i].repeats);
    j += ",\"hex\":\"";         j += hexBuf;
    j += "\"}";
  }
  j += "]}";
  req->send(200, "application/json", j);
}

void WebUi::handleSignalImport(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(1024);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {name, room?, appliance?, data, repeats}\"}");
    return;
  }
  const char* name = doc["name"] | "";
  const char* room = doc["room"] | SIG_DEFAULT_ROOM;
  const char* app  = doc["appliance"] | "";
  const char* hex = doc["data"] | "";
  uint8_t repeats = doc["repeats"] | RF_DEFAULT_REPEATS;

  if (!validName(name) || !validName(room) ||
      (app[0] && !validApplianceName(app))) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"bad name, room, or appliance\"}");
    return;
  }
  uint8_t data[RF_MAX_PACKET_LEN];
  size_t len;
  if (!hexToBytes(hex, data, sizeof(data), len)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"bad hex data\"}");
    return;
  }
  if (!store_->save(name, data, len, repeats, room, app)) {
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"store full or write failed\"}");
    return;
  }
  {
    xSemaphoreTake(g_statusMutex, portMAX_DELAY);
    g_status.signalCount = store_->count();
    xSemaphoreGive(g_statusMutex);
  }
  enqueueCommand(CMD_MQTT_REPUBLISH);
  if (alexa_) alexa_->refreshDevices();
  req->send(200, "application/json", "{\"ok\":true}");
}

void WebUi::handleSignalRepeats(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(192);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {name, room?, repeats}\"}");
    return;
  }
  const char* name = doc["name"] | "";
  const char* room = doc["room"] | SIG_DEFAULT_ROOM;
  uint8_t repeats = doc["repeats"] | 1;
  if (!validName(name) || !validName(room) || repeats == 0 ||
      repeats > SIG_MAX_REPEATS) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"bad name, room, or repeats (1-50)\"}");
    return;
  }
  if (!store_->setRepeats(name, repeats, room)) {
    req->send(404, "application/json",
              "{\"ok\":false,\"error\":\"not found\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true}");
}

void WebUi::handleSignalRename(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(320);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {name, room?, newName, newRoom?, newAppliance?}\"}");
    return;
  }
  const char* oldName = doc["name"] | "";
  const char* oldRoom = doc["room"] | SIG_DEFAULT_ROOM;
  const char* newName = doc["newName"] | "";
  const char* newRoom = doc["newRoom"] | oldRoom;
  bool hasApp = doc.containsKey("newAppliance");
  const char* newApp = hasApp ? (doc["newAppliance"] | "") : nullptr;
  if (!validName(oldName) || !validName(oldRoom) ||
      !validName(newName) || !validName(newRoom) ||
      (newApp && newApp[0] && !validApplianceName(newApp))) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"bad name, room, or appliance\"}");
    return;
  }
  if (!store_->exists(oldName, oldRoom)) {
    req->send(404, "application/json",
              "{\"ok\":false,\"error\":\"signal not found\"}");
    return;
  }
  bool sameTarget = (strcmp(oldName, newName) == 0 && strcmp(oldRoom, newRoom) == 0);
  if (!sameTarget && store_->exists(newName, newRoom)) {
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"a signal with that name already exists in that room\"}");
    return;
  }
  if (!store_->rename(oldName, oldRoom, newName, newRoom, newApp)) {
    req->send(500, "application/json",
              "{\"ok\":false,\"error\":\"rename failed\"}");
    return;
  }
  enqueueCommand(CMD_MQTT_REPUBLISH);
  if (alexa_) alexa_->refreshDevices();
  req->send(200, "application/json", "{\"ok\":true}");
}

void WebUi::handleSignalDelete(AsyncWebServerRequest* req) {
  if (!req->hasParam("name") || !req->hasParam("room")) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"missing ?room= or ?name=\"}");
    return;
  }
  String name = req->getParam("name")->value();
  String room = req->getParam("room")->value();
  if (name.length() == 0 || room.length() == 0) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"empty room or name\"}");
    return;
  }
  if (!store_->remove(name.c_str(), room.c_str())) {
    req->send(404, "application/json",
              "{\"ok\":false,\"error\":\"not found\"}");
    return;
  }
  {
    xSemaphoreTake(g_statusMutex, portMAX_DELAY);
    g_status.signalCount = store_->count();
    xSemaphoreGive(g_statusMutex);
  }
  enqueueCommand(CMD_MQTT_REPUBLISH);
  if (alexa_) alexa_->refreshDevices();
  req->send(200, "application/json", "{\"ok\":true}");
}

// ---------------------------------------------------------------------------
// Send
// ---------------------------------------------------------------------------
void WebUi::handleSend(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(192);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {name, room?, repeats?}\"}");
    return;
  }
  const char* name = doc["name"] | "";
  const char* room = doc["room"] | SIG_DEFAULT_ROOM;
  if (!validName(name) || !validName(room)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"bad name or room\"}");
    return;
  }
  uint8_t repeats = doc["repeats"] | 0;  // 0 => use stored repeats
  if (!enqueueCommand(CMD_SEND, name, repeats, 0, 0, 0, 0, 0, room)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

// ---------------------------------------------------------------------------
// Capture
// ---------------------------------------------------------------------------
void WebUi::handleCaptureStart(AsyncWebServerRequest* req) {
  RadioStatus st;
  readStatus(st);
  if (st.captureState == 1) {
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"already capturing\"}");
    return;
  }
  if (!enqueueCommand(CMD_CAPTURE_START)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

void WebUi::handleCaptureCancel(AsyncWebServerRequest* req) {
  if (!enqueueCommand(CMD_CAPTURE_CANCEL)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

void WebUi::handleCaptureSave(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(256);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {name, room?, appliance?}\"}");
    return;
  }
  const char* name = doc["name"] | "";
  const char* room = doc["room"] | SIG_DEFAULT_ROOM;
  const char* app  = doc["appliance"] | "";
  if (!validName(name) || !validName(room) ||
      (app[0] && !validApplianceName(app))) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"bad name, room, or appliance\"}");
    return;
  }
  RadioStatus st;
  readStatus(st);
  if (st.captureState != 2) {  // COMPLETE
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"no completed capture to save\"}");
    return;
  }
  if (!enqueueCommand(CMD_CAPTURE_SAVE, name, 0, 0, 0, 0, 0, 0, room, app)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

void WebUi::handleCaptureStatus(AsyncWebServerRequest* req) {
  RadioStatus st;
  readStatus(st);
  DynamicJsonDocument doc(96);
  doc["state"] = captureStateStr(st.captureState);
  doc["bytes"] = st.capturedBytes;
  String out;
  serializeJson(doc, out);
  req->send(200, "application/json", out);
}

// ---------------------------------------------------------------------------
// RF settings (NVS namespace "rf"; loop applies them via CMD_APPLY_SETTINGS)
// ---------------------------------------------------------------------------
void WebUi::handleSettingsGet(AsyncWebServerRequest* req) {
  Preferences prefs;
  double f = RF_DEFAULT_FREQ_MHZ, d = RF_DEFAULT_DRATE_KB, dev = 25.0;
  uint8_t mod = 0;
  int8_t txp = 10;
  if (prefs.begin("rf", true)) {
    f = prefs.getDouble("freq", f);
    d = prefs.getDouble("drate", d);
    mod = prefs.getUChar("mod", mod);
    dev = prefs.getDouble("dev", dev);
    txp = prefs.getChar("txp", txp);
    prefs.end();
  }
  DynamicJsonDocument doc(192);
  doc["freq"] = f;
  doc["drate"] = d;
  doc["mod"] = mod;
  doc["dev"] = dev;
  doc["txPower"] = Cc1101Radio::snapTxPower(txp);
  String out;
  serializeJson(doc, out);
  req->send(200, "application/json", out);
}

void WebUi::handleSettingsSet(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(192);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {freq, drate, mod?, dev?}\"}");
    return;
  }
  double f = doc["freq"] | RF_DEFAULT_FREQ_MHZ;
  double d = doc["drate"] | RF_DEFAULT_DRATE_KB;
  if (f < RF_MIN_FREQ_MHZ || f > RF_MAX_FREQ_MHZ ||
      d < RF_MIN_DRATE_KB || d > RF_MAX_DRATE_KB) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"freq must be 300-348.5 or 387-464 MHz, drate 0.6-500 kBaud\"}");
    return;
  }
  Preferences prefs;
  if (!prefs.begin("rf", false)) {
    req->send(500, "application/json",
              "{\"ok\":false,\"error\":\"NVS write failed\"}");
    return;
  }
  prefs.putDouble("freq", f);
  prefs.putDouble("drate", d);
  if (doc.containsKey("mod")) {
    uint8_t mod = 0;
    if (doc["mod"].is<const char*>()) {
      const char* m = doc["mod"];
      if (strcmp(m, "2fsk") == 0 || strcmp(m, "fsk") == 0) mod = 1;
      else if (strcmp(m, "gfsk") == 0) mod = 2;
    }
    else {
      int mi = doc["mod"] | 0;
      mod = (mi >= 0 && mi <= 2) ? (uint8_t)mi : 0;
    }
    prefs.putUChar("mod", mod);
  }
  if (doc.containsKey("dev")) {
    double dev = doc["dev"] | 25.0;
    if (dev >= 1.5 && dev <= 380.0) prefs.putDouble("dev", dev);
  }
  if (doc.containsKey("txPower")) {
    int8_t txp = Cc1101Radio::snapTxPower((int8_t)(doc["txPower"].as<int>()));
    prefs.putChar("txp", txp);
  }
  prefs.end();

  if (!enqueueCommand(CMD_APPLY_SETTINGS)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

void WebUi::handleModulationSet(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(96);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {mod, dev}\"}");
    return;
  }
  const char* m = doc["mod"] | "ook";
  uint8_t mod = 0;
  if (strcmp(m, "2fsk") == 0 || strcmp(m, "fsk") == 0) mod = 1;
  else if (strcmp(m, "gfsk") == 0) mod = 2;
  else if (strcmp(m, "ook") != 0 && strcmp(m, "ask") != 0) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"mod must be ook, 2fsk, or gfsk\"}");
    return;
  }
  double dev = doc["dev"] | 25.0;
  if (dev < 1.5 || dev > 380.0) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"dev must be 1.5-380 kHz\"}");
    return;
  }
  if (!enqueueCommand(CMD_SET_MODULATION, "", 0, 0, 0, 0, mod, dev)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

void WebUi::handleSweep(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(128);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {start, end, step}\"}");
    return;
  }
  double start = doc["start"] | 0.0;
  double end = doc["end"] | 0.0;
  double step = doc["step"] | 0.0;
  bool inBand = (start >= 300 && end <= 348.5) || (start >= 387 && end <= 464);
  if (!inBand || start >= end || step <= 0 || (end - start) / step > 240) {
    req->send(
        400, "application/json",
        "{\"ok\":false,\"error\":\"need 300-348.5 or 387-464 MHz, start<end, step>0, max 240 bins\"}");
    return;
  }
  if (!enqueueCommand(CMD_SWEEP, "", 0, start, end, step)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

void WebUi::handleSweepContStart(AsyncWebServerRequest* req) {
  double start = 300.0, end = 320.0, step = 0.25;
  if (bodyLen_ > 0) {
    DynamicJsonDocument doc(128);
    if (deserializeJson(doc, bodyBuf_)) {
      req->send(400, "application/json",
                "{\"ok\":false,\"error\":\"bad JSON\"}");
      return;
    }
    start = doc["start"] | 300.0;
    end = doc["end"] | 320.0;
    step = doc["step"] | 0.25;
  }
  // A range straddling the 348.5-387 tuning gap means "all bands": the
  // loop alternates passes over 300-348.5 and 387-464.
  bool straddle = start < 387.0 && end > 348.5;
  bool inRange = start >= 300 && end <= 464 && start < end && step > 0;
  bool tooManyBins = !straddle && (end - start) / step > 240;
  if (!inRange || tooManyBins) {
    req->send(
        400, "application/json",
        "{\"ok\":false,\"error\":\"need 300-464 MHz (straddling 348.5-387 = all bands), start<end, step>0, max 240 bins per band\"}");
    return;
  }
  if (!enqueueCommand(CMD_SWEEP_CONT, "", 0, start, end, step)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

void WebUi::handleSweepContStop(AsyncWebServerRequest* req) {
  if (!enqueueCommand(CMD_SWEEP_CONT_STOP)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

void WebUi::handleRadioTest(AsyncWebServerRequest* req) {
  if (!enqueueCommand(CMD_RADIO_TEST)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

// ---------------------------------------------------------------------------
// RF debug dump: POST queues the sample (loop task, ~0.5 s), GET returns the
// last dump as JSON.
// ---------------------------------------------------------------------------
void WebUi::handleRfDebugPost(AsyncWebServerRequest* req) {
  if (!enqueueCommand(CMD_RFDEBUG)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

static String hexSeq(const uint8_t* p, size_t n) {
  String s;
  char b[4];
  for (size_t i = 0; i < n; i++) {
    snprintf(b, sizeof(b), "%02X", p[i]);
    if (i) s += ' ';
    s += b;
  }
  return s;
}

void WebUi::handleRfDebugGet(AsyncWebServerRequest* req) {
  Cc1101Radio::RfDebug d;
  xSemaphoreTake(g_statusMutex, portMAX_DELAY);
  d = g_rfDebug;
  xSemaphoreGive(g_statusMutex);
  String rxb, rssi;
  for (int i = 0; i < 12; i++) {
    char b[8];
    snprintf(b, sizeof(b), "%02X", d.rxbSeries[i]);
    if (i) rxb += ' ';
    rxb += b;
    snprintf(b, sizeof(b), "%d", (int)d.rssiSeries[i]);
    if (i) rssi += ' ';
    rssi += b;
  }
  char part[8], ver[8], marc[8];
  snprintf(part, sizeof(part), "%02X", d.partnum);
  snprintf(ver, sizeof(ver), "%02X", d.version);
  snprintf(marc, sizeof(marc), "%02X", d.marc);
  String j;
  j += "{\"ok\":"; j += d.valid ? "true" : "false";
  j += ",\"valid\":"; j += d.valid ? "true" : "false";
  j += ",\"atMs\":"; j += String((unsigned long)d.atMs);
  j += ",\"partnum\":\"0x"; j += part; j += "\"";
  j += ",\"version\":\"0x"; j += ver; j += "\"";
  j += ",\"marc\":\"0x"; j += marc; j += "\"";
  j += ",\"pktlen\":\""; j += hexSeq(&d.pktlen, 1);
  j += "\",\"pktctrl0\":\""; j += hexSeq(&d.pktctrl0, 1);
  j += "\",\"pktctrl1\":\""; j += hexSeq(&d.pktctrl1, 1);
  j += "\",\"mdmcfg1\":\""; j += hexSeq(&d.mdmcfg1, 1);
  j += "\",\"mdmcfg2\":\""; j += hexSeq(&d.mdmcfg2, 1);
  j += "\",\"mdmcfg3\":\""; j += hexSeq(&d.mdmcfg3, 1);
  j += "\",\"mdmcfg4\":\""; j += hexSeq(&d.mdmcfg4, 1);
  j += "\",\"deviatn\":\""; j += hexSeq(&d.deviatn, 1);
  j += "\",\"agcctrl0\":\""; j += hexSeq(&d.agcctrl0, 1);
  j += "\",\"agcctrl1\":\""; j += hexSeq(&d.agcctrl1, 1);
  j += "\",\"agcctrl2\":\""; j += hexSeq(&d.agcctrl2, 1);
  j += "\",\"mcsm0\":\""; j += hexSeq(&d.mcsm0, 1);
  j += "\",\"mcsm1\":\""; j += hexSeq(&d.mcsm1, 1);
  j += "\",\"mcsm2\":\""; j += hexSeq(&d.mcsm2, 1);
  j += "\",\"freq\":["; j += String(d.freq2); j += ',';
  j += String(d.freq1); j += ','; j += String(d.freq0);
  j += "],\"fsctrl1\":"; j += String(d.fsctrl1);
  j += ",\"fsctrl0\":"; j += String(d.fsctrl0);
  j += ",\"freqest\":"; j += String((int)d.freqest);
  j += ",\"lqi\":\""; j += hexSeq(&d.lqi, 1);
  j += "\",\"pktstatus\":\""; j += hexSeq(&d.pktstatus, 1);
  j += "\",\"iocfg0\":\""; j += hexSeq(&d.iocfg0, 1);
  j += "\",\"patable0\":\""; j += hexSeq(&d.patable0, 1);
  j += "\",\"rxbSeries\":\""; j += rxb;
  j += "\",\"rssiSeries\":\""; j += rssi;
  j += "\",\"fifoN\":"; j += String(d.fifoN);
  j += ",\"fifo\":\""; j += hexSeq(d.fifoFirst, d.fifoN);
  j += "\"}";
  req->send(200, "application/json", j);
}

// ---------------------------------------------------------------------------
// Raw RX accumulation test: POST queues a 5 s ungated window (loop task),
// GET returns the last result. A healthy CC1101 in OOK marquee mode fills
// the FIFO with noise bytes; maxRxb==0 while RSSI jumps on keypress means
// the demodulator is dead.
// ---------------------------------------------------------------------------
void WebUi::handleRxRawPost(AsyncWebServerRequest* req) {
  RadioStatus st;
  readStatus(st);
  if (st.captureState == 1) {
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"stop the capture first\"}");
    return;
  }
  if (st.sweepCont) {
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"stop the continuous sweep first\"}");
    return;
  }
  if (!enqueueCommand(CMD_RXRAW)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json",
            "{\"ok\":true,\"queued\":true,\"windowMs\":5000,"
            "\"note\":\"press the remote (close range) during the 5 s window\"}");
}

void WebUi::handleRxRawGet(AsyncWebServerRequest* req) {
  Cc1101Radio::RawRx d;
  xSemaphoreTake(g_statusMutex, portMAX_DELAY);
  d = g_rawRx;
  xSemaphoreGive(g_statusMutex);
  char b[8];
  String j;
  j += "{\"ok\":"; j += d.valid ? "true" : "false";
  j += ",\"atMs\":"; j += String((unsigned long)d.atMs);
  j += ",\"windowMs\":"; j += String((unsigned long)d.durationMs);
  j += ",\"samples\":"; j += String(d.samples);
  j += ",\"maxRxb\":"; j += String(d.maxRxb);
  j += ",\"nonzeroSamples\":"; j += String(d.nonzeroSamples);
  j += ",\"rssiMin\":"; j += String((int)d.rssiMin);
  j += ",\"rssiMax\":"; j += String((int)d.rssiMax);
  j += ",\"marc\":\"0x"; snprintf(b, sizeof(b), "%02X", d.marc); j += b; j += "\"";
  j += ",\"mdmcfg2\":\"0x"; snprintf(b, sizeof(b), "%02X", d.mdmcfg2); j += b; j += "\"";
  j += ",\"pktctrl0\":\"0x"; snprintf(b, sizeof(b), "%02X", d.pktctrl0); j += b; j += "\"";
  j += ",\"rxbSeries\":\"";
  for (int i = 0; i < 16; i++) {
    snprintf(b, sizeof(b), "%02X", d.rxbSeries[i]);
    if (i) j += ' ';
    j += b;
  }
  j += "\",\"rssiSeries\":\"";
  for (int i = 0; i < 16; i++) {
    snprintf(b, sizeof(b), "%d", (int)d.rssiSeries[i]);
    if (i) j += ' ';
    j += b;
  }
  j += "\"}";
  req->send(200, "application/json", j);
}

// ---------------------------------------------------------------------------
// Auto-detect (Modulation x Data-rate) scan
// ---------------------------------------------------------------------------
void WebUi::handleRateScanStart(AsyncWebServerRequest* req) {
  RadioStatus st;
  readStatus(st);
  if (st.captureState == 1) {
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"stop the capture first\"}");
    return;
  }
  xSemaphoreTake(g_statusMutex, portMAX_DELAY);
  int scanState = g_rateScan.state;
  xSemaphoreGive(g_statusMutex);
  if (scanState == 1) {
    req->send(409, "application/json",
              "{\"ok\":false,\"error\":\"scan already running\"}");
    return;
  }

  bool allMods = true;
  bool autoApply = true;
  double dev = 0;  // 0 => keep current deviationKhz
  if (req->contentLength() > 0 && bodyLen_ > 0) {
    DynamicJsonDocument doc(128);
    if (!deserializeJson(doc, bodyBuf_)) {
      const char* mode = doc["mode"] | "all";
      if (strcmp(mode, "current") == 0) allMods = false;
      if (doc.containsKey("autoApply")) autoApply = doc["autoApply"].as<bool>();
      if (doc.containsKey("dev")) dev = doc["dev"] | 0.0;
    }
    bodyLen_ = 0;
  }
  uint8_t flags = (allMods ? 0x01 : 0x00) | (autoApply ? 0x02 : 0x00);

  if (!enqueueCommand(CMD_RATE_SCAN, "", 0, 0, 0, 0, flags, dev)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

void WebUi::handleRateScanCancel(AsyncWebServerRequest* req) {
  if (!enqueueCommand(CMD_RATE_SCAN_CANCEL)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

void WebUi::handleRateScanStatus(AsyncWebServerRequest* req) {
  RateScanStatus sc;
  xSemaphoreTake(g_statusMutex, portMAX_DELAY);
  sc = g_rateScan;
  xSemaphoreGive(g_statusMutex);

  // Build JSON directly so up to 24 scored candidates never overflow a fixed
  // ArduinoJson buffer.
  String j;
  j.reserve(256 + sc.done * 180);
  j += "{\"state\":";        j += String(sc.state);
  j += ",\"done\":";         j += String((unsigned)sc.done);
  j += ",\"total\":";        j += String((unsigned)sc.total);
  j += ",\"currentMod\":";   j += String((unsigned)sc.currentMod);
  j += ",\"currentKb\":";    j += String(sc.currentKb, 4);
  j += ",\"liveRssi\":";     j += String((int)sc.liveRssi);
  j += ",\"liveBytes\":";    j += String((unsigned)sc.liveBytes);
  j += ",\"best\":";         j += String((unsigned)sc.best);
  j += ",\"locked\":";       j += sc.locked ? "true" : "false";
  j += ",\"autoApplied\":";  j += sc.autoApplied ? "true" : "false";
  j += ",\"liveBaseline\":"; j += String((int)sc.liveBaseline);
  j += ",\"liveMarc\":";     j += String((unsigned)sc.liveMarc);
  j += ",\"liveRxb\":";      j += String((unsigned)sc.liveRxb);
  j += ",\"liveMdm\":";      j += String((unsigned)sc.liveMdm);
  j += ",\"results\":[";
  for (size_t i = 0; i < sc.done && i < Cc1101Radio::MAX_SCAN_ITEMS; i++) {
    const auto& r = sc.results[i];
    if (i > 0) j += ',';
    j += "{\"mod\":";        j += String((unsigned)r.mod);
    j += ",\"dev\":";        j += String(r.devKhz, 1);
    j += ",\"rate\":";       j += String(r.drateKb, 4);
    j += ",\"bytes\":";      j += String((unsigned)r.bytes);
    j += ",\"peak\":";       j += String((int)r.peakRssi);
    j += ",\"baseline\":";   j += String((int)r.baseline);
    j += ",\"score\":";      j += String((unsigned)r.score);
    j += ",\"repeatPct\":";  j += String((unsigned)r.repeatPct);
    j += ",\"onesPct\":";    j += String((unsigned)r.onesPct);
    j += ",\"periodBits\":"; j += String((unsigned)r.periodBits);
    j += ",\"shortRun\":";   j += String((unsigned)r.shortRun);
    j += ",\"verdict\":\"";  j += r.verdict; j += '"';
    j += ",\"hex\":\"";      j += r.hex; j += '"';
    j += ",\"marc\":";       j += String((unsigned)r.marc);
    j += ",\"rxb\":";        j += String((unsigned)r.rxb);
    j += ",\"mdm\":";        j += String((unsigned)r.mdm);
    j += ",\"resets\":";     j += String((unsigned)r.resets);
    j += '}';
  }
  j += "]}";
  req->send(200, "application/json", j);
}

// ---------------------------------------------------------------------------
// Web-based OTA firmware upload (POST /api/v1/ota, multipart .bin)
// ---------------------------------------------------------------------------
void WebUi::handleOtaUpload(AsyncWebServerRequest* req, const String& filename,
                            size_t index, uint8_t* data, size_t len,
                            bool final) {
  if (index == 0) {
    otaOk_ = false;
    otaBytes_ = 0;
    otaErr_[0] = 0;
    if (authPass_[0] != 0 && !req->authenticate(authUser_, authPass_)) {
      snprintf(otaErr_, sizeof(otaErr_), "authentication required");
      return;
    }
    // Stop any active radio capture/scan/sweep before writing flash.
    enqueueCommand(CMD_CAPTURE_CANCEL);
    enqueueCommand(CMD_RATE_SCAN_CANCEL);
    enqueueCommand(CMD_SWEEP_CONT_STOP);
    if (Update.isRunning()) Update.abort();  // recover cleanly from any prior dropped upload
    Serial.printf("[ota] upload start: %s\n", filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN, U_FLASH)) {
      snprintf(otaErr_, sizeof(otaErr_), "Update.begin failed: %s",
               Update.errorString());
      Serial.printf("[ota] %s\n", otaErr_);
      return;
    }
    otaOk_ = true;
  }

  if (otaOk_ && len > 0) {
    if (Update.write(data, len) != len) {
      otaOk_ = false;
      snprintf(otaErr_, sizeof(otaErr_), "Update.write failed: %s",
               Update.errorString());
      Serial.printf("[ota] %s\n", otaErr_);
      Update.abort();
      return;
    }
    otaBytes_ += len;
  }

  if (final) {
    if (otaOk_) {
      if (Update.end(true)) {
        Serial.printf("[ota] success: %u bytes written\n", (unsigned)otaBytes_);
      }
      else {
        otaOk_ = false;
        snprintf(otaErr_, sizeof(otaErr_), "Update.end failed: %s",
                 Update.errorString());
        Serial.printf("[ota] %s\n", otaErr_);
      }
    }
  }
}

void WebUi::handleOtaDone(AsyncWebServerRequest* req) {
  if (otaOk_ && otaBytes_ > 0) {
    char resp[128];
    snprintf(resp, sizeof(resp),
             "{\"ok\":true,\"bytes\":%u,\"rebooting\":true}",
             (unsigned)otaBytes_);
    AsyncWebServerResponse* r =
        req->beginResponse(200, "application/json", resp);
    r->addHeader("Connection", "close");
    req->send(r);
    scheduleReboot(600);
  }
  else {
    String err = otaErr_[0] ? String(otaErr_) : String("no firmware received");
    err.replace("\"", "'");
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"" + err + "\"}");
  }
}

void WebUi::handleOtaGithub(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(384);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {url}\"}");
    return;
  }
  const char* url = doc["url"] | "";
  char err[80] = {0};
  if (!startGithubOta(url, err, sizeof(err))) {
    String s = err[0] ? String(err) : String("cannot start GitHub OTA");
    s.replace("\"", "'");
    req->send(400, "application/json", "{\"ok\":false,\"error\":\"" + s + "\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"started\":true}");
}

// ---------------------------------------------------------------------------
// MQTT configuration & Home Assistant discovery (GET/POST /api/v1/mqtt)
// ---------------------------------------------------------------------------
void WebUi::handleMqttGet(AsyncWebServerRequest* req) {
  MqttConfig cfg;
  MqttBridge::loadConfig(cfg);
  RadioStatus st;
  readStatus(st);

  DynamicJsonDocument doc(384);
  doc["enabled"] = cfg.enabled;
  doc["host"] = cfg.host;
  doc["port"] = cfg.port;
  doc["user"] = cfg.user;
  doc["hasPass"] = cfg.pass[0] != 0;
  doc["baseTopic"] = cfg.baseTopic;
  doc["haPrefix"] = cfg.haPrefix;
  doc["connected"] = st.mqttConnected;
  doc["state"] = st.mqttState;
  String out;
  serializeJson(doc, out);
  req->send(200, "application/json", out);
}

void WebUi::handleMqttSet(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(512);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"bad JSON\"}");
    return;
  }
  MqttConfig cfg;
  MqttBridge::loadConfig(cfg);  // preserve existing password if omitted/blank

  cfg.enabled = doc["enabled"] | false;
  if (doc.containsKey("host")) {
    strncpy(cfg.host, doc["host"] | "", sizeof(cfg.host) - 1);
    cfg.host[sizeof(cfg.host) - 1] = 0;
  }
  uint16_t port = doc["port"] | 1883;
  cfg.port = port ? port : 1883;
  if (doc.containsKey("user")) {
    strncpy(cfg.user, doc["user"] | "", sizeof(cfg.user) - 1);
    cfg.user[sizeof(cfg.user) - 1] = 0;
  }
  if (doc.containsKey("pass")) {
    const char* p = doc["pass"] | "";
    if (p[0] != 0) {
      strncpy(cfg.pass, p, sizeof(cfg.pass) - 1);
      cfg.pass[sizeof(cfg.pass) - 1] = 0;
    }
    else if (doc["clearPass"] | false) {
      cfg.pass[0] = 0;
    }
  }
  if (doc.containsKey("baseTopic")) {
    const char* b = doc["baseTopic"] | "fantxtic";
    strncpy(cfg.baseTopic, b[0] ? b : "fantxtic", sizeof(cfg.baseTopic) - 1);
    cfg.baseTopic[sizeof(cfg.baseTopic) - 1] = 0;
  }
  if (doc.containsKey("haPrefix")) {
    const char* h = doc["haPrefix"] | "homeassistant";
    strncpy(cfg.haPrefix, h[0] ? h : "homeassistant", sizeof(cfg.haPrefix) - 1);
    cfg.haPrefix[sizeof(cfg.haPrefix) - 1] = 0;
  }

  if (cfg.enabled && !cfg.host[0]) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"broker host required when enabled\"}");
    return;
  }
  if (!MqttBridge::saveConfig(cfg)) {
    req->send(500, "application/json",
              "{\"ok\":false,\"error\":\"NVS write failed\"}");
    return;
  }
  enqueueCommand(CMD_MQTT_RELOAD);
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

void WebUi::handleMqttRepublish(AsyncWebServerRequest* req) {
  if (!enqueueCommand(CMD_MQTT_REPUBLISH)) {
    req->send(503, "application/json",
              "{\"ok\":false,\"error\":\"command queue full\"}");
    return;
  }
  req->send(200, "application/json", "{\"ok\":true,\"queued\":true}");
}

// ---------------------------------------------------------------------------
// Local Alexa (Hue bridge emulation) config & device list
// ---------------------------------------------------------------------------
void WebUi::handleAlexaGet(AsyncWebServerRequest* req) {
  if (!alexa_) {
    req->send(500, "application/json", "{\"ok\":false}");
    return;
  }
  alexa_->refreshDevices();
  std::unique_ptr<AlexaBridge::Device[]> devs(
      new AlexaBridge::Device[AlexaBridge::MAX_DEVICES]);
  size_t n = devs ? alexa_->listDevices(devs.get(), AlexaBridge::MAX_DEVICES) : 0;

  String j;
  j.reserve(160 + n * 112);
  j += "{\"enabled\":";  j += alexa_->enabled() ? "true" : "false";
  j += ",\"ssdp\":";     j += alexa_->ssdpRunning() ? "true" : "false";
  j += ",\"devices\":[";
  for (size_t i = 0; i < n; i++) {
    if (i > 0) j += ',';
    const char* typeStr = devs[i].kind == AlexaBridge::DEV_FAN ? "fan"
                        : devs[i].kind == AlexaBridge::DEV_LIGHT ? "light"
                        : "button";
    j += "{\"id\":";       j += String((unsigned)devs[i].id);
    j += ",\"name\":\"";   appendJsonEscaped(j, devs[i].name);
    j += "\",\"room\":\""; appendJsonEscaped(j, devs[i].room);
    j += "\",\"type\":\""; j += typeStr;
    j += "\",\"speeds\":"; j += String((unsigned)devs[i].fanSpeeds);
    j += ",\"on\":";       j += devs[i].on ? "true" : "false";
    j += ",\"bri\":";      j += String((unsigned)devs[i].bri);
    j += '}';
  }
  j += "]}";
  req->send(200, "application/json", j);
}

void WebUi::handleAlexaSet(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(128);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {enabled}\"}");
    return;
  }
  bool en = doc["enabled"] | true;
  if (alexa_) alexa_->setEnabled(en);
  req->send(200, "application/json", "{\"ok\":true}");
}

// ---------------------------------------------------------------------------
// Web Password (HTTP Basic Auth, NVS namespace "auth")
// ---------------------------------------------------------------------------
void WebUi::reloadAuth() {
  strncpy(authUser_, "admin", sizeof(authUser_) - 1);
  authUser_[sizeof(authUser_) - 1] = 0;
  authPass_[0] = 0;
  Preferences prefs;
  if (prefs.begin("auth", true)) {
    prefs.getString("user", authUser_, sizeof(authUser_));
    prefs.getString("pass", authPass_, sizeof(authPass_));
    prefs.end();
  }
  if (!authUser_[0]) strncpy(authUser_, "admin", sizeof(authUser_) - 1);
  Serial.printf("[auth] web Basic Auth: %s (user=%s)\n",
                authPass_[0] ? "ENABLED" : "disabled", authUser_);
}

void WebUi::clearAuthPassword() {
  Preferences prefs;
  if (prefs.begin("auth", false)) {
    prefs.putString("pass", "");
    prefs.end();
  }
  Serial.println("[auth] web password CLEARED (recovery)");
}

bool WebUi::checkAuth(AsyncWebServerRequest* req) {
  if (authPass_[0] == 0) return true;
  if (req->authenticate(authUser_, authPass_)) return true;
  req->requestAuthentication("Fantxtic");
  return false;
}

void WebUi::handleAuthGet(AsyncWebServerRequest* req) {
  String j = "{\"enabled\":";
  j += authPass_[0] ? "true" : "false";
  j += ",\"user\":\"";
  appendJsonEscaped(j, authUser_);
  j += "\"}";
  req->send(200, "application/json", j);
}

void WebUi::handleAuthSet(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(256);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {user, pass}\"}");
    return;
  }
  const char* u = doc["user"] | "admin";
  const char* p = doc["pass"] | "";
  if (strlen(u) >= sizeof(authUser_) || strlen(p) >= sizeof(authPass_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"user/pass too long\"}");
    return;
  }
  Preferences prefs;
  if (!prefs.begin("auth", false)) {
    req->send(500, "application/json",
              "{\"ok\":false,\"error\":\"NVS write failed\"}");
    return;
  }
  prefs.putString("user", u[0] ? u : "admin");
  prefs.putString("pass", p);
  prefs.end();
  reloadAuth();
  req->send(200, "application/json", "{\"ok\":true}");
}

// ---------------------------------------------------------------------------
// Hardware GPIO Pins (CC1101 SPI + Display toggle, NVS namespace "pins")
// ---------------------------------------------------------------------------
void WebUi::handlePinsGet(AsyncWebServerRequest* req) {
  Cc1101Radio::Pins p;
  Cc1101Radio::loadPins(p);
  DynamicJsonDocument doc(256);
  doc["sck"] = (int)p.sck;
  doc["miso"] = (int)p.miso;
  doc["mosi"] = (int)p.mosi;
  doc["csn"] = (int)p.csn;
  doc["gdo0"] = (int)p.gdo0;
  doc["tft"] = p.tftEnabled;
  doc["tftOverlap"] = Cc1101Radio::pinsOverlapTft(p);
  String out;
  serializeJson(doc, out);
  req->send(200, "application/json", out);
}

void WebUi::handlePinsSet(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(256);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {sck, miso, mosi, csn, gdo0, tft}\"}");
    return;
  }
  Cc1101Radio::Pins p;
  Cc1101Radio::loadPins(p);
  if (doc.containsKey("sck"))  p.sck  = (int8_t)(doc["sck"].as<int>());
  if (doc.containsKey("miso")) p.miso = (int8_t)(doc["miso"].as<int>());
  if (doc.containsKey("mosi")) p.mosi = (int8_t)(doc["mosi"].as<int>());
  if (doc.containsKey("csn"))  p.csn  = (int8_t)(doc["csn"].as<int>());
  if (doc.containsKey("gdo0")) p.gdo0 = (int8_t)(doc["gdo0"].as<int>());
  if (doc.containsKey("tft"))  p.tftEnabled = doc["tft"].as<bool>();

  String err;
  if (!Cc1101Radio::validatePins(p, err)) {
    err.replace("\"", "'");
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"" + err + "\"}");
    return;
  }
  if (!Cc1101Radio::savePins(p)) {
    req->send(500, "application/json",
              "{\"ok\":false,\"error\":\"NVS write failed\"}");
    return;
  }
  AsyncWebServerResponse* r = req->beginResponse(
      200, "application/json", "{\"ok\":true,\"rebooting\":true}");
  r->addHeader("Connection", "close");
  req->send(r);
  scheduleReboot(600);
}

void WebUi::handleFactoryReset(AsyncWebServerRequest* req) {
  DynamicJsonDocument doc(96);
  if (bodyLen_ == 0 || deserializeJson(doc, bodyBuf_) ||
      !(doc["confirm"] | false)) {
    req->send(400, "application/json",
              "{\"ok\":false,\"error\":\"need JSON {confirm:true}\"}");
    return;
  }
  AsyncWebServerResponse* r = req->beginResponse(
      200, "application/json", "{\"ok\":true,\"rebooting\":true}");
  r->addHeader("Connection", "close");
  req->send(r);
  scheduleFactoryReset(600);
}

// ---------------------------------------------------------------------------
// Wiring
// ---------------------------------------------------------------------------
void WebUi::attach(AsyncWebServer& server, SignalStore& store,
                   AlexaBridge& alexa) {
  store_ = &store;
  alexa_ = &alexa;
  reloadAuth();

  auto guard = [this](void (WebUi::*fn)(AsyncWebServerRequest*)) {
    return [this, fn](AsyncWebServerRequest* req) {
      if (!checkAuth(req)) return;
      (this->*fn)(req);
    };
  };

  server.on("/", HTTP_GET, guard(&WebUi::handleRoot));
  server.on("/logo.webp", HTTP_GET, [](AsyncWebServerRequest* req) {
    AsyncWebServerResponse* res =
        req->beginResponse(200, "image/webp", LOGO_WEBP, LOGO_WEBP_LEN);
    res->addHeader("Cache-Control", "public, max-age=86400");
    req->send(res);
  });
  server.on("/api/v1/status", HTTP_GET, guard(&WebUi::handleStatus));
  server.on("/api/v1/rooms", HTTP_GET, guard(&WebUi::handleRoomsGet));
  server.on("/api/v1/rooms", HTTP_DELETE, guard(&WebUi::handleRoomDelete));
  server.on("/api/v1/rooms", HTTP_POST, guard(&WebUi::handleRoomAdd),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/appliances/select", HTTP_POST, guard(&WebUi::handleApplianceSelect),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/appliances/update", HTTP_POST, guard(&WebUi::handleApplianceUpdate),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/appliances/rename", HTTP_POST, guard(&WebUi::handleApplianceRename),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/appliances", HTTP_GET, guard(&WebUi::handleAppliancesGet));
  server.on("/api/v1/appliances", HTTP_DELETE, guard(&WebUi::handleApplianceDelete));
  server.on("/api/v1/appliances", HTTP_POST, guard(&WebUi::handleApplianceSave),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/signals", HTTP_GET, guard(&WebUi::handleSignalsGet));
  server.on("/api/v1/signals", HTTP_DELETE, guard(&WebUi::handleSignalDelete));
  server.on("/api/v1/signals/repeats", HTTP_POST, guard(&WebUi::handleSignalRepeats),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/signals/rename", HTTP_POST, guard(&WebUi::handleSignalRename),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/signals", HTTP_POST, guard(&WebUi::handleSignalImport),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/send", HTTP_POST, guard(&WebUi::handleSend),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/capture/start", HTTP_POST, guard(&WebUi::handleCaptureStart));
  server.on("/api/v1/capture/cancel", HTTP_POST, guard(&WebUi::handleCaptureCancel));
  server.on("/api/v1/capture/save", HTTP_POST, guard(&WebUi::handleCaptureSave),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/capture/status", HTTP_GET, guard(&WebUi::handleCaptureStatus));
  server.on("/api/v1/settings", HTTP_GET, guard(&WebUi::handleSettingsGet));
  server.on("/api/v1/settings", HTTP_POST, guard(&WebUi::handleSettingsSet),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/modulation", HTTP_POST, guard(&WebUi::handleModulationSet),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                    size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/sweepcont/start", HTTP_POST, guard(&WebUi::handleSweepContStart),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                    size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/sweepcont/stop", HTTP_POST, guard(&WebUi::handleSweepContStop));
  server.on("/api/v1/sweep", HTTP_POST, guard(&WebUi::handleSweep),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/radiotest", HTTP_POST, guard(&WebUi::handleRadioTest));
  server.on("/api/v1/ratescan/start", HTTP_POST, guard(&WebUi::handleRateScanStart),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/ratescan/cancel", HTTP_POST, guard(&WebUi::handleRateScanCancel));
  server.on("/api/v1/ratescan/status", HTTP_GET, guard(&WebUi::handleRateScanStatus));
  server.on("/api/v1/rfdebug", HTTP_POST, guard(&WebUi::handleRfDebugPost));
  server.on("/api/v1/rfdebug", HTTP_GET, guard(&WebUi::handleRfDebugGet));
  server.on("/api/v1/rxraw", HTTP_POST, guard(&WebUi::handleRxRawPost));
  server.on("/api/v1/rxraw", HTTP_GET, guard(&WebUi::handleRxRawGet));
  server.on("/api/v1/ota/github", HTTP_POST, guard(&WebUi::handleOtaGithub),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/ota", HTTP_POST, guard(&WebUi::handleOtaDone),
            [this](AsyncWebServerRequest* req, const String& filename,
                   size_t index, uint8_t* data, size_t len, bool final) {
              handleOtaUpload(req, filename, index, data, len, final);
            });
  server.on("/api/v1/mqtt/republish", HTTP_POST, guard(&WebUi::handleMqttRepublish));
  server.on("/api/v1/mqtt", HTTP_GET, guard(&WebUi::handleMqttGet));
  server.on("/api/v1/mqtt", HTTP_POST, guard(&WebUi::handleMqttSet),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/alexa", HTTP_GET, guard(&WebUi::handleAlexaGet));
  server.on("/api/v1/alexa", HTTP_POST, guard(&WebUi::handleAlexaSet),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/auth", HTTP_GET, guard(&WebUi::handleAuthGet));
  server.on("/api/v1/auth", HTTP_POST, guard(&WebUi::handleAuthSet),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/pins", HTTP_GET, guard(&WebUi::handlePinsGet));
  server.on("/api/v1/pins", HTTP_POST, guard(&WebUi::handlePinsSet),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });
  server.on("/api/v1/factory-reset", HTTP_POST, guard(&WebUi::handleFactoryReset),
            nullptr,
            [this](AsyncWebServerRequest*, uint8_t* data, size_t len,
                   size_t, size_t) { stageBody(data, len); });

  Serial.println("[web] dashboard at / ; API under /api/v1");
}

// Body staging helper used by the POST lambdas above.
inline void WebUi::stageBody(uint8_t* data, size_t len) {
  bodyLen_ = len < sizeof(bodyBuf_) - 1 ? len : sizeof(bodyBuf_) - 1;
  memcpy(bodyBuf_, data, bodyLen_);
  bodyBuf_[bodyLen_] = 0;
}