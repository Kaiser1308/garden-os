#include "Budget.h"
#include <string.h>
namespace garden {

void DailyBudget::begin() {
    begun_ = true; faulted_ = false; rec_ = BudgetRecord();
    BudgetRecord loaded;
    switch (store_.load(loaded)) {
        case LoadResult::Ok:
            if (loaded.entryCount > kBudgetSlots || (!loaded.dayValid && loaded.entryCount)) {
                faulted_ = true; return;
            }
            // Older records already include the aggregate. Never accept a partial sum.
            {
                uint64_t total = 0;
                for (uint8_t i = 0; i < loaded.entryCount; ++i) total += loaded.entries[i].usedSec;
                if (total != loaded.totalSec) { faulted_ = true; return; }
            }
            rec_ = loaded; break;
        case LoadResult::Empty: break;           // first boot: day unknown until the clock is valid
        default: faulted_ = true; break;         // corrupt / unreadable: fail closed
    }
}

bool DailyBudget::recoverFromFault() {
    if (!faulted_) return false;
    BudgetRecord fresh;
    if (!store_.save(fresh)) return false;
    rec_ = fresh; faulted_ = false; begun_ = true;
    return true;
}

static int findEntry(const BudgetRecord& r, const char* id) {
    for (uint8_t i = 0; i < r.entryCount; ++i) if (strncmp(r.entries[i].zoneId, id, kIdLen) == 0) return i;
    return -1;
}

Status DailyBudget::plan(const char* zoneId, uint32_t sec, uint32_t limit, const WallClock& clock, BudgetRecord& out) const {
    if (!begun_ || faulted_) return Status::StorageError;
    if (!zoneId || strnlen(zoneId, kIdLen) >= kIdLen || sec == 0) return Status::InvalidPayload;
    if (!clock.valid()) return Status::ClockInvalid;
    const LocalTime lt = clock.now();
    if (lt.minuteOfDay >= kMidnightGuardMinute) return Status::MidnightGuard; // run could cross local midnight
    out = rec_;
    if (!out.dayValid) { out.dayValid = true; out.day = lt.dayNumber; }
    else if (lt.dayNumber > out.day) { // new day: counters reset, watermark advances
        out.day = lt.dayNumber; out.totalSec = 0; out.entryCount = 0;
    } // lt.dayNumber < out.day (clock rolled back): keep the watermark day and its counters
    int i = findEntry(out, zoneId);
    if (i < 0) {
        if (out.entryCount >= kBudgetSlots) return Status::LimitReached;
        i = out.entryCount++;
        memset(&out.entries[i], 0, sizeof out.entries[i]);
        memcpy(out.entries[i].zoneId, zoneId, strnlen(zoneId, kIdLen - 1));
    }
    if (sec > limit || out.entries[i].usedSec > limit - sec) return Status::DailyLimitExceeded;
    if (out.totalSec > UINT32_MAX - sec) return Status::DailyLimitExceeded;
    if (globalCap_ && (sec > globalCap_ || out.totalSec > globalCap_ - sec)) return Status::DailyLimitExceeded;
    out.entries[i].usedSec += sec; out.totalSec += sec;
    return Status::Ok;
}

Status DailyBudget::check(const char* zoneId, uint32_t sec, uint32_t limit, const WallClock& clock) const {
    BudgetRecord tmp; return plan(zoneId, sec, limit, clock, tmp);
}

Status DailyBudget::reserve(const char* zoneId, uint32_t sec, uint32_t limit, const WallClock& clock, uint32_t& outDay) {
    BudgetRecord next;
    const Status s = plan(zoneId, sec, limit, clock, next);
    if (s != Status::Ok) return s;
    if (!store_.save(next)) return Status::StorageError; // not durable => not charged, not started
    rec_ = next;
    // Flash may outlast RTC trust or enter the midnight guard. Keep the durable
    // charge on uncertainty, but never authorize ON against the old sample.
    if (!clock.valid()) return Status::ClockInvalid;
    const LocalTime after = clock.now();
    if (after.minuteOfDay >= kMidnightGuardMinute || after.dayNumber > next.day) return Status::MidnightGuard;
    outDay = next.day;
    return Status::Ok;
}

bool DailyBudget::release(const char* zoneId, uint32_t unusedSec, uint32_t reservedDay) {
    if (!begun_ || faulted_ || !rec_.dayValid || rec_.day != reservedDay || unusedSec == 0) return false;
    const int i = findEntry(rec_, zoneId);
    if (i < 0) return false;
    BudgetRecord next = rec_;
    const uint32_t give = unusedSec < next.entries[i].usedSec ? unusedSec : next.entries[i].usedSec;
    next.entries[i].usedSec -= give; next.totalSec -= (give < next.totalSec ? give : next.totalSec);
    if (!store_.save(next)) return false; // stays charged
    rec_ = next; return true;
}

Status DailyBudget::alignDay(uint32_t day) {
    if (!begun_ || faulted_) return Status::StorageError;
    if (!rec_.dayValid) return Status::Ok;
    const bool back = rec_.day > day && rec_.day - day > kDayBack;
    const bool ahead = day > rec_.day && day - rec_.day > kDayAhead;
    if (!back && !ahead) return Status::Ok;
    BudgetRecord next = rec_;
    next.day = day;
    if (!store_.save(next)) return Status::StorageError;
    rec_ = next;
    return Status::Ok;
}

uint32_t DailyBudget::usedSec(const char* zoneId) const {
    const int i = findEntry(rec_, zoneId);
    return i < 0 ? 0 : rec_.entries[i].usedSec;
}
}
