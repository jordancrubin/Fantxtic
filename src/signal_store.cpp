/*
signal_store.cpp - Fantxtic
NVS-backed multi-room RF signal, appliance, and room persistence.
https://www.youtube.com/@rubin-tech
2026 Jordan Rubin.
*/
#include "signal_store.h"
#include <Preferences.h>
#include <nvs.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <memory>

static Preferences s_prefs;
static Preferences s_appPrefs;
static SemaphoreHandle_t s_storeMutex = nullptr;

namespace {
struct StoreLock {
  StoreLock() {
    if (s_storeMutex) xSemaphoreTakeRecursive(s_storeMutex, portMAX_DELAY);
  }
  ~StoreLock() {
    if (s_storeMutex) xSemaphoreGiveRecursive(s_storeMutex);
  }
};

constexpr uint8_t PACK_MAGIC = 0xF2;
constexpr uint8_t PACK_FLAG_NIBRLE = 0x01;
constexpr size_t  PACK_HDR_LEN = 8;

struct SignalRecord {
  char name[SIG_MAX_NAME + 1];
  char room[SIG_MAX_ROOM + 1];
  char appliance[SIG_MAX_APPLIANCE + 1];
  uint8_t repeats;
  size_t len;
  uint8_t data[RF_MAX_PACKET_LEN];
};

// Lossless nibble-level bit-run encoder: alternating runs of 0/1 bits packed
// 2 nibbles/byte (nibble 1..14 = run len; 15 + 2 nibbles = 15..269; 0 = zero
// run to split runs > 269). Cuts OOK remote captures by ~40-50%.
size_t nibRleEncode(const uint8_t* in, size_t inLen, uint8_t* out,
                    size_t outCap) {
  if (inLen == 0 || outCap == 0) return 0;
  size_t nibCount = 0;
  auto pushNib = [&](uint8_t v) -> bool {
    size_t bi = nibCount >> 1;
    if (bi >= outCap) return false;
    if ((nibCount & 1) == 0) {
      out[bi] = (uint8_t)((v & 0x0F) << 4);
    }
    else {
      out[bi] |= (uint8_t)(v & 0x0F);
    }
    nibCount++;
    return true;
  };

  auto getBit = [&](size_t idx) -> uint8_t {
    return (in[idx >> 3] >> (7 - (idx & 7))) & 1;
  };

  size_t totalBits = inLen * 8;
  uint8_t firstBit = getBit(0);
  if (!pushNib(firstBit)) return 0;

  size_t i = 0;
  while (i < totalBits) {
    uint8_t cur = getBit(i);
    size_t j = i + 1;
    while (j < totalBits && getBit(j) == cur) j++;
    size_t r = j - i;
    while (r > 0) {
      size_t chunk = r > 269 ? 269 : r;
      if (chunk <= 14) {
        if (!pushNib((uint8_t)chunk)) return 0;
      }
      else {
        uint8_t v = (uint8_t)(chunk - 15);
        if (!pushNib(15)) return 0;
        if (!pushNib((v >> 4) & 0x0F)) return 0;
        if (!pushNib(v & 0x0F)) return 0;
      }
      r -= chunk;
      if (r > 0) {
        if (!pushNib(0)) return 0;
      }
    }
    i = j;
  }
  return (nibCount + 1) >> 1;
}

bool nibRleDecode(const uint8_t* in, size_t inLen, uint8_t* out,
                  size_t origLen) {
  if (inLen == 0 || origLen == 0 || origLen > RF_MAX_PACKET_LEN) return false;
  memset(out, 0, origLen);
  size_t maxNibs = inLen * 2;
  size_t nibIdx = 0;
  auto readNib = [&](uint8_t& v) -> bool {
    if (nibIdx >= maxNibs) return false;
    uint8_t b = in[nibIdx >> 1];
    v = (nibIdx & 1) == 0 ? ((b >> 4) & 0x0F) : (b & 0x0F);
    nibIdx++;
    return true;
  };

  uint8_t cur = 0;
  if (!readNib(cur)) return false;
  cur &= 1;

  size_t totalBits = origLen * 8;
  size_t pos = 0;
  while (pos < totalBits) {
    uint8_t c = 0;
    if (!readNib(c)) return false;
    size_t run = c;
    if (c == 15) {
      uint8_t h = 0, l = 0;
      if (!readNib(h) || !readNib(l)) return false;
      run = 15 + (((size_t)h << 4) | (size_t)l);
    }
    if (pos + run > totalBits) return false;
    if (cur == 1) {
      for (size_t k = 0; k < run; k++) {
        size_t idx = pos + k;
        out[idx >> 3] |= (uint8_t)(1u << (7 - (idx & 7)));
      }
    }
    pos += run;
    cur ^= 1;
  }
  return pos == totalBits;
}

bool readLegacySlot(int slot, SignalRecord& rec) {
  memset(&rec, 0, sizeof(rec));
  char key[8];
  snprintf(key, sizeof(key), "n%d", slot);
  if (!s_prefs.isKey(key)) return false;
  s_prefs.getString(key, rec.name, sizeof(rec.name));

  snprintf(key, sizeof(key), "m%d", slot);
  if (s_prefs.isKey(key)) {
    s_prefs.getString(key, rec.room, sizeof(rec.room));
  }
  if (!rec.room[0]) {
    strncpy(rec.room, SIG_DEFAULT_ROOM, sizeof(rec.room) - 1);
  }

  snprintf(key, sizeof(key), "a%d", slot);
  if (s_prefs.isKey(key)) {
    s_prefs.getString(key, rec.appliance, sizeof(rec.appliance));
  }

  snprintf(key, sizeof(key), "r%d", slot);
  rec.repeats = s_prefs.getUChar(key, RF_DEFAULT_REPEATS);

  snprintf(key, sizeof(key), "d%d", slot);
  rec.len = s_prefs.getBytes(key, rec.data, sizeof(rec.data));
  return rec.name[0] != 0 && rec.len > 0;
}

void removeLegacyKeys(int slot) {
  char key[8];
  snprintf(key, sizeof(key), "d%d", slot); s_prefs.remove(key);
  snprintf(key, sizeof(key), "n%d", slot); s_prefs.remove(key);
  snprintf(key, sizeof(key), "m%d", slot); s_prefs.remove(key);
  snprintf(key, sizeof(key), "a%d", slot); s_prefs.remove(key);
  snprintf(key, sizeof(key), "r%d", slot); s_prefs.remove(key);
}

bool readSlot(int slot, SignalRecord& rec, bool needData = true) {
  memset(&rec, 0, sizeof(rec));
  char key[8];
  snprintf(key, sizeof(key), "s%d", slot);
  size_t blobLen = s_prefs.getBytesLength(key);
  if (blobLen >= PACK_HDR_LEN) {
    std::unique_ptr<uint8_t[]> buf(new uint8_t[blobLen]);
    if (!buf) return false;
    if (s_prefs.getBytes(key, buf.get(), blobLen) != blobLen) return false;
    if (buf[0] != PACK_MAGIC) return false;
    uint8_t flags = buf[1];
    rec.repeats = buf[2] ? buf[2] : RF_DEFAULT_REPEATS;
    uint8_t nLen = buf[3];
    uint8_t rLen = buf[4];
    uint8_t aLen = buf[5];
    uint16_t origLen = (uint16_t)buf[6] | ((uint16_t)buf[7] << 8);
    if (nLen == 0 || nLen > SIG_MAX_NAME || rLen > SIG_MAX_ROOM ||
        aLen > SIG_MAX_APPLIANCE || origLen == 0 || origLen > RF_MAX_PACKET_LEN) {
      return false;
    }
    size_t hdrTotal = PACK_HDR_LEN + nLen + rLen + aLen;
    if (blobLen < hdrTotal) return false;
    memcpy(rec.name, buf.get() + PACK_HDR_LEN, nLen);
    rec.name[nLen] = 0;
    if (rLen > 0) {
      memcpy(rec.room, buf.get() + PACK_HDR_LEN + nLen, rLen);
      rec.room[rLen] = 0;
    }
    else {
      strncpy(rec.room, SIG_DEFAULT_ROOM, sizeof(rec.room) - 1);
    }
    if (aLen > 0) {
      memcpy(rec.appliance, buf.get() + PACK_HDR_LEN + nLen + rLen, aLen);
      rec.appliance[aLen] = 0;
    }
    rec.len = origLen;
    if (!needData) return true;

    const uint8_t* payload = buf.get() + hdrTotal;
    size_t payLen = blobLen - hdrTotal;
    if ((flags & PACK_FLAG_NIBRLE) != 0) {
      return nibRleDecode(payload, payLen, rec.data, origLen);
    }
    else {
      if (payLen != origLen) return false;
      memcpy(rec.data, payload, origLen);
      return true;
    }
  }
  return readLegacySlot(slot, rec);
}

bool writeSlot(int slot, const SignalRecord& rec) {
  size_t nLen = strlen(rec.name);
  size_t rLen = strlen(rec.room);
  size_t aLen = strlen(rec.appliance);
  if (nLen == 0 || nLen > SIG_MAX_NAME || rLen == 0 || rLen > SIG_MAX_ROOM ||
      aLen > SIG_MAX_APPLIANCE || rec.len == 0 || rec.len > RF_MAX_PACKET_LEN) {
    return false;
  }

  uint8_t flags = 0;
  std::unique_ptr<uint8_t[]> enc(new uint8_t[RF_MAX_PACKET_LEN]);
  const uint8_t* payload = rec.data;
  size_t payLen = rec.len;
  if (enc) {
    size_t elen = nibRleEncode(rec.data, rec.len, enc.get(), RF_MAX_PACKET_LEN);
    if (elen > 0 && elen < rec.len) {
      // Self-verify round-trip before storing compressed bytes.
      std::unique_ptr<uint8_t[]> check(new uint8_t[RF_MAX_PACKET_LEN]);
      if (check && nibRleDecode(enc.get(), elen, check.get(), rec.len) &&
          memcmp(check.get(), rec.data, rec.len) == 0) {
        flags = PACK_FLAG_NIBRLE;
        payload = enc.get();
        payLen = elen;
      }
    }
  }

  size_t total = PACK_HDR_LEN + nLen + rLen + aLen + payLen;
  std::unique_ptr<uint8_t[]> blob(new uint8_t[total]);
  if (!blob) return false;
  blob[0] = PACK_MAGIC;
  blob[1] = flags;
  blob[2] = rec.repeats ? rec.repeats : RF_DEFAULT_REPEATS;
  blob[3] = (uint8_t)nLen;
  blob[4] = (uint8_t)rLen;
  blob[5] = (uint8_t)aLen;
  blob[6] = (uint8_t)(rec.len & 0xFF);
  blob[7] = (uint8_t)((rec.len >> 8) & 0xFF);
  size_t off = PACK_HDR_LEN;
  memcpy(blob.get() + off, rec.name, nLen); off += nLen;
  memcpy(blob.get() + off, rec.room, rLen); off += rLen;
  if (aLen > 0) {
    memcpy(blob.get() + off, rec.appliance, aLen);
    off += aLen;
  }
  memcpy(blob.get() + off, payload, payLen);

  char key[8];
  snprintf(key, sizeof(key), "s%d", slot);
  return s_prefs.putBytes(key, blob.get(), total) == total;
}

void normAppliancePower(ApplianceInfo& app) {
  if (!app.txPowerSet) {
    app.txPower = 10;
    app.txPowerSet = 1;
  }
}
}  // namespace

