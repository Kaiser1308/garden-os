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

// NotFound = the key was never written. Everything else that is not a full read (I/O error, oversize, store not open) is Error.
enum class ReadResult : uint8_t { Ok, NotFound, Error };
// write() true only when durable. A failed/torn write may leave the key partially written (the slot CRC catches it).
class BlobStore {
public:
    virtual ~BlobStore() = default;
    virtual ReadResult read(const char* key, uint8_t* buf, size_t cap, size_t& len) = 0;
    virtual bool write(const char* key, const uint8_t* buf, size_t len) = 0;
};

uint32_t crc32(const uint8_t* data, size_t len);

constexpr size_t kMaxRecordPayload = 2048;
constexpr uint16_t kRecordVersion = 1;

class RedundantRecord {
public:
    // keyBase e.g. "cfg" -> slots "cfg.a", "cfg.b" (<= 11 chars for NVS).
    RedundantRecord(BlobStore& store, const char* keyBase, uint32_t magic, const char* head = nullptr) : store_(store), magic_(magic), head_(head) {
        snprintf(keyA_, sizeof keyA_, "%s.a", keyBase); snprintf(keyB_, sizeof keyB_, "%s.b", keyBase);
    }
    // Ok: out filled. Empty: neither slot exists. Corrupt: something exists but nothing valid, or a copy could not be read
    // (it may be newer than the readable one). A copy with a bad CRC (torn write) falls back to the other copy.
    LoadResult load(uint8_t* out, size_t cap, size_t& len);
    bool save(const uint8_t* data, size_t len);
    uint32_t generation() const { return gen_; }
    bool damaged() const { return bad_[0] || bad_[1]; } // last load saw a copy that exists but is not valid
private:
    BlobStore& store_; uint32_t magic_; char keyA_[16], keyB_[16];
    const char* head_; // optional independent commit proof for executable snapshots
    uint32_t gen_ = 0; int newest_ = -1; bool scanned_ = false; // newest_: 0=A, 1=B
    bool bad_[2] = {false, false};
    struct Slot { bool exists, valid, unreadable; uint32_t gen; size_t len; };
    Slot inspect(const char* key, uint8_t* image);
    LoadResult scan(uint8_t* out, size_t cap, size_t& len);
};

template <class T> class DurableObject {
public:
    DurableObject(BlobStore& s, const char* key, uint32_t magic, const char* head = nullptr) : rec_(s, key, magic, head) {}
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
    bool damaged() const { return rec_.damaged(); }
private:
    RedundantRecord rec_;
};

template <> inline LoadResult DurableObject<ConfigState>::load(ConfigState& c) {
    static_assert(sizeof(ConfigState) <= kMaxRecordPayload, "config exceeds NVS record");
    // Old snapshots are the exact prefix ending after revision. Never accept
    // an intermediate length. Migration is deferred until a successful edit.
    ConfigState candidate{};
    size_t len = 0;
    LoadResult r = rec_.load(reinterpret_cast<uint8_t*>(&candidate), sizeof candidate, len);
    if (r == LoadResult::Ok) {
        if (len == offsetof(ConfigState, deviceName) || len == sizeof candidate) c = candidate;
        else r = LoadResult::Corrupt;
    }
    return r;
}

// Adapters to the interfaces the rest of the firmware already uses.
class DurableConfigStorage : public ConfigStorage {
public:
    explicit DurableConfigStorage(BlobStore& s) : obj_(s, "cfg", 0x47434647u, "cfg.head") {}
    void blockWrites() { blocked_ = true; }
    bool save(const ConfigState& c) override { return !blocked_ && obj_.save(c); }
    // Corrupt => caller must keep outputs locked and require explicit recovery (never auto-format). Saves are refused until a
    // load succeeds: the config in RAM is then empty and would replace the real one.
    LoadResult load(ConfigState& c) { const LoadResult r = obj_.load(c); blocked_ = r == LoadResult::Corrupt; return r; }
private:
    bool blocked_ = false;
    DurableObject<ConfigState> obj_;
};
// An independent NVS key records the safety-critical value expected after a
// save. Write it first: a cut between commits can lock, never authorize replay.
// Absence is allowed for pre-upgrade records. Never repair on a mismatch.
class HistoryCheck {
public:
    HistoryCheck(BlobStore& store, const char* key) : store_(store), key_(key) {}
    bool matches(bool present, uint64_t expected) {
        uint64_t saved = 0;
        size_t len = 0;
        const ReadResult r = store_.read(key_, reinterpret_cast<uint8_t*>(&saved), sizeof saved, len);
        if (r == ReadResult::NotFound) return !present || record(expected);
        return present && r == ReadResult::Ok && len == sizeof saved && saved == expected;
    }
    bool record(uint64_t value) {
        return store_.write(key_, reinterpret_cast<const uint8_t*>(&value), sizeof value);
    }
private:
    BlobStore& store_;
    const char* key_;
};

