/*
web_ui.h - Fantxtic
Web dashboard, REST API, room manager, MQTT/Alexa config, and web OTA.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#pragma once
#include <ESPAsyncWebServer.h>
#include "signal_store.h"
#include "alexa_bridge.h"

// Control dashboard + REST API.
//
//   GET    /                        dashboard page
//   GET    /api/v1/status           wifi + rf + capture + last-action snapshot
//   GET    /api/v1/rooms            list configured rooms
//   POST   /api/v1/rooms            {"room"} -> add a room
//   DELETE /api/v1/rooms?room=      delete a room (and its appliances/signals)
//   GET    /api/v1/appliances       list appliances (with stored RF profiles)
//   POST   /api/v1/appliances       {"room","name","freq"?,"drate"?,"mod"?,"dev"?}
//   POST   /api/v1/appliances/select {"room","name"} -> tune radio to appliance
//   POST   /api/v1/appliances/update {"room","name","newName","freq","drate","mod","dev","txPower"}
//   POST   /api/v1/appliances/rename {"room","name","newName"} -> rename in place
//   DELETE /api/v1/appliances?room=&name= delete appliance (confirm=1 if non-empty)
//   GET    /api/v1/signals          list rooms + appliances + stored signals
//   POST   /api/v1/signals          import {"name","room"?,"data":"<hex>","repeats"}
//   POST   /api/v1/signals/repeats  {"name","room"?,"repeats"} -> update repeats
//   POST   /api/v1/signals/rename   {"name","room"?,"newName","newRoom"?} -> rename/move
//   DELETE /api/v1/signals?name=&room=  delete stored signal
//   POST   /api/v1/send             {"name","repeats"?} -> queue replay
//   POST   /api/v1/capture/start    queue capture start
//   POST   /api/v1/capture/cancel   queue capture stop
//   POST   /api/v1/capture/save     {"name"} -> commit staged capture
//   GET    /api/v1/capture/status   {"state","bytes"}
//   GET    /api/v1/settings         {"freq","drate"}
//   POST   /api/v1/settings         {"freq","drate"} -> save + apply
//   POST   /api/v1/modulation       {"mod":"ook|2fsk|gfsk","dev":kHz} -> demod
//   POST   /api/v1/sweep            {"start","end","step"} -> RSSI spectrum sweep
//   POST   /api/v1/radiotest        CC1101 identity + RSSI self-test
//   POST   /api/v1/ratescan/start   queue auto-detect scan ({mode, autoApply})
//   POST   /api/v1/ratescan/cancel  cancel running auto-detect scan
//   GET    /api/v1/ratescan/status  scan progress + scored results
//   POST   /api/v1/rfdebug          queue chip register dump + live RX sample
//   GET    /api/v1/rfdebug          last dump as JSON
//   POST   /api/v1/rxraw            queue 5 s ungated raw-RX accumulation test
//   GET    /api/v1/rxraw            last raw-RX result as JSON
//   POST   /api/v1/ota              multipart .bin firmware upload (web OTA)
//   POST   /api/v1/ota/github       {"url"} -> pull & flash directly from GitHub Release
//   GET    /api/v1/mqtt             MQTT settings + live connection state
//   POST   /api/v1/mqtt             save MQTT settings & reconnect
//   POST   /api/v1/mqtt/republish   re-publish Home Assistant discovery configs
//   GET    /api/v1/alexa            local Alexa (Hue emulation) status + devices
//   POST   /api/v1/alexa            {"enabled":true|false}
//   GET    /api/v1/auth             Basic Auth status ({enabled, user})
//   POST   /api/v1/auth             {"user","pass"} (empty pass disables auth)
//   GET    /api/v1/pins             CC1101 SPI GPIO pin mapping + TFT toggle
//   POST   /api/v1/pins             validate, save to NVS, and reboot
//   POST   /api/v1/factory-reset    {"confirm":true} -> erase all NVS + reboot
//
// Radio-affecting endpoints only ENQUEUE commands (g_cmdQueue); loop() owns
// the CC1101 and executes them on core 1.
class WebUi {
public:
  void attach(AsyncWebServer& server, SignalStore& store, AlexaBridge& alexa);
  void reloadAuth();
  static void clearAuthPassword();  // recovery hatch (BOOT 10s hold / USB serial)

private:
  bool checkAuth(AsyncWebServerRequest* req);
  char authUser_[24] = "admin";
  char authPass_[48] = {0};

  SignalStore* store_ = nullptr;
  AlexaBridge* alexa_ = nullptr;

  // POST JSON body staging (request handler runs after the body handler for
  // the same request completes).
  char   bodyBuf_[640];
  size_t bodyLen_ = 0;

  // Web OTA upload state (handled on AsyncTCP core 0).
  bool   otaOk_ = false;
  size_t otaBytes_ = 0;
  char   otaErr_[64] = {0};

  void stageBody(uint8_t* data, size_t len);

  void handleRoot(AsyncWebServerRequest* req);
  void handleStatus(AsyncWebServerRequest* req);
  void handleRoomsGet(AsyncWebServerRequest* req);
  void handleRoomAdd(AsyncWebServerRequest* req);
  void handleRoomDelete(AsyncWebServerRequest* req);
  void handleAppliancesGet(AsyncWebServerRequest* req);
  void handleApplianceSave(AsyncWebServerRequest* req);
  void handleApplianceSelect(AsyncWebServerRequest* req);
  void handleApplianceUpdate(AsyncWebServerRequest* req);
  void handleApplianceRename(AsyncWebServerRequest* req);
  void handleApplianceDelete(AsyncWebServerRequest* req);
  void handleSignalsGet(AsyncWebServerRequest* req);
  void handleSignalImport(AsyncWebServerRequest* req);
  void handleSignalRepeats(AsyncWebServerRequest* req);
  void handleSignalRename(AsyncWebServerRequest* req);
  void handleSignalDelete(AsyncWebServerRequest* req);
  void handleSend(AsyncWebServerRequest* req);
  void handleCaptureStart(AsyncWebServerRequest* req);
  void handleCaptureCancel(AsyncWebServerRequest* req);
  void handleCaptureSave(AsyncWebServerRequest* req);
  void handleCaptureStatus(AsyncWebServerRequest* req);
  void handleSettingsGet(AsyncWebServerRequest* req);
  void handleSettingsSet(AsyncWebServerRequest* req);
  void handleModulationSet(AsyncWebServerRequest* req);
  void handleSweep(AsyncWebServerRequest* req);
  void handleSweepContStart(AsyncWebServerRequest* req);
  void handleSweepContStop(AsyncWebServerRequest* req);
  void handleRadioTest(AsyncWebServerRequest* req);
  void handleRateScanStart(AsyncWebServerRequest* req);
  void handleRateScanCancel(AsyncWebServerRequest* req);
  void handleRateScanStatus(AsyncWebServerRequest* req);
  void handleRfDebugPost(AsyncWebServerRequest* req);
  void handleRfDebugGet(AsyncWebServerRequest* req);
  void handleRxRawPost(AsyncWebServerRequest* req);
  void handleRxRawGet(AsyncWebServerRequest* req);
  void handleOtaDone(AsyncWebServerRequest* req);
  void handleOtaGithub(AsyncWebServerRequest* req);
  void handleOtaUpload(AsyncWebServerRequest* req, const String& filename,
                       size_t index, uint8_t* data, size_t len, bool final);
  void handleMqttGet(AsyncWebServerRequest* req);
  void handleMqttSet(AsyncWebServerRequest* req);
  void handleMqttRepublish(AsyncWebServerRequest* req);
  void handleAlexaGet(AsyncWebServerRequest* req);
  void handleAlexaSet(AsyncWebServerRequest* req);
  void handleAuthGet(AsyncWebServerRequest* req);
  void handleAuthSet(AsyncWebServerRequest* req);
  void handlePinsGet(AsyncWebServerRequest* req);
  void handlePinsSet(AsyncWebServerRequest* req);
  void handleFactoryReset(AsyncWebServerRequest* req);
};