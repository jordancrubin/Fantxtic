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
  uint8_t mod;        // 0=OOK, 1=2-FSK, 2=GFSK
  int8_t  txPower;    // TX output power in dBm (-30..+10); uses prior padding
  uint8_t txPowerSet; // 0 = legacy NVS default (+10 dBm), 1 = explicit txPower
  double devKhz;
};
static_assert(sizeof(ApplianceInfo) == 80, "ApplianceInfo NVS layout size changed");

// Captured remote signals persisted as NVS blobs, grouped by room & appliance.
// Namespace "signals":
//   "count" (u8), "rooms" (comma-separated room names),
//   then per slot i in 0..SIG_MAX_COUNT-1:
//     "s<i>" = packed v2 signal blob (header + name/room/appliance + lossless
//              nibble-bit-RLE or raw packet bytes; auto-migrates legacy
//              n<i>/m<i>/a<i>/d<i>/r<i> keys on boot).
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

  // Room list management.
  int listRooms(char out[][SIG_MAX_ROOM + 1], int max) const;
  bool addRoom(const char* room);
  bool removeRoom(const char* room);

  // Per-room appliance management (each stores its own RF freq/rate/mod/dev).
  int listAppliances(ApplianceInfo* out, int max) const;
  bool getAppliance(const char* room, const char* name, ApplianceInfo& out) const;
  bool applianceExists(const char* room, const char* name) const;
  int countApplianceSignals(const char* room, const char* name) const;
  bool saveAppliance(const ApplianceInfo& app, bool allowOverwrite = false);
  bool updateAppliance(const char* room, const char* oldName,
                       const ApplianceInfo& updated);
  bool renameAppliance(const char* room, const char* oldName,
                       const char* newName);
  bool removeAppliance(const char* room, const char* name,
                       bool deleteSignals = true);

  // NVS storage diagnostics.
  static bool nvsStats(size_t& usedEntries, size_t& totalEntries);
  const char* lastError() const { return lastErr_; }

private:
  char lastErr_[48] = {0};
  static const char* normRoom(const char* room);
  int findSlot(const char* name, const char* room) const;  // -1 if absent
  int findApplianceSlot(const char* room, const char* name) const;
};
