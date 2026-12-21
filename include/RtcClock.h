#pragma once
// Wall clock backed by a DS3231 (UTC on the chip, shown as UTC+7). Pure logic: the I2C device and millis() are injected.
// Between reads the time is counted with the monotonic clock. Any doubt => not valid (no schedule, no budgeted start).
#include "Budget.h"
#include "Clock.h"
#include "Scheduler.h"
#include <stddef.h>
namespace garden {

constexpr uint32_t kRtcPollMs = 60000, kRtcRetryMs = 10000;
constexpr uint32_t kRtcHoldMs = 600000;      // still valid this long after the last good read
constexpr int64_t kRtcMaxStepSec = 60;       // a read further off than this is ignored

struct RtcReading { int64_t utc; bool stopped; }; // stopped = oscillator-stop flag: the time was lost
class RtcDevice {
public:
    virtual ~RtcDevice() = default;
    virtual bool read(RtcReading& out) = 0;  // bounded; false on any bus error or impossible value
    virtual bool write(int64_t utc) = 0;     // also clears the oscillator-stop flag
};
// Registers 0x00..0x0F as read in one transaction. false: not BCD, impossible date, 12-hour mode, century bit.
bool decodeDs3231(const uint8_t (&reg)[16], RtcReading& out);
void encodeDs3231(int64_t utc, uint8_t (&reg)[7]);
// Exactly "YYYY-MM-DD HH:MM:SS", local time, year 2026..2099.
bool parseLocalTime(const char* s, int64_t& utc);
void formatLocalTime(int64_t utc, char (&out)[20]);

enum class ClockState : uint8_t { Ok, NoDevice, Stopped, OutOfRange, Disagrees, DayMismatch, Stale, NotSaved };

class RtcClock : public WallClock {
public:
    RtcClock(RtcDevice& dev, uint32_t (*nowMs)()) : dev_(dev), nowMs_(nowMs) {}
    // Boot: newest day found in durable storage. The first time read from the chip must fit it.
    void setKnownDay(uint32_t day) { known_ = true; knownDay_ = day; }
    void poll(bool watering);                // every loop pass; touches the bus rarely and never while watering
    bool valid() const override;
    LocalTime now() const override;
    int64_t utc() const;
    ClockState state() const;                // Ok, or why it is not valid
    // Operator sets the time. true = written and read back; not valid until accept() (the day marks must be durable first).
    bool write(int64_t utc);
    void accept() { if (trust_ == Trust::Written) trust_ = Trust::Yes; }
private:
    enum class Trust : uint8_t { No, Failed, Written, Yes }; // Failed: a set went wrong half-way, only another set (or reboot) recovers
    RtcDevice& dev_; uint32_t (*nowMs_)();
    Trust trust_ = Trust::No; ClockState last_ = ClockState::NoDevice;
    bool known_ = false, started_ = false, tried_ = false; uint32_t knownDay_ = 0;
    uint32_t lastMs_ = 0; uint64_t up_ = 0, tryAt_ = 0, goodAt_ = 0; int64_t base_ = 0; // base_ = UTC at up_ == goodAt_
    uint64_t elapsed() const { return started_ ? up_ + static_cast<uint32_t>(nowMs_() - lastMs_) : 0; }
    void advance();
    bool readGood(RtcReading& r);
    void take(int64_t utc) { base_ = utc; goodAt_ = up_; last_ = ClockState::Ok; }
};
// Operator command: carry charges forward before writing the chip, then reconcile and trust.
// Ok | ClockInvalid (chip not written or read back) | StorageError (preflight failure leaves the chip unchanged).
Status setClock(RtcClock& clock, DailyBudget& budget, Scheduler& sched, int64_t utc);
}