const char* SignalStore::normRoom(const char* room) {
  return (room && room[0]) ? room : SIG_DEFAULT_ROOM;
}

bool SignalStore::nvsStats(size_t& usedEntries, size_t& totalEntries) {
  nvs_stats_t st = {};
  if (nvs_get_stats(nullptr, &st) != ESP_OK) return false;
  usedEntries = st.used_entries;
  totalEntries = st.total_entries;
  return true;
}

bool SignalStore::begin() {
  if (!s_storeMutex) {
    s_storeMutex = xSemaphoreCreateRecursiveMutex();
  }
  StoreLock lock;
  if (!s_prefs.begin("signals", false)) {
    Serial.println("[store] failed to open NVS namespace 'signals'");
    return false;
  }
  if (!s_appPrefs.begin("appliances", false)) {
    Serial.println("[store] failed to open NVS namespace 'appliances'");
    return false;
  }

  // Migrate any legacy 5-key signals (n/m/a/d/r) into compact single-blob s<i>
  // records one slot at a time (freeing the 15 legacy entries before writing
  // the ~7 packed entries so even a 100%-full NVS migrates cleanly).
  int c = count();
  int migrated = 0;
  std::unique_ptr<SignalRecord> rec(new SignalRecord());
  if (rec) {
    for (int i = 0; i < c; i++) {
      char skey[8];
      snprintf(skey, sizeof(skey), "s%d", i);
      if (s_prefs.isKey(skey)) continue;
      if (readLegacySlot(i, *rec)) {
        removeLegacyKeys(i);
        if (writeSlot(i, *rec)) {
          migrated++;
        }
        else {
          Serial.printf("[store] migration write failed for slot %d\n", i);
        }
      }
    }
  }
  if (migrated > 0) {
    Serial.printf("[store] migrated %d signal(s) to compact packed storage\n",
                  migrated);
  }

  size_t used = 0, total = 0;
  if (nvsStats(used, total)) {
    Serial.printf("[store] %d signal(s), %d appliance(s), NVS %u/%u entries\n",
                  c, (int)s_appPrefs.getUChar("count", 0),
                  (unsigned)used, (unsigned)total);
  }
  else {
    Serial.printf("[store] %d signal(s), %d appliance(s) stored\n",
                  c, (int)s_appPrefs.getUChar("count", 0));
  }
  return true;
}

