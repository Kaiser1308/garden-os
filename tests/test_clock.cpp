#include "RtcClock.h"
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace garden;
static uint32_t ms = 0;
static uint32_t nowMs() { return ms; }
// A DS3231 that keeps its own time (wall_), independent of the CPU's millis().
struct Dev : RtcDevice {
    int64_t utc = 0; bool ok = true, stopped = false, failWrite = false, ignoreWrite = false; int reads = 0; int64_t glitch = 0; // glitch: added to the next read only
    bool read(RtcReading& o) override { ++reads; if (!ok) return false; o.utc = utc + glitch; glitch = 0; o.stopped = stopped; return true; }
    bool write(int64_t t) override { if (!ok || failWrite) return false; if (!ignoreWrite) { utc = t; stopped = false; } return true; }
};
static int64_t at(const char* local) { int64_t u = 0; assert(parseLocalTime(local, u)); return u; }
struct Env {
    Dev d; RtcClock c{d, nowMs};
    explicit Env(const char* local = "2026-12-03 15:20:00", uint32_t start = 0) { ms = start; d.utc = at(local); }
    void run(uint32_t msec, bool watering = false) { for (uint32_t i = 0; i < msec; i += 1000) { const uint32_t s = msec - i < 1000 ? msec - i : 1000; ms += s; if (s == 1000) ++d.utc; c.poll(watering); } }
};
static int count = 0;
#define PASS(name) do { ++count; printf("PASS %s\n", name); } while (0)

