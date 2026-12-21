#pragma once
// M2: Device Registry + Zone Manager (RAM, with a persistence interface).
// Single-context, non-reentrant. Never touches GPIO: starts go through IrrigationEngine only.
#include <stddef.h>
#include <stdint.h>
#include "IrrigationEngine.h"
namespace garden {

constexpr size_t kMaxDevices = 8;
constexpr size_t kMaxZones = 8;
constexpr size_t kIdLen = 12;      // "zone_999999" + NUL
constexpr size_t kNameMax = 31;
constexpr size_t kDescMax = 63;
constexpr size_t kIconMax = 15;
constexpr uint32_t kHardCapSec = IrrigationEngine::kMaxSeconds; // bench cap, same as engine
constexpr uint32_t kMaxDailyLimitSec = 86400;
constexpr uint8_t kMinPriority = 1, kMaxPriority = 9; // smaller = higher (proposed)

// Hardware allowlist: users pick a channel, never a raw GPIO. Returns -1 if not installed.
int channelGpio(uint8_t channel);

enum class Status {
    Ok, InvalidPayload, InvalidChannel, InvalidDuration, DeviceNotFound, ZoneNotFound,
    DeviceInUse, ChannelInUse, DeviceBound, DeviceDisabled, ZoneDisabled, LimitReached,
    RevisionConflict, StorageError, IdExhausted, SystemLocked, Busy,
    DuplicateTask, QueueFull, ClockInvalid, TaskNotFound, ScheduleNotFound, Paused,
    DailyLimitExceeded, MidnightGuard, SafetyFault, StopActive, OutputActive
};

struct DeviceConfig {
    char id[kIdLen]; char name[kNameMax + 1];
    uint8_t channel; bool enabled;
};
struct ZoneConfig {
    char id[kIdLen]; char name[kNameMax + 1]; char description[kDescMax + 1]; char icon[kIconMax + 1];
    char deviceId[kIdLen]; bool enabled;
    uint32_t defaultSec, maxSec, dailyLimitSec; uint8_t priority;
};
struct DeviceInput { const char* name; uint8_t channel; bool enabled; };
struct ZoneInput {
    const char* name; const char* description; const char* icon; const char* deviceId;
    bool enabled; uint32_t defaultSec, maxSec, dailyLimitSec; uint8_t priority;
};

struct ConfigState {
    DeviceConfig devices[kMaxDevices]; uint8_t deviceCount = 0;
    ZoneConfig zones[kMaxZones]; uint8_t zoneCount = 0;
    uint32_t revision = 1;
    char deviceName[kNameMax + 1] = "Garden OS"; // append only, legacy NVS ends after revision
};

enum class IdKind { Device, Zone };
// IDs are never reused: an ID consumed by a failed create stays burned.
class IdAllocator {
public:
    virtual ~IdAllocator() = default;
    virtual bool next(IdKind kind, uint32_t& out) = 0; // false = exhausted/storage failure
    virtual void raiseTo(IdKind, uint32_t) {}          // n is already in use: never hand out n or anything below it
};
class MemoryIdAllocator : public IdAllocator { // volatile; durable counter is M5
public:
    bool next(IdKind kind, uint32_t& out) override;
    void raiseTo(IdKind kind, uint32_t n) override { uint32_t& c = counter_[kind == IdKind::Device ? 0 : 1]; if (c < n) c = n; }
private:
    uint32_t counter_[2] = {0, 0};
};
// Must return true only after the snapshot is durable. Failure leaves the old config in force.
class ConfigStorage {
public:
    virtual ~ConfigStorage() = default;
    virtual bool save(const ConfigState& candidate) = 0;
};

// M3: lets the task queue / scheduler react to configuration edits. All hooks are synchronous.
class ConfigObserver {
public:
    virtual ~ConfigObserver() = default;
    // Called BEFORE commit when an edit is critical for this zone (queued/running tasks must be cancelled).
    // A failed commit never resumes cancelled work.
    virtual void onZoneCritical(const char* zoneId) = 0;
    // Flush any pending dependent repairs before replacing their source config.
    virtual bool beforeCommit() { return true; }
    // Called AFTER a successful commit (revalidate everything that references config).
    virtual void onCommitted() = 0;
};
constexpr size_t kMaxObservers = 4;

class ConfigManager {
public:
    bool addObserver(ConfigObserver* o); // false when full
    ConfigManager(IrrigationEngine& engine, IdAllocator& ids, ConfigStorage& storage)
        : engine_(engine), ids_(ids), storage_(storage) {}
    uint32_t revision() const { return state_.revision; }

    const char* deviceName() const { return state_.deviceName; }
    Status renameController(const char* name, uint32_t expectedRev);

    // Devices. Updates/deletes require the caller's last-seen revision.
    Status createDevice(const DeviceInput& in, char (&outId)[kIdLen]);
    Status updateDevice(const char* id, const DeviceInput& in, uint32_t expectedRev);
    Status deleteDevice(const char* id, uint32_t expectedRev);
    const DeviceConfig* findDevice(const char* id) const;
    size_t deviceCount() const { return state_.deviceCount; }
    const DeviceConfig* deviceAt(size_t i) const { return i < state_.deviceCount ? &state_.devices[i] : nullptr; }

    // Zones.
    Status createZone(const ZoneInput& in, char (&outId)[kIdLen]);
    Status updateZone(const char* id, const ZoneInput& in, uint32_t expectedRev);
    Status deleteZone(const char* id, uint32_t expectedRev);
    const ZoneConfig* findZone(const char* id) const;
    size_t zoneCount() const { return state_.zoneCount; }
    const ZoneConfig* zoneAt(size_t i) const { return i < state_.zoneCount ? &state_.zones[i] : nullptr; }

    // M5 boot: install a snapshot read from durable storage. Treats it as untrusted: every field, relation, channel
    // and limit is revalidated. Only allowed while the engine is Locked. On any problem nothing is installed.
    // Also raises the ID counters above every restored ID, in case the counter record was lost or is older.
    Status restore(const ConfigState& loaded);

    // Runtime lookup zone -> device -> channel, then the one authoritative engine.
    // seconds==0 means the zone default. Never exceeds the zone max.
    Status startZone(const char* zoneId, uint32_t seconds, uint32_t now);
    // Resolves a zone to its channel; -1 if zone/device missing.
    int channelOfZone(const ZoneConfig& z) const;

private:
    IrrigationEngine& engine_; IdAllocator& ids_; ConfigStorage& storage_;
    ConfigState state_;
    ConfigObserver* observers_[kMaxObservers] = {nullptr, nullptr, nullptr, nullptr};
    uint8_t observerCount_ = 0;
    void notifyZone(const char* zoneId);
    Status commit(ConfigState& candidate);
    void stopIfActiveOn(int channel);
};
}