int SignalStore::count() const {
  StoreLock lock;
  uint8_t c = s_prefs.getUChar("count", 0);
  return c > SIG_MAX_COUNT ? SIG_MAX_COUNT : c;
}

int SignalStore::findSlot(const char* name, const char* room) const {
  const char* wantRoom = normRoom(room);
  std::unique_ptr<SignalRecord> rec(new SignalRecord());
  if (!rec) return -1;
  int c = count();
  for (int i = 0; i < c; i++) {
    if (readSlot(i, *rec, false)) {
      if (strcmp(rec->name, name) == 0 && strcmp(rec->room, wantRoom) == 0) {
        return i;
      }
    }
  }
  return -1;
}

int SignalStore::list(SignalInfo* out, int max) const {
  StoreLock lock;
  int c = count();
  if (c > max) c = max;
  std::unique_ptr<SignalRecord> rec(new SignalRecord());
  if (!rec) return 0;
  int written = 0;
  for (int i = 0; i < c; i++) {
    if (readSlot(i, *rec, false)) {
      strncpy(out[written].name, rec->name, SIG_MAX_NAME);
      out[written].name[SIG_MAX_NAME] = 0;
      strncpy(out[written].room, rec->room, SIG_MAX_ROOM);
      out[written].room[SIG_MAX_ROOM] = 0;
      strncpy(out[written].appliance, rec->appliance, SIG_MAX_APPLIANCE);
      out[written].appliance[SIG_MAX_APPLIANCE] = 0;
      out[written].len = rec->len;
      out[written].repeats = rec->repeats;
      written++;
    }
  }
  return written;
}

