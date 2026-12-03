#pragma once
// M4: durable daily water-time budget. Time-based accounting of COMMANDED open time only: there is no flow sensor,
// so this never proves water volume. Single-context, non-reentrant. Fail closed on any doubt.
//
// Rules (docs/AUTOMATION_ENGINE.md "Safety guards"):
//  * the full requested time is reserved (and made durable) BEFORE the valve opens;
//  * unused time is released only after commanded OFF and only if the durable save succeeds (else it stays charged);
//  * an interrupted run (reset/power loss) stays charged: nothing is released on boot;
//  * the day watermark never goes backwards by itself, so a clock rollback cannot reset the budget; only an operator
//    setting the clock moves it back (alignDay), and the seconds already used stay charged;
//  * invalid clock, corrupt/unreadable store, or failed save => deny (never start).
#include "Clock.h"
#include "Config.h"
namespace garden {

constexpr size_t kBudgetSlots = 16;       // zones seen today (deleted zones keep their slot until the day rolls)
constexpr uint16_t kMidnightGuardMinute = 1439; // reject starts in the last minute of the day (runs are <= 60 s)

struct BudgetEntry { char zoneId[kIdLen]; uint32_t usedSec; };
struct BudgetRecord {
    bool dayValid = false;
    uint32_t day = 0;                     // watermark: highest local day ever seen
    uint32_t totalSec = 0;                // all zones, this day
    BudgetEntry entries[kBudgetSlots]; uint8_t entryCount = 0;
};

enum class LoadResult { Ok, Empty, Corrupt };
// save() must return true only after the record is durable (M5 provides NVS; tests use a mock).
class BudgetStore {
public:
    virtual ~BudgetStore() = default;
    virtual LoadResult load(BudgetRecord& out) = 0;
    virtual bool save(const BudgetRecord& rec) = 0;
};

class DailyBudget {
public:
    // globalCapSec == 0 means no aggregate cap yet (must be set from measured consumption before water trials).
    explicit DailyBudget(BudgetStore& store, uint32_t globalCapSec = 0) : store_(store), globalCap_(globalCapSec) {}
    // Loads the record. Corrupt or unreadable => faulted(): every reservation is denied until an explicit recovery.
    void begin();
    bool faulted() const { return faulted_; }
    // Explicit operator recovery, refused unless faulted(): discards the record, keeps the day unknown (next reserve re-establishes it).
    // Conservative: caller must understand this forgets what was already used today.
    bool recoverFromFault();

    // Read-only check, same decision as reserve() but nothing is written.
    Status check(const char* zoneId, uint32_t sec, uint32_t zoneDailyLimitSec, const WallClock& clock) const;
    // Charges sec and makes it durable. Ok only if the save succeeded.
    Status reserve(const char* zoneId, uint32_t sec, uint32_t zoneDailyLimitSec, const WallClock& clock, uint32_t& outDay);
    // Gives back unused time of a reservation made on reservedDay. false => stays charged (save failed / day moved on).
    bool release(const char* zoneId, uint32_t unusedSec, uint32_t reservedDay);

    // Operator set the clock to this local day. A mark more than 1 day ahead or 366 days behind moves to it; the seconds
    // already used stay charged, so a mistyped date never refunds anything. Otherwise nothing changes. Ok only if durable.
    Status alignDay(uint32_t day);

    uint32_t usedSec(const char* zoneId) const;
    uint32_t totalSec() const { return rec_.totalSec; }
    uint32_t watermarkDay() const { return rec_.day; }
    bool dayKnown() const { return rec_.dayValid; }
private:
    BudgetStore& store_; uint32_t globalCap_;
    BudgetRecord rec_; bool faulted_ = false, begun_ = false;
    Status plan(const char* zoneId, uint32_t sec, uint32_t limit, const WallClock& clock, BudgetRecord& out) const;
};
}
