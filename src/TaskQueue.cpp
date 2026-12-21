#include "TaskQueue.h"
#include <stdio.h>
#include <string.h>
namespace garden {
namespace {
bool sameId(const char* a, const char* b) { return a && b && strncmp(a, b, kIdLen) == 0; }
}

void TaskManager::formatId(uint32_t taskId, char (&out)[kIdLen]) { snprintf(out, kIdLen, "task_%03u", static_cast<unsigned>(taskId)); }

void TaskManager::finish(Task& t, TaskStatus st, StopReason why) {
    t.status = st; t.reason = why;
    if (log_) { char id[kIdLen]; formatId(t.id, id); log_->add(EventType::TaskFinished, id, static_cast<uint8_t>(st), static_cast<uint8_t>(why), lastNow_); }
    history_[histNext_] = t;
    histNext_ = (histNext_ + 1) % kHistoryCap;
    if (histCount_ < kHistoryCap) ++histCount_;
}
void TaskManager::removeAt(size_t i) {
    for (size_t j = i; j + 1 < count_; ++j) queue_[j] = queue_[j + 1];
    --count_;
}
const Task* TaskManager::find(uint32_t taskId) const {
    if (hasActive_ && active_.id == taskId) return &active_;
    for (size_t i = 0; i < count_; ++i) if (queue_[i].id == taskId) return &queue_[i];
    for (size_t i = 0; i < histCount_; ++i) if (history_[i].id == taskId) return &history_[i];
    return nullptr;
}

// Any lock()/begin() since we last looked: flush everything. Unlock never resumes old tasks.
void TaskManager::syncEpoch() {
    const uint32_t e = engine_.lockEpoch();
    if (epochInit_ && e == epochSeen_) return;
    epochInit_ = true; epochSeen_ = e;
    if (hasActive_) { finish(active_, TaskStatus::Cancelled, StopReason::EmergencyStop); hasActive_ = false; }
    while (count_) { Task t = queue_[0]; removeAt(0); finish(t, TaskStatus::Cancelled, StopReason::EmergencyStop); }
}

// Called only after the engine was commanded OFF by a deliberate stop. Elapsed time is rounded UP (conservative).
// Not used on emergency stop / config change / reboot: those stay fully charged.
void TaskManager::releaseUnused(const Task& t, uint32_t now) {
    if (!budget_ || !t.reservedSec) return;
    const uint32_t dt = now - t.startedMs;
    const uint32_t elapsed = dt / 1000u + (dt % 1000u ? 1u : 0u);
    if (elapsed >= t.reservedSec) return;
    budget_->release(t.zoneId, t.reservedSec - elapsed, t.reservedDay);
}

void TaskManager::finishActive(uint32_t now) {
    if (!hasActive_ || engine_.state() == State::Running) return;
    // Engine is no longer running: deadline reached, or someone stopped it directly.
    const bool done = now - active_.startedMs >= active_.durationSec * 1000u;
    finish(active_, done ? TaskStatus::Completed : TaskStatus::Cancelled, done ? StopReason::DurationReached : StopReason::ManualStop);
    hasActive_ = false;
}

Status TaskManager::validate(const char* zoneId, uint32_t& seconds) const {
    const ZoneConfig* z = cfg_.findZone(zoneId);
    if (!z) return Status::ZoneNotFound;
    if (!z->enabled) return Status::ZoneDisabled;
    const DeviceConfig* d = cfg_.findDevice(z->deviceId);
    if (!d) return Status::DeviceNotFound;
    if (!d->enabled) return Status::DeviceDisabled;
    if (seconds == 0) seconds = z->defaultSec;
    if (seconds > z->maxSec || seconds > kHardCapSec) return Status::InvalidDuration;
    return Status::Ok;
}

Status TaskManager::enqueue(const char* zoneId, uint32_t seconds, TaskSource source, uint32_t now, uint32_t& outTaskId, const char* scheduleId) {
    tick(now); // flushes stale state first (lock epoch, finished tasks, expiry)
    if (engine_.state() == State::Locked) return Status::SystemLocked;
    if (source == TaskSource::Scheduled && paused_) return Status::Paused;
    Status s = validate(zoneId, seconds);
    if (s != Status::Ok) return s;
    if (hasActive_ && sameId(active_.zoneId, zoneId)) return Status::DuplicateTask;
    for (size_t i = 0; i < count_; ++i) if (sameId(queue_[i].zoneId, zoneId)) return Status::DuplicateTask;
    if (budgeted(source)) { // early, read-only answer; the authoritative reservation happens at dispatch
        const ZoneConfig* z = cfg_.findZone(zoneId);
        const Status b = budget_->check(zoneId, seconds, z->dailyLimitSec, *clock_);
        if (b != Status::Ok) return b;
    }
    size_t capacity = kQueueCap;
#if defined(REPLAY_TEST) && !defined(ARDUINO)
    // Host fixture can reduce available slots to zero without synthetic zones.
    extern bool noQueueSlots();
    if (noQueueSlots()) capacity = 0;
#endif
    if (count_ >= capacity) return Status::QueueFull;
    if (nextId_ >= 999999u || nextSeq_ == UINT32_MAX) return Status::IdExhausted;
    Task& t = queue_[count_++];
    memset(&t, 0, sizeof t);
    t.id = ++nextId_; t.seq = nextSeq_++;
    memcpy(t.zoneId, zoneId, strnlen(zoneId, kIdLen - 1)); // validated: zone exists, so ID fits
    if (scheduleId) strncpy(t.scheduleId, scheduleId, kIdLen - 1);
    t.source = source; t.status = TaskStatus::Queued; t.durationSec = seconds; t.enqueuedMs = now;
    outTaskId = t.id;
    dispatch(now);
    return Status::Ok;
}

void TaskManager::cancelQueuedWhere(const char* zoneId, bool onlyScheduled, StopReason why) {
    for (size_t i = 0; i < count_;) {
        const bool hit = (!zoneId || sameId(queue_[i].zoneId, zoneId)) && (!onlyScheduled || queue_[i].source == TaskSource::Scheduled);
        if (!hit) { ++i; continue; }
        Task t = queue_[i]; removeAt(i); finish(t, TaskStatus::Cancelled, why);
    }
}

void TaskManager::tick(uint32_t now) {
    lastNow_ = now;
    engine_.tick(now);
    syncEpoch();
    finishActive(now);
    for (size_t i = 0; i < count_;) { // monotonic, wrap-safe expiry
        if (now - queue_[i].enqueuedMs >= timeoutMs_) { Task t = queue_[i]; removeAt(i); finish(t, TaskStatus::Expired, StopReason::QueueTimeout); }
        else ++i;
    }
    dispatch(now);
}

// Best candidate: manual before scheduled, then zone priority (smaller first), then enqueue order.
void TaskManager::dispatch(uint32_t now) {
    while (count_ && engine_.state() == State::Idle && !hasActive_) {
        size_t best = count_; uint8_t bp = 0xFF; int bs = 2;
        for (size_t i = 0; i < count_; ++i) {
            const ZoneConfig* z = cfg_.findZone(queue_[i].zoneId);
            const uint8_t pr = z ? z->priority : kMaxPriority;
            const int src = queue_[i].source == TaskSource::Manual ? 0 : 1;
            if (best == count_ || src < bs || (src == bs && pr < bp)) { best = i; bs = src; bp = pr; } // ties keep earlier seq
        }
        Task t = queue_[best];
        uint32_t secs = t.durationSec;
        const Status v = validate(t.zoneId, secs); // revalidate right before energizing
        if (v != Status::Ok || secs != t.durationSec) { removeAt(best); finish(t, TaskStatus::Failed, StopReason::ValidationFailed); continue; }
        if (guard_ && guard_->stopActive()) { // STOP already asserted: skip flash reservation and never energize
            removeAt(best); finish(t, TaskStatus::Cancelled, StopReason::EmergencyStop);
            return;
        }
        if (budgeted(t.source)) { // durable reservation BEFORE the valve opens; any doubt denies
            uint32_t day = 0;
            const Status b = budget_->reserve(t.zoneId, t.durationSec, cfg_.findZone(t.zoneId)->dailyLimitSec, *clock_, day);
            if (b != Status::Ok) {
                removeAt(best);
                finish(t, TaskStatus::Failed, b == Status::DailyLimitExceeded ? StopReason::DailyLimitReached
                    : (b == Status::ClockInvalid || b == Status::MidnightGuard) ? StopReason::ClockInvalid : StopReason::StorageFault);
                continue;
            }
            t.reservedSec = t.durationSec; t.reservedDay = day;
        }
        if (guard_ && guard_->stopActive()) { // STOP pressed meanwhile: never energize; the supervisor locks on its next pass
            if (t.reservedSec) budget_->release(t.zoneId, t.reservedSec, t.reservedDay);
            removeAt(best); finish(t, TaskStatus::Cancelled, StopReason::EmergencyStop);
            return;
        }
        const Status s = cfg_.startZone(t.zoneId, t.durationSec, now);
        if (s == Status::Busy || s != Status::Ok) {
            if (t.reservedSec) budget_->release(t.zoneId, t.reservedSec, t.reservedDay); // never energized: give back
            if (s == Status::Busy) { t.reservedSec = 0; queue_[best] = t; return; } // someone else owns the engine; stay queued
        }
        removeAt(best);
        if (s != Status::Ok) { finish(t, TaskStatus::Failed, s == Status::SystemLocked ? StopReason::EmergencyStop : StopReason::ValidationFailed); continue; }
        t.status = TaskStatus::Running; t.startedMs = now;
        active_ = t; hasActive_ = true;
    }
}

Status TaskManager::cancelTask(uint32_t taskId, uint32_t now) {
    lastNow_ = now;
    tick(now);
    if (hasActive_ && active_.id == taskId) {
        engine_.stop();
        releaseUnused(active_, now);
        finish(active_, TaskStatus::Cancelled, StopReason::ManualStop); hasActive_ = false;
        dispatch(now);
        return Status::Ok;
    }
    for (size_t i = 0; i < count_; ++i) if (queue_[i].id == taskId) {
        Task t = queue_[i]; removeAt(i); finish(t, TaskStatus::Cancelled, StopReason::ManualStop);
        return Status::Ok;
    }
    return Status::TaskNotFound;
}

void TaskManager::stopZone(const char* zoneId, uint32_t now) {
    lastNow_ = now;
    engine_.tick(now);
    syncEpoch();
    finishActive(now);
    if (hasActive_ && sameId(active_.zoneId, zoneId)) {
        engine_.stop();
        releaseUnused(active_, now);
        finish(active_, TaskStatus::Cancelled, StopReason::ManualStop); hasActive_ = false;
    }
    cancelQueuedWhere(zoneId, false, StopReason::ManualStop);
    tick(now);
}

void TaskManager::stopAll(uint32_t now) {
    lastNow_ = now;
    engine_.stop();   // outputs OFF first
    syncEpoch();      // a pending lock still wins: those tasks stay fully charged
    if (hasActive_) releaseUnused(active_, now);
    finishActive(now); // engine is no longer running: Completed if the deadline passed, else ManualStop
    cancelQueuedWhere(nullptr, false, StopReason::ManualStop);
    // deliberately no tick()/dispatch(): nothing may energize on the way out of a STOP
}

void TaskManager::emergencyStop(uint32_t now) {
    lastNow_ = now;
    engine_.lock(); // outputs OFF first; epoch bump makes syncEpoch cancel everything
    syncEpoch();
    (void)now;
}

void TaskManager::setAutomationPaused(bool paused, uint32_t now) {
    lastNow_ = now;
    paused_ = paused;
    if (!paused) return;
    engine_.tick(now);
    syncEpoch();
    finishActive(now);
    if (hasActive_ && active_.source == TaskSource::Scheduled) {
        engine_.stop();
        releaseUnused(active_, now);
        finish(active_, TaskStatus::Cancelled, StopReason::Paused); hasActive_ = false;
    }
    cancelQueuedWhere(nullptr, true, StopReason::Paused);
    tick(now);
}

void TaskManager::onZoneCritical(const char* zoneId) {
    cancelQueuedWhere(zoneId, false, StopReason::ConfigChanged);
    if (hasActive_ && sameId(active_.zoneId, zoneId)) {
        engine_.stop();
        finish(active_, TaskStatus::Cancelled, StopReason::ConfigChanged); hasActive_ = false;
    }
}

void TaskManager::cancelSchedule(const char* id) {
    for (size_t i = 0; i < count_;) {
        if (!sameId(queue_[i].scheduleId, id)) { ++i; continue; }
        Task t = queue_[i]; removeAt(i); finish(t, TaskStatus::Cancelled, StopReason::ConfigChanged);
    }
    if (hasActive_ && sameId(active_.scheduleId, id)) {
        engine_.stop();
        finish(active_, TaskStatus::Cancelled, StopReason::ConfigChanged); hasActive_ = false;
    }
}

// Revalidate whatever survived a successful commit: nothing queued may reference a vanished/invalid zone.
void TaskManager::onCommitted() {
    for (size_t i = 0; i < count_;) {
        uint32_t secs = queue_[i].durationSec;
        if (validate(queue_[i].zoneId, secs) != Status::Ok || secs != queue_[i].durationSec) {
            Task t = queue_[i]; removeAt(i); finish(t, TaskStatus::Cancelled, StopReason::ConfigChanged);
        } else ++i;
    }
}
}