bool SignalStore::get(const char* name, uint8_t* data, size_t maxLen,
                      size_t& outLen, uint8_t& repeats,
                      const char* room,
                      char* outAppliance, size_t outApplianceSize) const {
  StoreLock lock;
  int slot = findSlot(name, room);
  if (slot < 0) return false;
  std::unique_ptr<SignalRecord> rec(new SignalRecord());
  if (!rec || !readSlot(slot, *rec, true)) return false;
  if (rec->len == 0 || rec->len > maxLen) return false;
  memcpy(data, rec->data, rec->len);
  outLen = rec->len;
  repeats = rec->repeats;
  if (outAppliance && outApplianceSize > 0) {
    strncpy(outAppliance, rec->appliance, outApplianceSize - 1);
    outAppliance[outApplianceSize - 1] = 0;
  }
  return true;
}

bool SignalStore::save(const char* name, const uint8_t* data, size_t len,
                       uint8_t repeats, const char* room,
                       const char* appliance) {
  StoreLock lock;
  lastErr_[0] = 0;
  const char* r = normRoom(room);
  const char* app = appliance ? appliance : "";
  size_t nl = strlen(name);
  size_t rl = strlen(r);
  size_t al = strlen(app);
  if (nl == 0 || nl > SIG_MAX_NAME) {
    strncpy(lastErr_, "name must be 1-16 chars", sizeof(lastErr_) - 1);
    return false;
  }
  if (rl == 0 || rl > SIG_MAX_ROOM) {
    strncpy(lastErr_, "invalid room name", sizeof(lastErr_) - 1);
    return false;
  }
  if (al > SIG_MAX_APPLIANCE) {
    strncpy(lastErr_, "invalid appliance name", sizeof(lastErr_) - 1);
    return false;
  }
  if (len == 0 || len > RF_MAX_PACKET_LEN) {
    strncpy(lastErr_, "empty or oversized capture", sizeof(lastErr_) - 1);
    return false;
  }
  if (repeats == 0 || repeats > SIG_MAX_REPEATS) repeats = RF_DEFAULT_REPEATS;

  int slot = findSlot(name, r);
  bool isNew = (slot < 0);
  if (isNew) {
    slot = count();
    if (slot >= SIG_MAX_COUNT) {
      strncpy(lastErr_, "max signals reached (48)", sizeof(lastErr_) - 1);
      Serial.println("[store] full — delete a signal first");
      return false;
    }
  }

  std::unique_ptr<SignalRecord> rec(new SignalRecord());
  if (!rec) {
    strncpy(lastErr_, "out of memory", sizeof(lastErr_) - 1);
    return false;
  }
  memset(rec.get(), 0, sizeof(SignalRecord));
  strncpy(rec->name, name, SIG_MAX_NAME);
  strncpy(rec->room, r, SIG_MAX_ROOM);
  strncpy(rec->appliance, app, SIG_MAX_APPLIANCE);
  rec->repeats = repeats;
  rec->len = len;
  memcpy(rec->data, data, len);

  if (!writeSlot(slot, *rec)) {
    strncpy(lastErr_, "NVS storage full — delete unused signals",
            sizeof(lastErr_) - 1);
    Serial.println("[store] NVS write failed (storage full)");
    return false;
  }
  removeLegacyKeys(slot);
  addRoom(r);
  if (isNew) s_prefs.putUChar("count", slot + 1);
  Serial.printf("[store] saved '%s/%s/%s' (%u bytes, x%u) in slot %d\n", r,
                app[0] ? app : "-", name, (unsigned)len, repeats, slot);
  return true;
}