int main() {
    { Env x("2026-12-04 00:00:00"); assert(x.d.utc == 1796317200); // = 2026-12-03 17:00:00 UTC
      x.c.poll(false); assert(x.c.valid());
      const LocalTime t = x.c.now(); assert(t.weekday == 4 && t.minuteOfDay == 0 && t.dayNumber == 20791);
      Env y("2026-12-03 23:59:59"); y.c.poll(false); const LocalTime u = y.c.now();
      assert(u.weekday == 3 && u.minuteOfDay == 1439 && u.dayNumber == 20790);
      PASS("UTC is shown as UTC+7 with the right weekday and day number"); }
    { const char* days[] = {"2026-01-01 07:00:00", "2028-02-29 12:34:56", "2028-03-01 00:00:00", "2099-12-31 23:59:59"};
      for (const char* s : days) { uint8_t r[16] = {0}, w[7]; encodeDs3231(at(s), w); memcpy(r, w, 7); RtcReading o; assert(decodeDs3231(r, o) && o.utc == at(s) && !o.stopped); }
      uint8_t r[16] = {0x56, 0x34, 0x05, 0x02, 0x29, 0x02, 0x28}; RtcReading o;
      assert(decodeDs3231(r, o) && o.utc == at("2028-02-29 12:34:56"));
      r[15] = 0x80; assert(decodeDs3231(r, o) && o.stopped); r[15] = 0x08; assert(decodeDs3231(r, o) && !o.stopped);
      uint8_t b[16]; const struct { int i; uint8_t v; } bad[] = {{0, 0x60}, {0, 0x5A}, {1, 0x60}, {2, 0x24}, {2, 0x45}, {4, 0x00}, {4, 0x30}, {5, 0x00}, {5, 0x13}, {5, 0x82}, {6, 0xA0}};
      for (auto& x : bad) { memcpy(b, r, 16); b[x.i] = x.v; assert(!decodeDs3231(b, o)); } // BCD, ranges, 12 h mode, 30 Feb, century bit
      memset(b, 0xFF, 16); assert(!decodeDs3231(b, o)); // floating bus
      PASS("DS3231 registers: round trip, oscillator-stop flag, garbage refused"); }
    { int64_t u; const char* bad[] = {"2026-02-30 10:00:00", "2025-12-31 23:59:59", "2100-01-01 00:00:00", "2026-12-03 24:00:00", "2026-12-03 10:60:00", "2026-12-03 10:00:60",
          "2026-13-01 10:00:00", "2026-00-01 10:00:00", "2026-12-00 10:00:00", "2026-12-03 10:00", "2026-12-03 10:00:00 ", " 2026-12-03 10:00:00", "2026-12-03T10:00:00", "2026-12-+3 10:00:00", ""};
      for (const char* s : bad) assert(!parseLocalTime(s, u));
      assert(!parseLocalTime(nullptr, u) && parseLocalTime("2026-12-03 15:20:00", u) && u == 1796286000);
      PASS("only a real date and time in 2026..2099 is accepted"); }
    { Env x; x.d.ok = false; x.c.poll(false); assert(!x.c.valid() && x.c.state() == ClockState::NoDevice);
      Env s; s.d.stopped = true; s.c.poll(false); assert(!s.c.valid() && s.c.state() == ClockState::Stopped);
      Env a; a.d.utc = at("2026-01-01 00:00:00") - 1; a.c.poll(false); assert(!a.c.valid() && a.c.state() == ClockState::OutOfRange);
      Env b; b.d.utc = at("2099-12-31 23:59:59") + 1; b.c.poll(false); assert(!b.c.valid() && b.c.state() == ClockState::OutOfRange);
      Env n; assert(!n.c.valid()); // never polled
      PASS("no device, stopped oscillator and impossible year are not valid"); }
    { Env x; x.d.glitch = 7200; x.c.poll(false); assert(!x.c.valid() && x.c.state() == ClockState::Disagrees); // one noisy read at boot never becomes the time
      x.run(9000); assert(!x.c.valid()); x.run(1000); assert(x.c.valid() && x.c.state() == ClockState::Ok);
      assert(x.c.now().minuteOfDay == 15 * 60 + 20);
      PASS("boot needs two agreeing reads"); }
    { Env x; x.c.poll(false); const uint16_t m = x.c.now().minuteOfDay;
      x.d.utc += 61; x.run(60000); assert(x.c.valid() && x.c.now().minuteOfDay == m + 1); // rejected: still counting by itself
      Env y; y.c.poll(false); y.d.utc += 59; y.run(60000); y.run(1000); assert(y.c.valid() && y.c.now().minuteOfDay == m + 2); // drift accepted
      PASS("a jump over 60 s is ignored, smaller drift is followed"); }
    { Env x; x.c.poll(false); x.d.ok = false;
      x.run(600000); assert(x.c.valid());
      ms += 1; x.c.poll(false); assert(!x.c.valid() && x.c.state() == ClockState::NoDevice);
      x.d.ok = true; x.run(10000); assert(x.c.valid());
      Env y; y.c.poll(false); y.d.utc -= 86400; y.run(700000); assert(!y.c.valid() && y.c.state() == ClockState::Disagrees);
      y.d.utc += 86400; y.run(10000); assert(y.c.valid());
      PASS("keeps time 10 minutes without the RTC, then invalid; recovers when it agrees again"); }
    { const uint32_t D = 20790; const struct { const char* t; bool ok; } v[] = {{"2026-12-02 12:00:00", true}, {"2026-12-01 12:00:00", false}, {"2027-12-04 12:00:00", true}, {"2027-12-05 12:00:00", false}};
      for (auto& k : v) { Env x(k.t); x.c.setKnownDay(D); x.c.poll(false); assert(x.c.valid() == k.ok && x.c.state() == (k.ok ? ClockState::Ok : ClockState::DayMismatch)); }
      PASS("boot time must fit the saved day: -1 .. +366 days"); }
    { Env x; x.c.poll(true); assert(x.d.reads == 0); x.c.poll(false); assert(x.d.reads == 2); // two reads to trust the first time
      x.run(59000); assert(x.d.reads == 2); x.run(1000); assert(x.d.reads == 3);
      x.run(120000, true); assert(x.d.reads == 3 && x.c.valid()); x.run(1000); assert(x.d.reads == 4);
      Env y; y.d.ok = false; y.c.poll(false); assert(y.d.reads == 1); y.run(9000); assert(y.d.reads == 1); y.run(1000); assert(y.d.reads == 2);
      PASS("never reads while watering; every 60 s, or 10 s while invalid"); }
    { Env x("2026-12-03 15:20:00", UINT32_MAX - 30000u); x.c.poll(false);
      for (int i = 1; i <= 120; ++i) { x.run(1000); assert(x.c.valid() && x.c.now().minuteOfDay == 15 * 60 + 20 + i / 60); }
      PASS("millis() wrap does not move the clock"); }
    { Env x; x.c.poll(false); const int64_t t = at("2026-12-10 08:00:00");
      assert(x.c.write(t) && !x.c.valid() && x.c.state() == ClockState::NotSaved); x.run(120000); assert(!x.c.valid()); // until accept()
      x.c.accept(); assert(x.c.valid() && x.c.now().minuteOfDay == 8 * 60 + 2);
      x.d.failWrite = true; assert(!x.c.write(t) && !x.c.valid()); x.c.accept(); assert(!x.c.valid());
      x.run(120000); assert(!x.c.valid() && x.c.state() == ClockState::NoDevice); // the day marks were not aligned: never trusted again by itself
      x.d.failWrite = false; x.d.ignoreWrite = true; assert(!x.c.write(at("2026-12-20 08:00:00")) && !x.c.valid());
      Env s; s.d.stopped = true; s.c.poll(false); assert(s.c.write(t)); s.c.accept(); assert(s.c.valid()); // lost power: setting the time recovers
      PASS("setting the time is verified and counts only after accept()"); }
    printf("%d passed\n", count);
}
