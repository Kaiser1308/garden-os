#pragma once
// M3: bounded task queue + dispatcher. Single-context, non-reentrant, no blocking, no GPIO.
// Starts only through ConfigManager::startZone -> IrrigationEngine (the one authoritative engine).
#include "Budget.h"
#include "Clock.h"
#include "Config.h"
#include "EventLog.h"
namespace garden {

constexpr size_t kQueueCap = 16;
constexpr size_t kHistoryCap = 16;
constexpr uint32_t kDefaultQueueTimeoutSec = 1800; // proposed default (docs/AUTOMATION_ENGINE.md)

enum class TaskSource : uint8_t { Manual, Scheduled };
enum class TaskStatus : uint8_t { Queued, Running, Completed, Cancelled, Expired, Failed };
enum class StopReason : uint8_t {
    None, DurationReached, ManualStop, EmergencyStop, ZoneDisabled, ConfigChanged,
    QueueTimeout, Paused, ValidationFailed,
    DailyLimitReached, StorageFault, ClockInvalid
};

struct Task {
    uint32_t id;                 // monotonic, never reused (RAM counter; durable in M5)
    char zoneId[kIdLen];
    TaskSource source; TaskStatus status; StopReason reason;
    uint32_t durationSec;
    uint32_t enqueuedMs, startedMs;
    uint32_t seq;
    uint32_t reservedSec, reservedDay; // M4: budget charged before energizing (0 when no budget attached)
    char scheduleId[kIdLen];     // schedule this run came from (timed or "run now"), else empty
};

// Asked right before a valve opens (the durable reservation before it can take a while).
class StartGuard {
public:
    virtual ~StartGuard() = default;
    virtual bool stopActive() = 0;
};

class TaskManager : public ConfigObserver {
public:
    TaskManager(ConfigManager& cfg, IrrigationEngine& engine, uint32_t queueTimeoutSec = kDefaultQueueTimeoutSec)
        : cfg_(cfg), engine_(engine), timeoutMs_(queueTimeoutSec * 1000u) {}

    // Validates, queues, and (if the engine is free) dispatches immediately. seconds==0 -> zone default.
    // Manual and scheduled tasks both pass here; no start bypasses it.
    Status enqueue(const char* zoneId, uint32_t seconds, TaskSource source, uint32_t now, uint32_t& outTaskId, const char* scheduleId = nullptr);
    // Call often from the main loop. Ticks the engine, expires, completes and dispatches.
    void tick(uint32_t now);

    // M4: attach the durable daily budget + clock. Once attached, every start needs a valid clock and a durable
    // reservation (manual too; see setBenchBypass). Not attached = isolated bench prototype (no daily enforcement).
    void setLog(EventLog* log) { log_ = log; } // optional, best effort
    void setGuard(StartGuard* g) { guard_ = g; } // set by SafetySupervisor::begin()
    void setBudget(DailyBudget* budget, const WallClock* clock) { budget_ = budget; clock_ = clock; }

    // LED bench only: manual starts may run without a budget charge while the clock is invalid. RAM only, off at boot.
    // Scheduled tasks never use it; with a valid clock it changes nothing. Remove together with the LED-only guard.
    void setBenchBypass(bool on) { bench_ = on; }
    bool benchBypass() const { return bench_; }

    // STOP paths never allocate and never depend on queue capacity.
    Status cancelTask(uint32_t taskId, uint32_t now);      // queued -> cancelled; running -> stop
    void stopZone(const char* zoneId, uint32_t now);       // ordinary STOP: running + queued tasks of that zone
    void cancelSchedule(const char* scheduleId);           // its schedule was edited or deleted: like onZoneCritical, never refunded
    void stopAll(uint32_t now);                            // ordinary STOP of everything: no lock, never dispatches
    void emergencyStop(uint32_t now);                      // global STOP: lock engine, cancel everything
    void setAutomationPaused(bool paused, uint32_t now);   // pause: cancels queued scheduled, stops scheduled active
    bool automationPaused() const { return paused_; }

    size_t queuedCount() const { return count_; }
    const Task* queuedAt(size_t i) const { return i < count_ ? &queue_[i] : nullptr; } // enqueue order
    const Task* running() const { return hasActive_ ? &active_ : nullptr; }
    const Task* find(uint32_t taskId) const;               // queued, running or recent terminal
    static void formatId(uint32_t taskId, char (&out)[kIdLen]);

    // ConfigObserver
    void onZoneCritical(const char* zoneId) override;
    void onCommitted() override;

private:
    ConfigManager& cfg_; IrrigationEngine& engine_;
    uint32_t timeoutMs_;
    Task queue_[kQueueCap]; size_t count_ = 0;
    Task active_{}; bool hasActive_ = false;
    Task history_[kHistoryCap]; size_t histNext_ = 0, histCount_ = 0;
    uint32_t nextId_ = 0, nextSeq_ = 0;
    uint32_t epochSeen_ = 0; bool epochInit_ = false;
    bool paused_ = false, bench_ = false;
    EventLog* log_ = nullptr; uint32_t lastNow_ = 0;
    DailyBudget* budget_ = nullptr; const WallClock* clock_ = nullptr; StartGuard* guard_ = nullptr;
    bool budgeted(TaskSource s) const { return budget_ && clock_ && !(bench_ && s == TaskSource::Manual && !clock_->valid()); }
    void releaseUnused(const Task& t, uint32_t now); // only after commanded OFF

    void finish(Task& t, TaskStatus st, StopReason why);   // records into history
    void removeAt(size_t i);
    void syncEpoch();
    void finishActive(uint32_t now);
    void cancelQueuedWhere(const char* zoneId, bool onlyScheduled, StopReason why); // zoneId null = all
    void dispatch(uint32_t now);
    Status validate(const char* zoneId, uint32_t& seconds) const;
};
}