bool SignalStore::setRepeats(const char* name, uint8_t repeats,
                             const char* room) {
  StoreLock lock;
  int slot = findSlot(name, room);
  if (slot < 0) return false;
  if (repeats == 0 || repeats > SIG_MAX_REPEATS) return false;
  std::unique_ptr<SignalRecord> rec(new SignalRecord());
  if (!rec || !readSlot(slot, *rec, true)) return false;
  rec->repeats = repeats;
  if (!writeSlot(slot, *rec)) return false;
  Serial.printf("[store] updated '%s/%s' repeats -> x%u\n", normRoom(room),
                name, repeats);
  return true;
}

bool SignalStore::exists(const char* name, const char* room) const {
  StoreLock lock;
  return findSlot(name, room) >= 0;
}

bool SignalStore::rename(const char* oldName, const char* oldRoom,
                         const char* newName, const char* newRoom,
                         const char* newAppliance) {
  StoreLock lock;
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

  std::unique_ptr<SignalRecord> rec(new SignalRecord());
  if (!rec || !readSlot(slot, *rec, true)) return false;
  memset(rec->name, 0, sizeof(rec->name));
  strncpy(rec->name, newName, SIG_MAX_NAME);
  memset(rec->room, 0, sizeof(rec->room));
  strncpy(rec->room, nroom, SIG_MAX_ROOM);
  if (newAppliance != nullptr) {
    memset(rec->appliance, 0, sizeof(rec->appliance));
    strncpy(rec->appliance, newAppliance, SIG_MAX_APPLIANCE);
  }
  if (!writeSlot(slot, *rec)) return false;
  addRoom(nroom);
  Serial.printf("[store] renamed '%s/%s' -> '%s/%s' (app='%s', slot %d)\n",
                oroom, oldName, nroom, newName,
                newAppliance ? newAppliance : "(unchanged)", slot);
  return true;
}

