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
  size_t len;
  uint8_t repeats;
};

// Captured remote signals persisted as NVS blobs, grouped by room.
// Namespace "signals":
//   "count" (u8), "rooms" (comma-separated room names, always includes Lab),
//   then per slot i in 0..SIG_MAX_COUNT-1:
//     "n<i>" = name (string), "m<i>" = room (string, default "Lab"),
//     "d<i>" = raw bytes (blob), "r<i>" = repeats (u8).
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
           const char* room = SIG_DEFAULT_ROOM) const;
  bool save(const char* name, const uint8_t* data, size_t len, uint8_t repeats,
            const char* room = SIG_DEFAULT_ROOM);
  bool setRepeats(const char* name, uint8_t repeats,
                  const char* room = SIG_DEFAULT_ROOM);
  bool rename(const char* oldName, const char* oldRoom,
              const char* newName, const char* newRoom);
  bool exists(const char* name, const char* room = SIG_DEFAULT_ROOM) const;
  bool remove(const char* name, const char* room = SIG_DEFAULT_ROOM);

  // Room list management (always includes SIG_DEFAULT_ROOM = "Lab").
  int listRooms(char out[][SIG_MAX_ROOM + 1], int max) const;
  bool addRoom(const char* room);

private:
  static const char* normRoom(const char* room);
  int findSlot(const char* name, const char* room) const;  // -1 if absent
};
