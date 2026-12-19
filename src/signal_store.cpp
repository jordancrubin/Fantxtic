/*
signal_store.cpp - Fantxtic
NVS-backed multi-room RF signal and room list persistence.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#include "signal_store.h"
#include <Preferences.h>

static Preferences s_prefs;
static Preferences s_appPrefs;

const char* SignalStore::normRoom(const char* room) {
  return (room && room[0]) ? room : SIG_DEFAULT_ROOM;
}

bool SignalStore::begin() {
  if (!s_prefs.begin("signals", false)) {
    Serial.println("[store] failed to open NVS namespace 'signals'");
    return false;
  }
  if (!s_appPrefs.begin("appliances", false)) {
    Serial.println("[store] failed to open NVS namespace 'appliances'");
    return false;
  }
  // Ensure at least the default room ("Lab") exists on a fresh device.
  char rooms[SIG_MAX_ROOMS][SIG_MAX_ROOM + 1];
  if (listRooms(rooms, SIG_MAX_ROOMS) == 0 ||
      !s_prefs.isKey("rooms")) {
    addRoom(SIG_DEFAULT_ROOM);
  }
  Serial.printf("[store] %d signal(s), %d appliance(s) stored\n",
                count(), (int)s_appPrefs.getUChar("count", 0));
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

    out[i].appliance[0] = 0;
    snprintf(key, sizeof(key), "a%d", i);
    if (s_prefs.isKey(key)) {
      s_prefs.getString(key, out[i].appliance, sizeof(out[i].appliance));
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
                      const char* room,
                      char* outAppliance, size_t outApplianceSize) const {
  int slot = findSlot(name, room);
  if (slot < 0) return false;
  char key[8];
  snprintf(key, sizeof(key), "d%d", slot);
  size_t len = s_prefs.getBytes(key, data, maxLen);
  if (len == 0) return false;
  outLen = len;
  snprintf(key, sizeof(key), "r%d", slot);
  repeats = s_prefs.getUChar(key, RF_DEFAULT_REPEATS);
  if (outAppliance && outApplianceSize > 0) {
    outAppliance[0] = 0;
    snprintf(key, sizeof(key), "a%d", slot);
    if (s_prefs.isKey(key)) {
      s_prefs.getString(key, outAppliance, outApplianceSize);
    }
  }
  return true;
}

bool SignalStore::save(const char* name, const uint8_t* data, size_t len,
                       uint8_t repeats, const char* room,
                       const char* appliance) {
  const char* r = normRoom(room);
  const char* app = appliance ? appliance : "";
  size_t nl = strlen(name);
  size_t rl = strlen(r);
  size_t al = strlen(app);
  if (nl == 0 || nl > SIG_MAX_NAME) return false;
  if (rl == 0 || rl > SIG_MAX_ROOM) return false;
  if (al > SIG_MAX_APPLIANCE) return false;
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
  snprintf(key, sizeof(key), "a%d", slot);
  s_prefs.putString(key, app);
  snprintf(key, sizeof(key), "d%d", slot);
  if (s_prefs.putBytes(key, data, len) != len) return false;
  snprintf(key, sizeof(key), "r%d", slot);
  s_prefs.putUChar(key, repeats);
  if (isNew) s_prefs.putUChar("count", slot + 1);
  Serial.printf("[store] saved '%s/%s/%s' (%u bytes, x%u) in slot %d\n", r,
                app[0] ? app : "-", name, (unsigned)len, repeats, slot);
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
                         const char* newName, const char* newRoom,
                         const char* newAppliance) {
  const char* oroom = normRoom(oldRoom);
  const char* nroom = normRoom(newRoom);
  size_t nl = strlen(newName);
  size_t rl = strlen(nroom);
  if (nl == 0 || nl > SIG_MAX_NAME) return false;
  if (rl == 0 || rl > SIG_MAX_ROOM) return false;
  if (newAppliance && strlen(newAppliance) > SIG_MAX_APPLIANCE) return false;

  int slot = findSlot(oldName, oroom);
  if (slot < 0) return false;

  int conflict = findSlot(newName, nroom);
  if (conflict >= 0 && conflict != slot) return false;

  addRoom(nroom);
  char key[8];
  snprintf(key, sizeof(key), "n%d", slot);
  s_prefs.putString(key, newName);
  snprintf(key, sizeof(key), "m%d", slot);
  s_prefs.putString(key, nroom);
  if (newAppliance != nullptr) {
    snprintf(key, sizeof(key), "a%d", slot);
    s_prefs.putString(key, newAppliance);
  }
  Serial.printf("[store] renamed '%s/%s' -> '%s/%s' (app='%s', slot %d)\n",
                oroom, oldName, nroom, newName,
                newAppliance ? newAppliance : "(unchanged)", slot);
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

    snprintf(key, sizeof(key), "a%d", i + 1);
    char a[SIG_MAX_APPLIANCE + 1] = {0};
    s_prefs.getString(key, a, sizeof(a));
    snprintf(key, sizeof(key), "a%d", i);
    s_prefs.putString(key, a);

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
  snprintf(key, sizeof(key), "a%d", last); s_prefs.remove(key);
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

  // Ensure any room attached to an existing signal or appliance appears.
  int c = count();
  for (int i = 0; i < c && n < max; i++) {
    char key[8], m[SIG_MAX_ROOM + 1] = {0};
    snprintf(key, sizeof(key), "m%d", i);
    s_prefs.getString(key, m, sizeof(m));
    if (m[0]) pushUnique(m);
  }
  uint8_t ac = s_appPrefs.getUChar("count", 0);
  if (ac > SIG_MAX_APPLIANCES) ac = SIG_MAX_APPLIANCES;
  for (int i = 0; i < (int)ac && n < max; i++) {
    char key[8];
    ApplianceInfo tmp;
    snprintf(key, sizeof(key), "p%d", i);
    if (s_appPrefs.getBytes(key, &tmp, sizeof(tmp)) == sizeof(tmp)) {
      tmp.room[SIG_MAX_ROOM] = 0;
      if (tmp.room[0]) pushUnique(tmp.room);
    }
  }

  if (n == 0) pushUnique(SIG_DEFAULT_ROOM);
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

bool SignalStore::removeRoom(const char* room) {
  if (!room || !room[0]) return false;
  char rooms[SIG_MAX_ROOMS][SIG_MAX_ROOM + 1];
  int n = listRooms(rooms, SIG_MAX_ROOMS);
  int idx = -1;
  for (int i = 0; i < n; i++) {
    if (strcmp(rooms[i], room) == 0) {
      idx = i;
      break;
    }
  }
  if (idx < 0 || n <= 1) return false;  // cannot delete missing or last room

  // Remove all signals in this room.
  for (int i = count() - 1; i >= 0; i--) {
    char key[8], m[SIG_MAX_ROOM + 1] = {0}, sigName[SIG_MAX_NAME + 1] = {0};
    snprintf(key, sizeof(key), "m%d", i);
    s_prefs.getString(key, m, sizeof(m));
    const char* slotRoom = m[0] ? m : SIG_DEFAULT_ROOM;
    if (strcmp(slotRoom, room) == 0) {
      snprintf(key, sizeof(key), "n%d", i);
      s_prefs.getString(key, sigName, sizeof(sigName));
      remove(sigName, slotRoom);
    }
  }

  // Remove all appliances in this room (iterate backward as slots shift).
  uint8_t ac = s_appPrefs.getUChar("count", 0);
  if (ac > SIG_MAX_APPLIANCES) ac = SIG_MAX_APPLIANCES;
  for (int i = (int)ac - 1; i >= 0; i--) {
    char key[8];
    ApplianceInfo tmp;
    snprintf(key, sizeof(key), "p%d", i);
    if (s_appPrefs.getBytes(key, &tmp, sizeof(tmp)) == sizeof(tmp)) {
      tmp.room[SIG_MAX_ROOM] = 0;
      tmp.name[SIG_MAX_APPLIANCE] = 0;
      if (strcmp(tmp.room, room) == 0) {
        removeAppliance(tmp.room, tmp.name, false);
      }
    }
  }

  // Rewrite CSV without the deleted room.
  String csv;
  for (int i = 0; i < n; i++) {
    if (i == idx) continue;
    if (csv.length() > 0) csv += ',';
    csv += rooms[i];
  }
  s_prefs.putString("rooms", csv.c_str());
  Serial.printf("[store] removed room '%s' (remaining %d)\n", room, n - 1);
  return true;
}

int SignalStore::findApplianceSlot(const char* room, const char* name) const {
  const char* wantRoom = normRoom(room);
  uint8_t c = s_appPrefs.getUChar("count", 0);
  if (c > SIG_MAX_APPLIANCES) c = SIG_MAX_APPLIANCES;
  char key[8];
  ApplianceInfo tmp;
  for (int i = 0; i < (int)c; i++) {
    snprintf(key, sizeof(key), "p%d", i);
    if (s_appPrefs.getBytes(key, &tmp, sizeof(tmp)) == sizeof(tmp)) {
      if (strcmp(tmp.room, wantRoom) == 0 && strcmp(tmp.name, name) == 0) {
        return i;
      }
    }
  }
  return -1;
}

int SignalStore::listAppliances(ApplianceInfo* out, int max) const {
  uint8_t c = s_appPrefs.getUChar("count", 0);
  if (c > SIG_MAX_APPLIANCES) c = SIG_MAX_APPLIANCES;
  int written = 0;
  char key[8];
  for (int i = 0; i < (int)c && written < max; i++) {
    snprintf(key, sizeof(key), "p%d", i);
    if (s_appPrefs.getBytes(key, &out[written], sizeof(ApplianceInfo)) ==
        sizeof(ApplianceInfo)) {
      out[written].name[SIG_MAX_APPLIANCE] = 0;
      out[written].room[SIG_MAX_ROOM] = 0;
      written++;
    }
  }
  return written;
}

bool SignalStore::getAppliance(const char* room, const char* name,
                               ApplianceInfo& out) const {
  if (!name || !name[0]) return false;
  int slot = findApplianceSlot(room, name);
  if (slot < 0) return false;
  char key[8];
  snprintf(key, sizeof(key), "p%d", slot);
  if (s_appPrefs.getBytes(key, &out, sizeof(ApplianceInfo)) !=
      sizeof(ApplianceInfo)) {
    return false;
  }
  out.name[SIG_MAX_APPLIANCE] = 0;
  out.room[SIG_MAX_ROOM] = 0;
  return true;
}

bool SignalStore::saveAppliance(const ApplianceInfo& app) {
  const char* r = normRoom(app.room);
  size_t nl = strlen(app.name);
  size_t rl = strlen(r);
  if (nl == 0 || nl > SIG_MAX_APPLIANCE) return false;
  if (rl == 0 || rl > SIG_MAX_ROOM) return false;

  ApplianceInfo clean = {};
  strncpy(clean.name, app.name, SIG_MAX_APPLIANCE);
  strncpy(clean.room, r, SIG_MAX_ROOM);
  clean.freqMhz = app.freqMhz;
  clean.drateKb = app.drateKb;
  clean.mod     = app.mod <= 2 ? app.mod : 0;
  clean.devKhz  = app.devKhz > 0 ? app.devKhz : 25.0;

  int slot = findApplianceSlot(r, clean.name);
  bool isNew = (slot < 0);
  if (isNew) {
    uint8_t c = s_appPrefs.getUChar("count", 0);
    if (c >= SIG_MAX_APPLIANCES) return false;
    slot = c;
  }

  addRoom(r);
  char key[8];
  snprintf(key, sizeof(key), "p%d", slot);
  if (s_appPrefs.putBytes(key, &clean, sizeof(clean)) != sizeof(clean)) {
    return false;
  }
  if (isNew) s_appPrefs.putUChar("count", slot + 1);
  Serial.printf("[store] saved appliance '%s/%s' (%.2f MHz @ %.4f kB mod=%u)\n",
                clean.room, clean.name, clean.freqMhz, clean.drateKb,
                (unsigned)clean.mod);
  return true;
}

bool SignalStore::removeAppliance(const char* room, const char* name,
                                  bool deleteSignals) {
  const char* r = normRoom(room);
  int slot = findApplianceSlot(r, name);
  if (slot < 0) return false;

  if (deleteSignals) {
    for (int i = count() - 1; i >= 0; i--) {
      char key[8], m[SIG_MAX_ROOM + 1] = {0}, a[SIG_MAX_APPLIANCE + 1] = {0},
           sigName[SIG_MAX_NAME + 1] = {0};
      snprintf(key, sizeof(key), "m%d", i);
      s_prefs.getString(key, m, sizeof(m));
      snprintf(key, sizeof(key), "a%d", i);
      s_prefs.getString(key, a, sizeof(a));
      const char* slotRoom = m[0] ? m : SIG_DEFAULT_ROOM;
      if (strcmp(slotRoom, r) == 0 && strcmp(a, name) == 0) {
        snprintf(key, sizeof(key), "n%d", i);
        s_prefs.getString(key, sigName, sizeof(sigName));
        remove(sigName, slotRoom);
      }
    }
  }

  uint8_t c = s_appPrefs.getUChar("count", 0);
  if (c > SIG_MAX_APPLIANCES) c = SIG_MAX_APPLIANCES;
  char key[8];
  for (int i = slot; i < (int)c - 1; i++) {
    ApplianceInfo tmp;
    snprintf(key, sizeof(key), "p%d", i + 1);
    if (s_appPrefs.getBytes(key, &tmp, sizeof(tmp)) == sizeof(tmp)) {
      snprintf(key, sizeof(key), "p%d", i);
      s_appPrefs.putBytes(key, &tmp, sizeof(tmp));
    }
  }
  int last = (int)c - 1;
  snprintf(key, sizeof(key), "p%d", last);
  s_appPrefs.remove(key);
  s_appPrefs.putUChar("count", last);
  Serial.printf("[store] removed appliance '%s/%s'\n", r, name);
  return true;
}
