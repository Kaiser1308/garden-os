#include "RtcClock.h"
#include <stdio.h>
namespace garden {
namespace {
constexpr int64_t kLocalOffset = 7 * 3600; // Asia/Ho_Chi_Minh, no DST
constexpr int64_t kDay = 86400;

// Days since 1970-01-01 in the Gregorian calendar (March-based year, valid for the whole supported range).
int64_t daysFromCivil(int y, int m, int d) {
    if (m <= 2) --y;
    const int era = y / 400, yoe = y - era * 400;
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return static_cast<int64_t>(era) * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
void civilFromDays(int64_t z, int& y, int& m, int& d) {
    z += 719468;
    const int era = static_cast<int>(z / 146097), doe = static_cast<int>(z - static_cast<int64_t>(era) * 146097);
    const int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1; m = mp + (mp < 10 ? 3 : -9); y = yoe + era * 400 + (m <= 2 ? 1 : 0);
}
bool validDate(int y, int m, int d) {
    static const uint8_t len[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12 || d < 1) return false;
    const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    return d <= len[m - 1] + (m == 2 && leap ? 1 : 0);
}
int64_t toSeconds(int y, int mo, int d, int h, int mi, int s) { return daysFromCivil(y, mo, d) * kDay + h * 3600 + mi * 60 + s; }
bool inRange(int64_t utc) { const int64_t l = utc + kLocalOffset; return l >= toSeconds(2026, 1, 1, 0, 0, 0) && l < toSeconds(2100, 1, 1, 0, 0, 0); }
bool bcd(uint8_t v, int max, int& out) { out = (v >> 4) * 10 + (v & 15); return (v & 15) <= 9 && (v >> 4) <= 9 && out <= max; }
uint8_t toBcd(int v) { return static_cast<uint8_t>((v / 10) << 4 | v % 10); }
int64_t gap(int64_t a, int64_t b) { return a > b ? a - b : b - a; }
uint32_t localDay(int64_t utc) { return static_cast<uint32_t>((utc + kLocalOffset) / kDay); }
}

bool decodeDs3231(const uint8_t (&r)[16], RtcReading& out) {
    int s, mi, h, d, mo, y; // bit 6 of hours = 12-hour mode, bit 7 of month = century: both fail the range checks
    if (!bcd(r[0], 59, s) || !bcd(r[1], 59, mi) || !bcd(r[2], 23, h) || !bcd(r[4], 31, d) || !bcd(r[5], 12, mo) || !bcd(r[6], 99, y)) return false;
    if (!validDate(2000 + y, mo, d)) return false;
    out.utc = toSeconds(2000 + y, mo, d, h, mi, s); out.stopped = (r[15] & 0x80) != 0;
    return true;
}
void encodeDs3231(int64_t utc, uint8_t (&r)[7]) {
    int y, m, d; civilFromDays(utc / kDay, y, m, d);
    const int s = static_cast<int>(utc % kDay);
    r[0] = toBcd(s % 60); r[1] = toBcd(s / 60 % 60); r[2] = toBcd(s / 3600);
    r[3] = static_cast<uint8_t>((utc / kDay + 3) % 7 + 1); r[4] = toBcd(d); r[5] = toBcd(m); r[6] = toBcd(y - 2000);
}
bool parseLocalTime(const char* s, int64_t& utc) {
    static const char shape[] = "dddd-dd-dd dd:dd:dd";
    if (!s) return false;
    int v[6] = {0}, f = 0;
    for (size_t i = 0; i < sizeof shape; ++i) { // includes the terminator: exact length
        if (shape[i] == 'd') { if (s[i] < '0' || s[i] > '9') return false; v[f] = v[f] * 10 + (s[i] - '0'); }
        else { if (s[i] != shape[i]) return false; ++f; }
    }
    if (v[0] < 2026 || v[0] > 2099 || !validDate(v[0], v[1], v[2]) || v[3] > 23 || v[4] > 59 || v[5] > 59) return false;
    utc = toSeconds(v[0], v[1], v[2], v[3], v[4], v[5]) - kLocalOffset;
    return true;
}
void formatLocalTime(int64_t utc, char (&out)[20]) {
    const int64_t l = inRange(utc) ? utc + kLocalOffset : 0;
    int y, m, d; civilFromDays(l / kDay, y, m, d);
    const int s = static_cast<int>(l % kDay);
    char b[72]; snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d:%02d", y, m, d, s / 3600, s / 60 % 60, s % 60);
    for (size_t i = 0; i < 19; ++i) out[i] = b[i];
    out[19] = 0;
}

void RtcClock::advance() { // 64-bit uptime: a millis() wrap cannot move the clock
    const uint32_t n = nowMs_();
    if (started_) up_ += static_cast<uint32_t>(n - lastMs_);
    started_ = true; lastMs_ = n;
}
bool RtcClock::readGood(RtcReading& r) {
    if (!dev_.read(r)) last_ = ClockState::NoDevice;
    else if (r.stopped) last_ = ClockState::Stopped;
    else if (!inRange(r.utc)) last_ = ClockState::OutOfRange;
    else return true;
    return false;
}
void RtcClock::poll(bool watering) {
    advance();
    if (watering || trust_ == Trust::Written || trust_ == Trust::Failed) return; // the day marks are not aligned with the chip
    if (tried_ && up_ - tryAt_ < (valid() ? kRtcPollMs : kRtcRetryMs)) return;
    tried_ = true; tryAt_ = up_;
    RtcReading r;
    if (!readGood(r)) return;
    if (trust_ == Trust::Yes) {
        if (gap(r.utc, utc()) > kRtcMaxStepSec) last_ = ClockState::Disagrees; else take(r.utc);
        return;
    }
    RtcReading again; // first time since boot: one noisy read must not become the time
    if (!readGood(again)) return;
    const uint32_t day = localDay(again.utc);
    if (gap(again.utc, r.utc) > kRtcMaxStepSec) last_ = ClockState::Disagrees;
    else if (known_ && ((day < knownDay_ && knownDay_ - day > kDayBack) || (day > knownDay_ && day - knownDay_ > kDayAhead))) last_ = ClockState::DayMismatch;
    else { take(again.utc); trust_ = Trust::Yes; }
}
bool RtcClock::valid() const { return trust_ == Trust::Yes && elapsed() - goodAt_ <= kRtcHoldMs; }
int64_t RtcClock::utc() const { return base_ + static_cast<int64_t>((elapsed() - goodAt_) / 1000); }
LocalTime RtcClock::now() const {
    const int64_t l = utc() + kLocalOffset, day = l / kDay;
    return LocalTime{static_cast<uint8_t>((day + 3) % 7), static_cast<uint16_t>(l % kDay / 60), static_cast<uint32_t>(day)};
}
ClockState RtcClock::state() const {
    if (valid()) return ClockState::Ok;
    if (trust_ == Trust::Written) return ClockState::NotSaved;
    return last_ == ClockState::Ok ? ClockState::Stale : last_;
}
bool RtcClock::write(int64_t t) {
    advance();
    trust_ = Trust::Failed;
    RtcReading r;
    if (!inRange(t)) { last_ = ClockState::OutOfRange; return false; }
    if (!dev_.write(t)) { last_ = ClockState::NoDevice; return false; }
    if (!readGood(r)) return false;
    if (gap(r.utc, t) > 2) { last_ = ClockState::Disagrees; return false; }
    take(r.utc); trust_ = Trust::Written;
    return true;
}

Status setClock(RtcClock& clock, DailyBudget& budget, Scheduler& sched, int64_t utc) {
    // A reboot immediately after the RTC write must not expose a fresh allowance.
    if (inRange(utc) && budget.dayKnown() && localDay(utc) > budget.watermarkDay() &&
        budget.alignDay(localDay(utc)) != Status::Ok) return Status::StorageError;
    if (!clock.write(utc)) return Status::ClockInvalid;
    const LocalTime t = clock.now();
    if (budget.alignDay(t.dayNumber) != Status::Ok || sched.alignTo(t.dayNumber, t.minuteOfDay) != Status::Ok) return Status::StorageError;
    clock.accept();
    return Status::Ok;
}
}
