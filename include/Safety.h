#pragma once
// M4b: safety supervisor. Boot check, persistent fault lock, physical-STOP latch with explicit rearm,
// loop-stall detection and hardware-watchdog feeding. Non-reentrant: every caller (loop pass, serial command(), network-task
// API request) holds the shared fwLock, so calls are serialized. Never blocks, never writes GPIO
// (it only calls TaskManager/engine, which stop outputs through the one driver).
//
// Honest limits: software cannot act while the CPU is hung - that needs the hardware watchdog + independent STOP
// power cut (docs/HARDWARE.md). A stall is only *detected* after the loop resumes. GPIO state is a command, not
// confirmation of valve position or flow: the output readback is the pad level only. The physical STOP input is debounced
// fail-closed (assert immediate, release after 50 ms of continuous healthy). An unarmed watchdog or rejected feed => Fault(Watchdog).
#include "Budget.h"
#include "EventLog.h"
#include "TaskQueue.h"
namespace garden {

constexpr uint32_t kLoopStallMs = 1000; // proposed: gap between polls while running that counts as a stall

enum class FaultReason : uint8_t { None, BootCheck, LoopStall, StopAsserted, Manual, Storage, Watchdog };
enum class SafetyMode : uint8_t { Locked, Ready, Fault };

// Durable fault lock (M5: NVS). Empty = not locked. Corrupt/unreadable is treated as locked.
class LockStore {
public:
    virtual ~LockStore() = default;
    virtual LoadResult load(bool& locked) = 0;
    virtual bool save(bool locked) = 0; // true only when durable
};
// Physical STOP input (unauthenticated, independent of the API). true = STOP asserted (or wire broken: fail closed).
class StopInput {
public:
    virtual ~StopInput() = default;
    virtual bool asserted() = 0;
};
class HardwareWatchdog {
public:
    virtual ~HardwareWatchdog() = default;
    virtual bool armed() = 0; // true only when the hardware watchdog is really running and subscribed
    virtual bool feed() = 0;  // false when the feed was not accepted (watchdog not protecting the loop)
};

class SafetySupervisor : public StartGuard {
public:
    SafetySupervisor(IrrigationEngine& engine, TaskManager& tasks, LockStore& lock, StopInput& stop, HardwareWatchdog& wdt,
                     const DailyBudget* budget = nullptr)
        : engine_(engine), tasks_(tasks), lock_(lock), stop_(stop), wdt_(wdt), budget_(budget) {}

    void setLog(EventLog* log) { log_ = log; }
    // Outputs OFF + locked first, then checks. Any failed check => Fault (stays locked). Every boot requires rearm, then unlock.
    void begin(uint32_t now);
    // Call every loop pass, before TaskManager::tick. Detects stalls, latches STOP, feeds the watchdog when healthy.
    void poll(uint32_t now);
    // The STOP part of poll(): latch, flush, re-assert OFF, stuck-output fault. No watchdog feed, no stall check.
    // Safe to call any number of times per loop pass (loop() calls it again right before the last tick).
    void enforceStop(uint32_t now);
    // Live read: latched OR the physical input is asserted right now (no poll needed). Command sources must refuse when true.
    // A STOP seen here is latched (release -> rearm), because reading the debounced input can complete its release window
    // before the loop's next enforceStop() sees it; that enforceStop() then locks and flushes on the latch alone.
    bool stopActive() override { if (stop_.asserted()) stopLatched_ = true; return stopLatched_; }
    // Explicit operator unlock. Refused while faulted, STOP asserted/latched, or boot checks failed.
    Status unlock(uint32_t now);
    // Releases the STOP latch once the physical input is released and output readback is inactive (else OutputActive). Never unlocks; never resumes tasks.
    Status rearm(uint32_t now);
    // Explicit recovery after a Fault: needs STOP released; clears the durable lock only if the save succeeds.
    Status clearFault(uint32_t now);
    // Raise a fault from elsewhere (e.g. device error): outputs off, queue flushed, durable lock (best effort; still locked in RAM).
    // Outputs are forced off on every call; while a fault is already active the first reason is kept and nothing is re-saved or re-logged.
    void raiseFault(FaultReason why, uint32_t now);

    SafetyMode mode() const { return fault_ ? SafetyMode::Fault : (engine_.state() == State::Locked ? SafetyMode::Locked : SafetyMode::Ready); }
    FaultReason faultReason() const { return reason_; }
    bool stopLatched() const { return stopLatched_; }
    uint32_t stalls() const { return stalls_; }
private:
    bool releaseReady(uint32_t now);
    IrrigationEngine& engine_; TaskManager& tasks_; LockStore& lock_; StopInput& stop_; HardwareWatchdog& wdt_;
    const DailyBudget* budget_;
    bool bootFailed_ = true; // explicit boot failure cannot be cleared in this boot
    bool fault_ = true;           // until begin() proves otherwise
    FaultReason reason_ = FaultReason::BootCheck;
    EventLog* log_ = nullptr;
    bool stopLatched_ = true, haveLast_ = false, wasRunning_ = false;
    uint32_t last_ = 0, stalls_ = 0;
};
}
