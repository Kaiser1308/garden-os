#pragma once
// Wall-clock interface shared by Scheduler (M3) and DailyBudget (M4). Elapsed time uses monotonic millis, never this.
#include <stdint.h>
namespace garden {
struct LocalTime {
    uint8_t weekday;        // 0 = Monday .. 6 = Sunday
    uint16_t minuteOfDay;   // 0..1439
    uint32_t dayNumber;     // monotonically meaningful local day counter
};
constexpr uint32_t kDayBack = 1, kDayAhead = 366; // how far the clock may be from a saved day before it needs attention

class WallClock {
public:
    virtual ~WallClock() = default;
    virtual bool valid() const = 0;   // false until RTC/NTP provides trusted time
    virtual LocalTime now() const = 0;
};
}