bool SignalStore::remove(const char* name, const char* room) {
  StoreLock lock;
  int slot = findSlot(name, room);
  if (slot < 0) return false;
  int c = count();

  char key[8];
  std::unique_ptr<SignalRecord> rec(new SignalRecord());
  for (int i = slot; i < c - 1; i++) {
    snprintf(key, sizeof(key), "s%d", i + 1);
    size_t bl = s_prefs.getBytesLength(key);
    if (bl >= PACK_HDR_LEN) {
      std::unique_ptr<uint8_t[]> buf(new uint8_t[bl]);
      if (buf && s_prefs.getBytes(key, buf.get(), bl) == bl) {
        snprintf(key, sizeof(key), "s%d", i);
        s_prefs.putBytes(key, buf.get(), bl);
        removeLegacyKeys(i);
      }
    }
    else if (rec && readLegacySlot(i + 1, *rec)) {
      writeSlot(i, *rec);
      removeLegacyKeys(i);
    }
  }

  int last = c - 1;
  snprintf(key, sizeof(key), "s%d", last);
  s_prefs.remove(key);
  removeLegacyKeys(last);
  s_prefs.putUChar("count", last);
  Serial.printf("[store] removed '%s/%s'\n", normRoom(room), name);
  return true;
}

int SignalStore::listRooms(char out[][SIG_MAX_ROOM + 1], int max) const {
  StoreLock lock;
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
  if (s_prefs.isKey("rooms")) {
    s_prefs.getString("rooms", csv, sizeof(csv));
  }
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
  std::unique_ptr<SignalRecord> rec(new SignalRecord());
  if (rec) {
    for (int i = 0; i < c && n < max; i++) {
      if (readSlot(i, *rec, false) && rec->room[0]) {
        pushUnique(rec->room);
      }
    }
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

  return n;
}

bool SignalStore::addRoom(const char* room) {
  StoreLock lock;
  if (!room || !room[0] || strlen(room) > SIG_MAX_ROOM) return false;
  if (strchr(room, ',') != nullptr) return false;

  char rooms[SIG_MAX_ROOMS][SIG_MAX_ROOM + 1];
  int n = listRooms(rooms, SIG_MAX_ROOMS);
  for (int i = 0; i < n; i++) {
    if (strcasecmp(rooms[i], room) == 0) return true;  // already exists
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
  StoreLock lock;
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
  if (idx < 0) return false;

  // Remove all signals in this room.
  std::unique_ptr<SignalRecord> rec(new SignalRecord());
  if (rec) {
    for (int i = count() - 1; i >= 0; i--) {
      if (readSlot(i, *rec, false) && strcmp(rec->room, room) == 0) {
        remove(rec->name, rec->room);
      }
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
      tmp.room[SIG_MAX_ROOM] = 0;
      tmp.name[SIG_MAX_APPLIANCE] = 0;
      if (strcmp(tmp.room, wantRoom) == 0 &&
          strcasecmp(tmp.name, name) == 0) {
        return i;
      }
    }
  }
  return -1;
}

int SignalStore::listAppliances(ApplianceInfo* out, int max) const {
  StoreLock lock;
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
      normAppliancePower(out[written]);
      written++;
    }
  }
  return written;
}

bool SignalStore::getAppliance(const char* room, const char* name,
                               ApplianceInfo& out) const {
  StoreLock lock;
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
  normAppliancePower(out);
  return true;
}

bool SignalStore::applianceExists(const char* room, const char* name) const {
  StoreLock lock;
  if (!name || !name[0]) return false;
  return findApplianceSlot(room, name) >= 0;
}

int SignalStore::countApplianceSignals(const char* room,
                                       const char* name) const {
  StoreLock lock;
  if (!name || !name[0]) return 0;
  const char* r = normRoom(room);
  int c = count();
  int found = 0;
  std::unique_ptr<SignalRecord> rec(new SignalRecord());
  if (!rec) return 0;
  for (int i = 0; i < c; i++) {
    if (readSlot(i, *rec, false) && strcmp(rec->room, r) == 0 &&
        strcasecmp(rec->appliance, name) == 0) {
      found++;
    }
  }
  return found;
}