class DurableScheduleStorage : public ScheduleStorage {
public:
    void blockWrites() { blocked_ = true; }
    explicit DurableScheduleStorage(BlobStore& s) : obj_(s, "sched", 0x47534348u, "sched.head"), history_(s, "sched.mark") {}
    bool save(const ScheduleState& st) override {
        return !blocked_ && (!st.markerValid || history_.record(st.marker)) && obj_.save(st);
    }
    LoadResult load(ScheduleState& st) {
        const LoadResult r = obj_.load(st);
        const bool marked = r == LoadResult::Ok && st.markerValid;
        blocked_ = r == LoadResult::Corrupt || !history_.matches(marked, marked ? st.marker : 0);
        return blocked_ ? LoadResult::Corrupt : r;
    }
private:
    bool blocked_ = false;
    DurableObject<ScheduleState> obj_;
    HistoryCheck history_;
};
class DurableBudgetStore : public BudgetStore {
public:
    explicit DurableBudgetStore(BlobStore& s) : obj_(s, "bud", 0x47425547u), history_(s, "bud.check") {}
    LoadResult load(BudgetRecord& r) override {
        const LoadResult result = obj_.load(r);
        // Falling back to an older copy could refund an interrupted run.
        if (obj_.damaged() || result == LoadResult::Corrupt) return LoadResult::Corrupt;
        const bool present = result == LoadResult::Ok;
        return history_.matches(present, present ? checksum(r) : 0) ? result : LoadResult::Corrupt;
    }
    bool save(const BudgetRecord& r) override { return history_.record(checksum(r)) && obj_.save(r); }
private:
    static uint32_t checksum(const BudgetRecord& r) {
        return crc32(reinterpret_cast<const uint8_t*>(&r), sizeof r);
    }
    DurableObject<BudgetRecord> obj_;
    HistoryCheck history_;
};
// Stricter than the others: the older copy may say "not locked", so any damaged copy blocks recovery until a clean boot reads a valid store.
class DurableLockStore : public LockStore {
public:
    explicit DurableLockStore(BlobStore& s) : obj_(s, "lock", 0x474C4F43u) {}
    LoadResult load(bool& l) override { uint8_t v = 0; const LoadResult r = obj_.load(v); if (r == LoadResult::Ok) { if (v > 1 || obj_.damaged()) return LoadResult::Corrupt; l = v == 1; } return r; }
    bool save(bool l) override { return obj_.save(static_cast<uint8_t>(l ? 1 : 0)); }
private:
    DurableObject<uint8_t> obj_;
};
// Persists the counter BEFORE returning an ID, so IDs are never reused across reboots (a failed save burns nothing
// visible but the caller gets false). Unreadable store => exhausted (fail closed).
class DurableIdAllocator : public IdAllocator {
public:
    explicit DurableIdAllocator(BlobStore& s)
        : obj_(s, "ids", 0x47494453u), floor_(s, "idfloor", 0x47494446u) {}
    void begin();
    bool next(IdKind kind, uint32_t& out) override;
    void raiseTo(IdKind kind, uint32_t n) override {
        // Called on config restore even if all entities were deleted.
        if (!history_) ok_ = false;
        uint32_t& c = c_.v[kind == IdKind::Device ? 0 : 1];
        if (c < n) c = n;
    }
private:
    struct Counters { uint32_t v[2]; };
    DurableObject<Counters> obj_, floor_;
    bool history_ = false;
    Counters c_{{0, 0}}; bool ok_ = false;
};
}
