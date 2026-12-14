/*
signal_store.cpp - Fantxtic
NVS-backed multi-room RF signal and room list persistence.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#include "signal_store.h"
#include <Preferences.h>

static Preferences s_prefs;

const char* SignalStore::normRoom(const char* room) {
  return (room && room[0]) ? room : SIG_DEFAULT_ROOM;
}

bool SignalStore::begin() {
  if (!s_prefs.begin("signals", false)) {
    Serial.println("[store] failed to open NVS namespace 'signals'");
    return false;
  }
  // Ensure default room ("Lab") is always present in the saved room list.
  addRoom(SIG_DEFAULT_ROOM);
  Serial.printf("[store] %d signal(s) stored\n", count());
  return true;
}

int SignalStore::count() const {
  uint8_t c = s_prefs.getUChar("count", 0);
  return c > SIG_MAX_COUNT ? SIG_MAX_COUNT : c;
}

int SignalStore::findSlot(const char* name, const char* room) const {
  const char* wantRoom = normRoom(room);
  char n[SIG_MAX_NAME + 1] = {0};
  char m[SIG_MAX_ROOM + 1] = {0};
  int c = count();
  for (int i = 0; i < c; i++) {
    char key[8];
    snprintf(key, sizeof(key), "n%d", i);
    n[0] = 0;
    s_prefs.getString(key, n, sizeof(n));
    snprintf(key, sizeof(key), "m%d", i);
    m[0] = 0;
    s_prefs.getString(key, m, sizeof(m));
    const char* slotRoom = m[0] ? m : SIG_DEFAULT_ROOM;
    if (strcmp(n, name) == 0 && strcmp(slotRoom, wantRoom) == 0) return i;
  }
  return -1;
}

int SignalStore::list(SignalInfo* out, int max) const {
  int c = count();
  if (c > max) c = max;
  char key[8];
  for (int i = 0; i < c; i++) {
    out[i].name[0] = 0;
    snprintf(key, sizeof(key), "n%d", i);
    s_prefs.getString(key, out[i].name, sizeof(out[i].name));

    out[i].room[0] = 0;
    snprintf(key, sizeof(key), "m%d", i);
    s_prefs.getString(key, out[i].room, sizeof(out[i].room));
    if (!out[i].room[0]) {
      strncpy(out[i].room, SIG_DEFAULT_ROOM, sizeof(out[i].room) - 1);
      out[i].room[sizeof(out[i].room) - 1] = 0;
    }

    snprintf(key, sizeof(key), "d%d", i);
    out[i].len = s_prefs.getBytesLength(key);
    snprintf(key, sizeof(key), "r%d", i);
    out[i].repeats = s_prefs.getUChar(key, RF_DEFAULT_REPEATS);
  }
  return c;
}

bool SignalStore::get(const char* name, uint8_t* data, size_t maxLen,
                      size_t& outLen, uint8_t& repeats,
                      const char* room) const {
  int slot = findSlot(name, room);
  if (slot < 0) return false;
  char key[8];
  snprintf(key, sizeof(key), "d%d", slot);
  size_t len = s_prefs.getBytes(key, data, maxLen);
  if (len == 0) return false;
  outLen = len;
  snprintf(key, sizeof(key), "r%d", slot);
  repeats = s_prefs.getUChar(key, RF_DEFAULT_REPEATS);
  return true;
}

bool SignalStore::save(const char* name, const uint8_t* data, size_t len,
                       uint8_t repeats, const char* room) {
  const char* r = normRoom(room);
  size_t nl = strlen(name);
  size_t rl = strlen(r);
  if (nl == 0 || nl > SIG_MAX_NAME) return false;
  if (rl == 0 || rl > SIG_MAX_ROOM) return false;
  if (len == 0 || len > RF_MAX_PACKET_LEN) return false;
  if (repeats == 0 || repeats > SIG_MAX_REPEATS) repeats = RF_DEFAULT_REPEATS;

  int slot = findSlot(name, r);
  bool isNew = (slot < 0);
  if (isNew) {
    slot = count();
    if (slot >= SIG_MAX_COUNT) {
      Serial.println("[store] full — delete a signal first");
      return false;
    }
  }

  addRoom(r);

  char key[8];
  snprintf(key, sizeof(key), "n%d", slot);
  s_prefs.putString(key, name);
  snprintf(key, sizeof(key), "m%d", slot);
  s_prefs.putString(key, r);
  snprintf(key, sizeof(key), "d%d", slot);
  if (s_prefs.putBytes(key, data, len) != len) return false;
  snprintf(key, sizeof(key), "r%d", slot);
  s_prefs.putUChar(key, repeats);
  if (isNew) s_prefs.putUChar("count", slot + 1);
  Serial.printf("[store] saved '%s/%s' (%u bytes, x%u) in slot %d\n", r, name,
                (unsigned)len, repeats, slot);
  return true;
}

bool SignalStore::setRepeats(const char* name, uint8_t repeats,
                             const char* room) {
  int slot = findSlot(name, room);
  if (slot < 0) return false;
  if (repeats == 0 || repeats > SIG_MAX_REPEATS) return false;
  char key[8];
  snprintf(key, sizeof(key), "r%d", slot);
  s_prefs.putUChar(key, repeats);
  Serial.printf("[store] updated '%s/%s' repeats -> x%u\n", normRoom(room),
                name, repeats);
  return true;
}

bool SignalStore::exists(const char* name, const char* room) const {
  return findSlot(name, room) >= 0;
}

bool SignalStore::rename(const char* oldName, const char* oldRoom,
                         const char* newName, const char* newRoom) {
  const char* oroom = normRoom(oldRoom);
  const char* nroom = normRoom(newRoom);
  size_t nl = strlen(newName);
  size_t rl = strlen(nroom);
  if (nl == 0 || nl > SIG_MAX_NAME) return false;
  if (rl == 0 || rl > SIG_MAX_ROOM) return false;

  int slot = findSlot(oldName, oroom);
  if (slot < 0) return false;
  if (strcmp(oldName, newName) == 0 && strcmp(oroom, nroom) == 0) return true;

  int conflict = findSlot(newName, nroom);
  if (conflict >= 0 && conflict != slot) return false;

  addRoom(nroom);
  char key[8];
  snprintf(key, sizeof(key), "n%d", slot);
  s_prefs.putString(key, newName);
  snprintf(key, sizeof(key), "m%d", slot);
  s_prefs.putString(key, nroom);
  Serial.printf("[store] renamed '%s/%s' -> '%s/%s' (slot %d)\n", oroom,
                oldName, nroom, newName, slot);
  return true;
}

bool SignalStore::remove(const char* name, const char* room) {
  int slot = findSlot(name, room);
  if (slot < 0) return false;
  int c = count();

  char key[8];
  for (int i = slot; i < c - 1; i++) {
    snprintf(key, sizeof(key), "n%d", i + 1);
    char n[SIG_MAX_NAME + 1] = {0};
    s_prefs.getString(key, n, sizeof(n));
    snprintf(key, sizeof(key), "n%d", i);
    s_prefs.putString(key, n);

    snprintf(key, sizeof(key), "m%d", i + 1);
    char m[SIG_MAX_ROOM + 1] = {0};
    s_prefs.getString(key, m, sizeof(m));
    snprintf(key, sizeof(key), "m%d", i);
    s_prefs.putString(key, m[0] ? m : SIG_DEFAULT_ROOM);

    snprintf(key, sizeof(key), "d%d", i + 1);
    uint8_t buf[RF_MAX_PACKET_LEN];
    size_t len = s_prefs.getBytes(key, buf, sizeof(buf));
    snprintf(key, sizeof(key), "d%d", i);
    s_prefs.putBytes(key, buf, len);

    snprintf(key, sizeof(key), "r%d", i + 1);
    uint8_t r = s_prefs.getUChar(key, RF_DEFAULT_REPEATS);
    snprintf(key, sizeof(key), "r%d", i);
    s_prefs.putUChar(key, r);
  }

  int last = c - 1;
  snprintf(key, sizeof(key), "n%d", last); s_prefs.remove(key);
  snprintf(key, sizeof(key), "m%d", last); s_prefs.remove(key);
  snprintf(key, sizeof(key), "d%d", last); s_prefs.remove(key);
  snprintf(key, sizeof(key), "r%d", last); s_prefs.remove(key);
  s_prefs.putUChar("count", last);
  Serial.printf("[store] removed '%s/%s'\n", normRoom(room), name);
  return true;
}

int SignalStore::listRooms(char out[][SIG_MAX_ROOM + 1], int max) const {
  int n = 0;
  auto pushUnique = [&](const char* r) {
    if (!r || !r[0] || n >= max) return;
    for (int i = 0; i < n; i++) {
      if (strcmp(out[i], r) == 0) return;
    }
    strncpy(out[n], r, SIG_MAX_ROOM);
    out[n][SIG_MAX_ROOM] = 0;
    n++;
  };

  pushUnique(SIG_DEFAULT_ROOM);

  char csv[256] = {0};
  s_prefs.getString("rooms", csv, sizeof(csv));
  char* p = csv;
  while (*p && n < max) {
    char* comma = strchr(p, ',');
    if (comma) *comma = 0;
    pushUnique(p);
    if (!comma) break;
    p = comma + 1;
  }

  // Also ensure any room attached to an existing signal appears in the list.
  int c = count();
  for (int i = 0; i < c && n < max; i++) {
    char key[8], m[SIG_MAX_ROOM + 1] = {0};
    snprintf(key, sizeof(key), "m%d", i);
    s_prefs.getString(key, m, sizeof(m));
    if (m[0]) pushUnique(m);
  }
  return n;
}

bool SignalStore::addRoom(const char* room) {
  if (!room || !room[0] || strlen(room) > SIG_MAX_ROOM) return false;
  if (strchr(room, ',') != nullptr) return false;

  char rooms[SIG_MAX_ROOMS][SIG_MAX_ROOM + 1];
  int n = listRooms(rooms, SIG_MAX_ROOMS);
  for (int i = 0; i < n; i++) {
    if (strcmp(rooms[i], room) == 0) return true;  // already exists
  }
  if (n >= SIG_MAX_ROOMS) return false;
  strncpy(rooms[n], room, SIG_MAX_ROOM);
  rooms[n][SIG_MAX_ROOM] = 0;
  n++;

  String csv;
  for (int i = 0; i < n; i++) {
    if (i > 0) csv += ',';
    csv += rooms[i];
  }
  s_prefs.putString("rooms", csv.c_str());
  Serial.printf("[store] added room '%s' (total %d)\n", room, n);
  return true;
}
