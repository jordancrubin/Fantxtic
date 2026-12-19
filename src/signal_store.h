/*
signal_store.h - Fantxtic
NVS-backed multi-room RF signal and room list persistence.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#pragma once
#include <Arduino.h>
#include "config.h"

struct SignalInfo {
  char name[SIG_MAX_NAME + 1];
  char room[SIG_MAX_ROOM + 1];
  char appliance[SIG_MAX_APPLIANCE + 1];
  size_t len;
  uint8_t repeats;
};

struct ApplianceInfo {
  char name[SIG_MAX_APPLIANCE + 1];
  char room[SIG_MAX_ROOM + 1];
  double freqMhz;
  double drateKb;
  uint8_t mod;     // 0=OOK, 1=2-FSK, 2=GFSK
  double devKhz;
};

// Captured remote signals persisted as NVS blobs, grouped by room & appliance.
// Namespace "signals":
//   "count" (u8), "rooms" (comma-separated room names),
//   then per slot i in 0..SIG_MAX_COUNT-1:
//     "n<i>" = name (string), "m<i>" = room (string, default "Lab"),
//     "a<i>" = appliance (string, optional),
//     "d<i>" = raw bytes (blob), "r<i>" = repeats (u8).
// Namespace "appliances":
//   "count" (u8), per slot i in 0..SIG_MAX_APPLIANCES-1:
//     "p<i>" = ApplianceInfo struct blob.
// Signals are uniquely keyed by (room, name).
// NVS is thread-safe, so the web task may list/delete directly; the radio task
// is the only one that saves from the capture buffer.
class SignalStore {
public:
  bool begin();

  int count() const;
  int list(SignalInfo* out, int max) const;
  bool get(const char* name, uint8_t* data, size_t maxLen,
           size_t& outLen, uint8_t& repeats,
           const char* room = SIG_DEFAULT_ROOM,
           char* outAppliance = nullptr, size_t outApplianceSize = 0) const;
  bool save(const char* name, const uint8_t* data, size_t len, uint8_t repeats,
            const char* room = SIG_DEFAULT_ROOM,
            const char* appliance = "");
  bool setRepeats(const char* name, uint8_t repeats,
                  const char* room = SIG_DEFAULT_ROOM);
  bool rename(const char* oldName, const char* oldRoom,
              const char* newName, const char* newRoom,
              const char* newAppliance = nullptr);
  bool exists(const char* name, const char* room = SIG_DEFAULT_ROOM) const;
  bool remove(const char* name, const char* room = SIG_DEFAULT_ROOM);

  // Room list management (always keeps at least 1 room).
  int listRooms(char out[][SIG_MAX_ROOM + 1], int max) const;
  bool addRoom(const char* room);
  bool removeRoom(const char* room);

  // Per-room appliance management (each stores its own RF freq/rate/mod/dev).
  int listAppliances(ApplianceInfo* out, int max) const;
  bool getAppliance(const char* room, const char* name, ApplianceInfo& out) const;
  bool saveAppliance(const ApplianceInfo& app);
  bool removeAppliance(const char* room, const char* name,
                       bool deleteSignals = true);

private:
  static const char* normRoom(const char* room);
  int findSlot(const char* name, const char* room) const;  // -1 if absent
  int findApplianceSlot(const char* room, const char* name) const;
};
