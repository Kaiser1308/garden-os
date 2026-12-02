#pragma once
// M5: durable storage building blocks. Host-testable; the ESP32 BlobStore (NVS/LittleFS) is a thin adapter.
//
// RedundantRecord: two slots (A/B) holding {magic, version, length, generation, CRC32, payload}. A save writes the slot
// that does NOT hold the newest valid copy, so a torn/interrupted write can only damage the older copy; load picks the
// highest valid generation. save() returns true only after BlobStore::write reported success (durable).
// Persisted bytes are a raw dump of POD structs guarded by a format version and sizeof check: a different build layout
// is rejected as Corrupt (fail closed), never reinterpreted. Cross-build migration is a future task.
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "Budget.h"
#include "Config.h"
#include "Safety.h"
#include "Scheduler.h"
namespace garden {

// write() true only when durable. A failed/torn write may leave the key partially written (the slot CRC catches it).
class BlobStore {
public:
    virtual ~BlobStore() = default;
    virtual bool read(const char* key, uint8_t* buf, size_t cap, size_t& len) = 0; // false = missing/unreadable
    virtual bool write(const char* key, const uint8_t* buf, size_t len) = 0;
};

uint32_t crc32(const uint8_t* data, size_t len);

constexpr size_t kMaxRecordPayload = 2048;
constexpr uint16_t kRecordVersion = 1;

class RedundantRecord {
public:
    // keyBase e.g. "cfg" -> slots "cfg.a", "cfg.b" (<= 11 chars for NVS).
    RedundantRecord(BlobStore& store, const char* keyBase, uint32_t magic) : store_(store), magic_(magic) {
        snprintf(keyA_, sizeof keyA_, "%s.a", keyBase); snprintf(keyB_, sizeof keyB_, "%s.b", keyBase);
    }
    // Ok: out filled. Empty: neither slot exists. Corrupt: something exists but nothing valid.
    LoadResult load(uint8_t* out, size_t cap, size_t& len);
    bool save(const uint8_t* data, size_t len);
    uint32_t generation() const { return gen_; }
private:
    BlobStore& store_; uint32_t magic_; char keyA_[16], keyB_[16];
    uint32_t gen_ = 0; int newest_ = -1; bool scanned_ = false; // newest_: 0=A, 1=B
    struct Slot { bool exists, valid; uint32_t gen; size_t len; };
    Slot inspect(const char* key, uint8_t* out, size_t cap);
};

template <class T> class DurableObject {
public:
    DurableObject(BlobStore& s, const char* key, uint32_t magic) : rec_(s, key, magic) {}
    LoadResult load(T& out) {
        uint8_t buf[sizeof(T) + 8]; size_t len = 0;
        const LoadResult r = rec_.load(buf, sizeof buf, len);
        if (r != LoadResult::Ok) return r;
        if (len != sizeof(T)) return LoadResult::Corrupt;
        memcpy(&out, buf, sizeof(T));
        return LoadResult::Ok;
    }
    bool save(const T& v) {
        uint8_t buf[sizeof(T)]; memcpy(buf, &v, sizeof(T));
        return rec_.save(buf, sizeof(T));
    }
    uint32_t generation() const { return rec_.generation(); }
private:
    RedundantRecord rec_;
};

// Adapters to the interfaces the rest of the firmware already uses.
class DurableConfigStorage : public ConfigStorage {
public:
    explicit DurableConfigStorage(BlobStore& s) : obj_(s, "cfg", 0x47434647u) {}
    bool save(const ConfigState& c) override { return obj_.save(c); }
    // Corrupt => caller must keep outputs locked and require explicit recovery (never auto-format).
    LoadResult load(ConfigState& c) { return obj_.load(c); }
private:
    DurableObject<ConfigState> obj_;
};
class DurableScheduleStorage : public ScheduleStorage {
public:
    explicit DurableScheduleStorage(BlobStore& s) : obj_(s, "sched", 0x47534348u) {}
    bool save(const ScheduleState& st) override { return obj_.save(st); }
    LoadResult load(ScheduleState& st) { return obj_.load(st); }
private:
    DurableObject<ScheduleState> obj_;
};
class DurableBudgetStore : public BudgetStore {
public:
    explicit DurableBudgetStore(BlobStore& s) : obj_(s, "bud", 0x47425547u) {}
    LoadResult load(BudgetRecord& r) override { return obj_.load(r); }
    bool save(const BudgetRecord& r) override { return obj_.save(r); }
private:
    DurableObject<BudgetRecord> obj_;
};
class DurableLockStore : public LockStore {
public:
    explicit DurableLockStore(BlobStore& s) : obj_(s, "lock", 0x474C4F43u) {}
    LoadResult load(bool& l) override { uint8_t v = 0; const LoadResult r = obj_.load(v); if (r == LoadResult::Ok) { if (v > 1) return LoadResult::Corrupt; l = v == 1; } return r; }
    bool save(bool l) override { return obj_.save(static_cast<uint8_t>(l ? 1 : 0)); }
private:
    DurableObject<uint8_t> obj_;
};
// Persists the counter BEFORE returning an ID, so IDs are never reused across reboots (a failed save burns nothing
// visible but the caller gets false). Unreadable store => exhausted (fail closed).
class DurableIdAllocator : public IdAllocator {
public:
    explicit DurableIdAllocator(BlobStore& s) : obj_(s, "ids", 0x47494453u) {}
    void begin() { Counters c; const LoadResult r = obj_.load(c); ok_ = r != LoadResult::Corrupt; if (r == LoadResult::Ok) c_ = c; }
    bool next(IdKind kind, uint32_t& out) override;
private:
    struct Counters { uint32_t v[2]; };
    DurableObject<Counters> obj_; Counters c_{{0, 0}}; bool ok_ = false;
};
}