bool SignalStore::saveAppliance(const ApplianceInfo& app, bool allowOverwrite) {
  StoreLock lock;
  const char* r = normRoom(app.room);
  size_t nl = strlen(app.name);
  size_t rl = strlen(r);
  if (nl == 0 || nl > SIG_MAX_APPLIANCE) return false;
  if (rl == 0 || rl > SIG_MAX_ROOM) return false;

  ApplianceInfo clean = {};
  strncpy(clean.name, app.name, SIG_MAX_APPLIANCE);
  strncpy(clean.room, r, SIG_MAX_ROOM);
  clean.freqMhz    = app.freqMhz;
  clean.drateKb    = app.drateKb;
  clean.mod        = app.mod <= 2 ? app.mod : 0;
  clean.txPower    = app.txPowerSet ? app.txPower : 10;
  clean.txPowerSet = 1;
  clean.devKhz     = app.devKhz > 0 ? app.devKhz : 25.0;

  int slot = findApplianceSlot(r, clean.name);
  bool isNew = (slot < 0);
  if (!isNew && !allowOverwrite) {
    return false;
  }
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

bool SignalStore::updateAppliance(const char* room, const char* oldName,
                                  const ApplianceInfo& updated) {
  StoreLock lock;
  const char* r = normRoom(room);
  if (!oldName || !oldName[0]) return false;
  size_t nl = strlen(updated.name);
  if (nl == 0 || nl > SIG_MAX_APPLIANCE) return false;

  int slot = findApplianceSlot(r, oldName);
  if (slot < 0) return false;
  int conflict = findApplianceSlot(r, updated.name);
  if (conflict >= 0 && conflict != slot) return false;

  char key[8];
  ApplianceInfo prev = {};
  snprintf(key, sizeof(key), "p%d", slot);
  if (s_appPrefs.getBytes(key, &prev, sizeof(prev)) != sizeof(prev)) {
    return false;
  }
  prev.name[SIG_MAX_APPLIANCE] = 0;

  ApplianceInfo clean = {};
  strncpy(clean.name, updated.name, SIG_MAX_APPLIANCE);
  strncpy(clean.room, r, SIG_MAX_ROOM);
  clean.freqMhz    = updated.freqMhz;
  clean.drateKb    = updated.drateKb;
  clean.mod        = updated.mod <= 2 ? updated.mod : 0;
  clean.txPower    = updated.txPowerSet ? updated.txPower : 10;
  clean.txPowerSet = 1;
  clean.devKhz     = updated.devKhz > 0 ? updated.devKhz : 25.0;

  if (s_appPrefs.putBytes(key, &clean, sizeof(clean)) != sizeof(clean)) {
    return false;
  }

  if (strcmp(prev.name, clean.name) != 0) {
    int c = count();
    std::unique_ptr<SignalRecord> rec(new SignalRecord());
    if (rec) {
      for (int i = 0; i < c; i++) {
        if (readSlot(i, *rec, true) && strcmp(rec->room, r) == 0 &&
            strcasecmp(rec->appliance, prev.name) == 0) {
          memset(rec->appliance, 0, sizeof(rec->appliance));
          strncpy(rec->appliance, clean.name, SIG_MAX_APPLIANCE);
          writeSlot(i, *rec);
        }
      }
    }
  }
  Serial.printf("[store] updated appliance '%s/%s' -> '%s' (%.2f MHz @ %.4f kB mod=%u tx=%d dBm)\n",
                r, prev.name, clean.name, clean.freqMhz, clean.drateKb,
                (unsigned)clean.mod, (int)clean.txPower);
  return true;
}

bool SignalStore::renameAppliance(const char* room, const char* oldName,
                                  const char* newName) {
  StoreLock lock;
  ApplianceInfo cur;
  if (!getAppliance(room, oldName, cur)) return false;
  memset(cur.name, 0, sizeof(cur.name));
  strncpy(cur.name, newName, SIG_MAX_APPLIANCE);
  return updateAppliance(room, oldName, cur);
}

bool SignalStore::removeAppliance(const char* room, const char* name,
                                  bool deleteSignals) {
  StoreLock lock;
  const char* r = normRoom(room);
  int slot = findApplianceSlot(r, name);
  if (slot < 0) return false;

  if (deleteSignals) {
    std::unique_ptr<SignalRecord> rec(new SignalRecord());
    if (rec) {
      for (int i = count() - 1; i >= 0; i--) {
        if (readSlot(i, *rec, false) && strcmp(rec->room, r) == 0 &&
            strcasecmp(rec->appliance, name) == 0) {
          remove(rec->name, rec->room);
        }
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
