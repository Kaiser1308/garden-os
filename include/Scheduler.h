#pragma once
// M3: weekly schedule evaluator. Fires at most once per wall-clock minute, never catches up,
// never fires on an invalid clock. Schedules live in RAM until M5 (persistence). Enqueues via TaskManager only.
#include "Clock.h"
#include "TaskQueue.h"
namespace garden {

constexpr size_t kMaxSchedules = 8;

struct ScheduleInput { const char* zoneId; uint8_t weekdayMask; uint16_t minuteOfDay; uint32_t durationSec; bool enabled; };
struct Schedule {
    char id[kIdLen]; char zoneId[kIdLen];
    uint8_t weekdayMask; uint16_t minuteOfDay; uint32_t durationSec; bool enabled;
};

// Durable schedule state (M5b). POD so it can be stored with DurableObject.
struct ScheduleState {
    Schedule s[kMaxSchedules]; uint8_t count = 0;
    uint32_t nextId = 0;
    bool markerValid = false; int64_t marker = 0; // last minute key that was durably claimed before firing
};
// save() true only when durable. Failure => the change is not applied / the occurrence is skipped.
class ScheduleStorage {
public:
    virtual ~ScheduleStorage() = default;
    virtual bool save(const ScheduleState& st) = 0;
};

class Scheduler : public ConfigObserver {
public:
    Scheduler(ConfigManager& cfg, TaskManager& tasks, const WallClock& clock) : cfg_(cfg), tasks_(tasks), clock_(clock) {}
    // M5b: attach durable storage (optional; null = RAM only). With storage, add/remove succeed only after a durable save,
    // and each due minute is claimed durably BEFORE any task is enqueued (on uncertainty: skip, never repeat).
    void setStorage(ScheduleStorage* st) { storage_ = st; }
    // Boot (after setStorage and ConfigManager::restore): install persisted state as untrusted input. Nothing installed on error.
    // Schedules that only fell behind the config are dropped (zone gone) or disabled (over the zone max), never an error.
    Status restore(const ScheduleState& loaded);
    // weekdayMask bit0 = Monday .. bit6 = Sunday. durationSec 1..zone max (explicit).
    Status add(const ScheduleInput& in, char (&outId)[kIdLen]);
    // Both stop and cancel the runs this schedule started, before saving. A failed save leaves the old schedule in force.
    Status update(const char* id, const ScheduleInput& in);
    Status remove(const char* id);
    // Changes whenever a schedule does. Computed from the content, so it also holds across a reboot.
    uint32_t revision() const;
    const Schedule* find(const char* id) const;
    size_t count() const { return count_; }
    const Schedule* at(size_t i) const { return i < count_ ? &s_[i] : nullptr; }
    // Evaluate once per main-loop pass. Returns number of tasks enqueued.
    unsigned poll(uint32_t nowMs);
    // Operator set the clock to this local minute. Marks more than 1 day ahead move to it (that minute never fires); a saved mark
    // more than 366 days behind moves up. Forward sets also skip the target minute in RAM: occurrences may be skipped, never repeated.
    Status alignTo(uint32_t day, uint16_t minute);
    bool markerDay(uint32_t& out) const; // day of the saved occurrence mark; false if none
    uint32_t skipped() const { return skipped_; } // due occurrences that could not be queued (dup/full/paused/locked)

    void onZoneCritical(const char*) override {}
    bool beforeCommit() override;
    void onCommitted() override;
private:
    ConfigManager& cfg_; TaskManager& tasks_; const WallClock& clock_;
    Schedule s_[kMaxSchedules]; size_t count_ = 0;
    uint32_t nextId_ = 0, skipped_ = 0;
    ScheduleStorage* storage_ = nullptr;
    bool markerValid_ = false; int64_t marker_ = 0;
    Status check(const ScheduleInput& in) const;
    static void fill(Schedule& s, const ScheduleInput& in);
    void snapshot(ScheduleState& out) const;
    bool persist();
    bool reconcile();
    bool unsaved_ = false; // a reconcile result is in RAM only: retried on the next config commit
    bool haveBase_ = false; int64_t highWater_ = 0; // last evaluated minute key; never goes backwards
};
}
