#include "Safety.h"
namespace garden {

void SafetySupervisor::begin(uint32_t now) {
    tasks_.setGuard(this);
    engine_.begin();                 // outputs OFF, locked: boot never energizes
    tasks_.emergencyStop(now);       // flush anything stale
    fault_ = false; reason_ = FaultReason::None; stopLatched_ = true; haveLast_ = false; wasRunning_ = false;
    bool locked = false;
    const LoadResult lr = lock_.load(locked);
    if (lr == LoadResult::Corrupt || (lr == LoadResult::Ok && locked)) { fault_ = true; reason_ = FaultReason::BootCheck; }
    if (budget_ && budget_->faulted()) { fault_ = true; reason_ = FaultReason::BootCheck; }
    // A reset cannot prove that a previous STOP was rearmed. Require a fresh
    // rearm even on healthy power-up, without writing flash on the STOP path.
    stop_.asserted(); // prime release debounce
    bootFailed_ = lr == LoadResult::Corrupt;
    last_ = now; haveLast_ = true;
    if (!wdt_.armed() || !wdt_.feed()) { fault_ = true; reason_ = FaultReason::Watchdog; } // no watchdog => no trust: stay locked
}

void SafetySupervisor::raiseFault(FaultReason why, uint32_t now) {
    tasks_.emergencyStop(now);       // lock first: outputs off, queue flushed (every call, even when already faulted)
    if (why == FaultReason::BootCheck) bootFailed_ = true; // even behind another fault
    if (fault_) return;              // already faulted: keep the first reason; no repeated NVS write or log entry per loop pass
    fault_ = true; reason_ = why;
    lock_.save(true);                // best effort; RAM state already locked
    if (log_) log_->add(EventType::FaultRaised, "", 0, static_cast<uint8_t>(why), now);
}

void SafetySupervisor::enforceStop(uint32_t now) {
    if (stop_.asserted()) {          // physical STOP: always wins, no auth, no queue dependency
        if (!stopLatched_) tasks_.emergencyStop(now);
        stopLatched_ = true;
    }
    if (stopLatched_ && engine_.state() != State::Locked) tasks_.emergencyStop(now); // latched (also via stopActive()) => locked
    if (stopLatched_ && !engine_.outputsInactive()) { // re-assert OFF every pass while latched; still active => fault
        tasks_.emergencyStop(now);
        if (!engine_.outputsInactive()) raiseFault(FaultReason::StopAsserted, now);
    }
}

void SafetySupervisor::poll(uint32_t now) {
    enforceStop(now);
    if (haveLast_ && wasRunning_ && now - last_ > kLoopStallMs) { // deadline may have been overshot
        ++stalls_;
        raiseFault(FaultReason::LoopStall, now);
    }
    last_ = now; haveLast_ = true;
    wasRunning_ = engine_.state() == State::Running;
    if (!wdt_.feed()) raiseFault(FaultReason::Watchdog, now); // feed rejected: loop is unprotected
    // only reached when this loop pass ran; a hang stops the feed => hardware reset
}

Status SafetySupervisor::unlock(uint32_t now) {
    enforceStop(now);
    if (fault_) return Status::SafetyFault;
    if (stopLatched_) return Status::StopActive;
    if (engine_.state() == State::Locked && !engine_.outputsInactive()) return Status::OutputActive;
    engine_.unlock();
    if (log_) log_->add(EventType::Unlocked, "", 0, 0, now);
    return Status::Ok;
}

bool SafetySupervisor::releaseReady(uint32_t now) {
    if (stop_.asserted()) {
        stopLatched_ = true;
        tasks_.emergencyStop(now);
        return false;
    }
    if (stopLatched_ && engine_.state() != State::Locked) tasks_.emergencyStop(now);
    return true;
}

Status SafetySupervisor::rearm(uint32_t now) {
    if (!releaseReady(now)) return Status::StopActive;
    if (!engine_.outputsInactive()) return Status::OutputActive; // readback still shows an output on: stay latched
    const bool wasLatched = stopLatched_;
    stopLatched_ = false; // does NOT unlock: unlock() is a separate explicit act
    if (wasLatched && log_) log_->add(EventType::Rearmed, "", 0, 0, now);
    return Status::Ok;
}

Status SafetySupervisor::clearFault(uint32_t now) {
    if (!releaseReady(now)) return Status::StopActive;
    if (!engine_.outputsInactive()) return Status::OutputActive;     // never clear the latch/fault while readback shows an output on
    if (bootFailed_ || !wdt_.armed() || !wdt_.feed()) return Status::SafetyFault;                   // cannot recover while the watchdog is not protecting the loop
    if (budget_ && budget_->faulted()) return Status::SafetyFault; // budget has its own explicit recovery
    if (!fault_) return Status::Ok; // no durable write or fake event
    if (!lock_.save(false)) return Status::StorageError;           // stay faulted if not durable
    fault_ = false; reason_ = FaultReason::None; // STOP requires its own rearm
    if (log_) log_->add(EventType::FaultCleared, "", 0, 0, now);
    return Status::Ok;                                              // still locked: unlock() is a separate act
}
}
