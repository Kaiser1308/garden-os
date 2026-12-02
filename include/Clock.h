#pragma once
// Wall-clock interface shared by Scheduler (M3) and DailyBudget (M4). Elapsed time uses monotonic millis, never this.
#include <stdint.h>
namespace garden {
struct LocalTime {
    uint8_t weekday;        // 0 = Monday .. 6 = Sunday
    uint16_t minuteOfDay;   // 0..1439
    uint32_t dayNumber;     // monotonically meaningful local day counter
};
class WallClock {
public:
    virtual ~WallClock() = default;
    virtual bool valid() const = 0;   // false until RTC/NTP provides trusted time
    virtual LocalTime now() const = 0;
};
}
