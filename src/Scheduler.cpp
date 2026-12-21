#include "Scheduler.h"
#include <stdio.h>
#include <string.h>
namespace garden {
namespace {
bool sameId(const char* a, const char* b) { return a && b && strncmp(a, b, kIdLen) == 0; }
}

// Schedules follow the config: drop those of a missing zone, disable those over the zone max. True if anything changed.
bool Scheduler::reconcile() {
    bool changed = false;
    for (size_t i = 0; i < count_;) {
        const ZoneConfig* z = cfg_.findZone(s_[i].zoneId);
        if (!z) { for (size_t j = i; j + 1 < count_; ++j) s_[j] = s_[j + 1]; --count_; changed = true; continue; }
        if (s_[i].durationSec > z->maxSec && s_[i].enabled) { s_[i].enabled = false; changed = true; }
        ++i;
    }
    return changed;
}

void Scheduler::snapshot(ScheduleState& o) const {
    o = ScheduleState();
    for (size_t i = 0; i < count_; ++i) o.s[i] = s_[i];
    o.count = static_cast<uint8_t>(count_); o.nextId = nextId_; o.markerValid = markerValid_; o.marker = marker_;
}
bool Scheduler::persist() {
    if (!storage_) return true;
    ScheduleState st; snapshot(st);
    return storage_->save(st);
}

Status Scheduler::restore(const ScheduleState& l) {
    if (l.count > kMaxSchedules) return Status::InvalidPayload;
    uint32_t maxN = 0;
    for (uint8_t i = 0; i < l.count; ++i) {
        const Schedule& s = l.s[i];
        if (!memchr(s.id, 0, kIdLen) || !memchr(s.zoneId, 0, kIdLen) || strncmp(s.id, "sched_", 6) != 0) return Status::InvalidPayload;
        unsigned n = 0; char canon[kIdLen];
        if (sscanf(s.id + 6, "%u", &n) != 1 || n == 0 || n > 99999u) return Status::InvalidPayload;
        snprintf(canon, kIdLen, "sched_%03u", n);
        if (!sameId(canon, s.id)) return Status::InvalidPayload;
        if (n > maxN) maxN = n;
        if (s.weekdayMask == 0 || (s.weekdayMask & 0x80) || s.minuteOfDay >= 1440) return Status::InvalidPayload;
        if (s.durationSec == 0 || s.durationSec > kHardCapSec) return Status::InvalidDuration;
        for (uint8_t j = 0; j < i; ++j) if (sameId(l.s[j].id, s.id)) return Status::InvalidPayload;
    }
    if (l.nextId < maxN || l.nextId > 99999u) return Status::InvalidPayload; // IDs must never be reused or truncate kIdLen
    count_ = l.count;
    for (size_t i = 0; i < count_; ++i) s_[i] = l.s[i];
    nextId_ = l.nextId; markerValid_ = l.markerValid; marker_ = l.marker;
    haveBase_ = false; // first valid minute after boot is still a baseline; the marker only ever raises it
    // The config is saved before the schedules, so power loss in between leaves stale ones here: fix them, do not fault.
    unsaved_ = reconcile() && !persist();
    return Status::Ok;
}

Status Scheduler::check(const ScheduleInput& in) const {
    if (!in.zoneId || in.weekdayMask == 0 || (in.weekdayMask & 0x80) || in.minuteOfDay >= 1440) return Status::InvalidPayload;
    const ZoneConfig* z = cfg_.findZone(in.zoneId);
    if (!z) return Status::ZoneNotFound;
    return in.durationSec == 0 || in.durationSec > z->maxSec ? Status::InvalidDuration : Status::Ok;
}
void Scheduler::fill(Schedule& s, const ScheduleInput& in) {
    memset(s.zoneId, 0, kIdLen); strncpy(s.zoneId, in.zoneId, kIdLen - 1); // checked: the zone exists, so the ID fits
    s.weekdayMask = in.weekdayMask; s.minuteOfDay = in.minuteOfDay; s.durationSec = in.durationSec; s.enabled = in.enabled;
}
uint32_t Scheduler::revision() const {
    uint32_t h = 2166136261u ^ nextId_;
    auto mix = [&h](uint32_t v) { for (int i = 0; i < 4; ++i, v >>= 8) h = (h ^ (v & 255)) * 16777619u; };
    for (size_t i = 0; i < count_; ++i) {
        const Schedule& s = s_[i];
        for (const char* p = s.id; *p; ++p) mix(static_cast<unsigned char>(*p));
        for (const char* p = s.zoneId; *p; ++p) mix(static_cast<unsigned char>(*p));
        mix(s.weekdayMask); mix(s.minuteOfDay); mix(s.durationSec); mix(s.enabled ? 1 : 0);
    }
    return h;
}

Status Scheduler::add(const ScheduleInput& in, char (&outId)[kIdLen]) {
    const Status v = check(in);
    if (v != Status::Ok) return v;
    if (count_ >= kMaxSchedules) return Status::LimitReached;
    if (nextId_ >= 99999u) return Status::IdExhausted; // "sched_99999" + NUL == kIdLen (12)
    const size_t oldCount = count_; const uint32_t oldNext = nextId_;
    Schedule& s = s_[count_++];
    memset(&s, 0, sizeof s);
    snprintf(s.id, kIdLen, "sched_%03u", static_cast<unsigned>(++nextId_)); // never reused
    fill(s, in);
    if (!persist()) { count_ = oldCount; nextId_ = oldNext + 1; return Status::StorageError; } // ID stays burned in RAM
    memcpy(outId, s.id, kIdLen);
    return Status::Ok;
}
const Schedule* Scheduler::find(const char* id) const {
    for (size_t i = 0; i < count_; ++i) if (sameId(s_[i].id, id)) return &s_[i];
    return nullptr;
}
Status Scheduler::update(const char* id, const ScheduleInput& in) {
    for (size_t i = 0; i < count_; ++i) if (sameId(s_[i].id, id)) {
        const Status v = check(in);
        if (v != Status::Ok) return v;
        tasks_.cancelSchedule(id);
        const Schedule old = s_[i];
        fill(s_[i], in);
        if (!persist()) { s_[i] = old; return Status::StorageError; }
        return Status::Ok;
    }
    return Status::ScheduleNotFound;
}
Status Scheduler::remove(const char* id) {
    for (size_t i = 0; i < count_; ++i) if (sameId(s_[i].id, id)) {
        tasks_.cancelSchedule(id);
        if (storage_) { // durable first: a failed save leaves the schedule in force, in RAM as on disk
            ScheduleState st; snapshot(st);
            for (size_t j = i; j + 1 < count_; ++j) st.s[j] = st.s[j + 1];
            st.s[--st.count] = Schedule();
            if (!storage_->save(st)) return Status::StorageError;
        }
        for (size_t j = i; j + 1 < count_; ++j) s_[j] = s_[j + 1];
        --count_;
        return Status::Ok;
    }
    return Status::ScheduleNotFound;
}

unsigned Scheduler::poll(uint32_t nowMs) {
    if (!clock_.valid()) return 0; // invalid clock: nothing scheduled may run
    const LocalTime t = clock_.now();
    if (t.weekday > 6 || t.minuteOfDay >= 1440) return 0;
    const int64_t key = static_cast<int64_t>(t.dayNumber) * 1440 + t.minuteOfDay;
    if (!haveBase_) { haveBase_ = true; highWater_ = (markerValid_ && marker_ > key) ? marker_ : key; return 0; } // boot/first-sync minute never fires (no reboot double-fire)
    if (key <= highWater_) return 0;                                  // same minute, or clock stepped backwards
    highWater_ = key;
    bool due = false;
    for (size_t i = 0; i < count_; ++i)
        if (s_[i].enabled && s_[i].minuteOfDay == t.minuteOfDay && (s_[i].weekdayMask & (1u << t.weekday))) due = true;
    if (!due) return 0;
    const bool oldValid = markerValid_; const int64_t oldMarker = marker_;
    markerValid_ = true; marker_ = key;
    if (!persist()) { markerValid_ = oldValid; marker_ = oldMarker; ++skipped_; return 0; } // cannot prove this occurrence is recorded: skip rather than risk a repeat
    unsigned fired = 0;
    for (size_t i = 0; i < count_; ++i) {
        const Schedule& s = s_[i];
        if (!s.enabled || s.minuteOfDay != t.minuteOfDay || !(s.weekdayMask & (1u << t.weekday))) continue;
        uint32_t id;
        if (tasks_.enqueue(s.zoneId, s.durationSec, TaskSource::Scheduled, nowMs, id, s.id) == Status::Ok) ++fired; else ++skipped_;
    }
    return fired; // no catch-up: minutes skipped by a forward clock jump are not replayed
}

Status Scheduler::alignTo(uint32_t day, uint16_t minute) {
    const int64_t key = static_cast<int64_t>(day) * 1440 + minute;
    const int64_t latest = (static_cast<int64_t>(day) + kDayBack + 1) * 1440; // first minute that is too far ahead
    const bool ramAhead = haveBase_ && highWater_ >= latest;
    if (markerValid_ && (marker_ >= latest || marker_ / 1440 + kDayAhead < day)) {
        const int64_t old = marker_;
        marker_ = key;
        if (!persist()) { marker_ = old; return Status::StorageError; }
    }
    if (ramAhead || (haveBase_ && key > highWater_)) highWater_ = key;
    return Status::Ok;
}
bool Scheduler::markerDay(uint32_t& out) const {
    if (markerValid_) out = static_cast<uint32_t>(marker_ / 1440);
    return markerValid_;
}

// Keep the restrictive config durable until its schedule repairs survive reboot.
bool Scheduler::beforeCommit() {
    if (unsaved_) unsaved_ = !persist();
    return !unsaved_;
}

// After any committed config change. Writes only when a schedule changed, or to retry a save that failed earlier.
void Scheduler::onCommitted() {
    if (reconcile() || unsaved_) unsaved_ = !persist();
}
}
