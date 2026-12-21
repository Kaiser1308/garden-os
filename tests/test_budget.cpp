#include "Scheduler.h"
#include <cassert>
#include <initializer_list>
#include <cstdio>
#include <cstring>
using namespace garden;
struct Fake : Output {
    const BudgetRecord* durable = nullptr;
    uint32_t expectedCharge = 0;
    bool on[2] = {false, false};
    void allOff() override { on[0] = on[1] = false; } bool allInactive() const override { return !on[0] && !on[1]; }
    void energize(uint8_t z) override {
        if (durable) assert(durable->totalSec == expectedCharge);
        on[0] = on[1] = false; on[z] = true;
    }
};
struct Store : ConfigStorage { bool save(const ConfigState&) override { return true; } };
struct BStore : BudgetStore { // mock of durable storage
    bool* invalidate = nullptr;
    LocalTime* advanceMinute = nullptr;
    BudgetRecord rec; bool has = false, corrupt = false, failSave = false; int saves = 0;
    LoadResult load(BudgetRecord& o) override { if (corrupt) return LoadResult::Corrupt; if (!has) return LoadResult::Empty; o = rec; return LoadResult::Ok; }
    bool save(const BudgetRecord& r) override {
        if (failSave) return false;
        rec = r; has = true; ++saves;
        if (invalidate) *invalidate = false;
        if (advanceMinute) ++advanceMinute->minuteOfDay;
        return true;
    }
};
struct Clock : WallClock {
    bool ok = true; LocalTime t{0, 600, 100};
    bool valid() const override { return ok; }
    LocalTime now() const override { return t; }
};
struct Env {
    Fake f; IrrigationEngine e{f}; MemoryIdAllocator ids; Store st; ConfigManager m{e, ids, st};
    TaskManager q{m, e, 1800}; Clock clk; BStore bs; DailyBudget b;
    char d1[kIdLen], z1[kIdLen], d2[kIdLen], z2[kIdLen];
    explicit Env(uint32_t daily = 25, uint32_t cap = 0) : b(bs, cap) {
        e.begin(); e.unlock(); m.addObserver(&q);
        assert(m.createDevice(DeviceInput{"V1", 0, true}, d1) == Status::Ok);
        assert(m.createDevice(DeviceInput{"V2", 1, true}, d2) == Status::Ok);
        assert(m.createZone(ZoneInput{"A", "", "", d1, true, 10, 30, daily, 3}, z1) == Status::Ok);
        assert(m.createZone(ZoneInput{"B", "", "", d2, true, 10, 30, 100, 3}, z2) == Status::Ok);
        b.begin(); q.setBudget(&b, &clk);
    }
};
static int count = 0;
#define PASS(name) do { ++count; printf("PASS %s\n", name); } while (0)

int main() {
    { Env x; uint32_t id; uint32_t t = 0;
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::Ok && x.f.on[0]);
      assert(x.bs.has && x.bs.rec.entries[0].usedSec == 10 && x.b.usedSec(x.z1) == 10);
      PASS("reservation is durable before the valve opens"); }
    { Env x; uint32_t id, t = 0; // limit 25: 10 + 10 ok, third (10) rejected
      for (int i = 0; i < 2; ++i) { assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::Ok); t += 10000; x.q.tick(t); assert(!x.f.on[0]); }
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::DailyLimitExceeded);
      assert(!x.f.on[0] && x.q.queuedCount() == 0 && x.b.usedSec(x.z1) == 20);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, t, id) == Status::Ok); // exactly fills 25
      PASS("daily limit enforced (manual and exact fill)"); }
    { Env x; uint32_t id; x.bs.failSave = true;
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 0, id) == Status::Ok); // pre-check passes, reserve fails at dispatch
      assert(!x.f.on[0] && !x.q.running() && x.q.find(id)->status == TaskStatus::Failed && x.q.find(id)->reason == StopReason::StorageFault);
      assert(x.b.usedSec(x.z1) == 0);
      PASS("storage failure denies start and charges nothing"); }
    { Env x; uint32_t id; x.clk.ok = false;
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 0, id) == Status::ClockInvalid && !x.f.on[0]);
      x.clk.ok = true; x.clk.t.minuteOfDay = 1439;
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 0, id) == Status::MidnightGuard && !x.f.on[0]);
      x.clk.t.minuteOfDay = 1438; assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 0, id) == Status::Ok);
      PASS("invalid clock and last minute of the day block even manual starts"); }
    { Env x; uint32_t id, t = 0;
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, t, id) == Status::Ok); // 20 charged
      x.q.cancelTask(id, t + 3500); // ran 3.5 s -> rounds up to 4 s -> release 16
      assert(x.b.usedSec(x.z1) == 4 && !x.f.on[0]);
      PASS("manual stop releases unused time (elapsed rounded up)"); }
    { Env x; uint32_t id; x.bs.rec = BudgetRecord();
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 0, id) == Status::Ok);
      x.bs.failSave = true; x.q.stopZone(x.z1, 2000);
      assert(x.b.usedSec(x.z1) == 20 && !x.f.on[0]); // release failed: stays charged
      PASS("failed release keeps the reservation charged"); }
    { Env x; uint32_t a, b;
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 0, a) == Status::Ok);
      assert(x.q.enqueue(x.z2, 10, TaskSource::Manual, 0, b) == Status::Ok);
      x.q.stopAll(3500);
      assert(x.b.usedSec(x.z1) == 4 && x.b.usedSec(x.z2) == 0 && !x.f.on[0] && !x.f.on[1]);
      PASS("stop-all releases unused time and never charges the queued zone"); }
    { Env x; uint32_t id;
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 0, id) == Status::Ok);
      x.q.emergencyStop(1000); assert(x.b.usedSec(x.z1) == 20 && !x.f.on[0]);
      assert(x.m.updateZone(x.z1, ZoneInput{"A2", "", "", x.d1, false, 10, 30, 25, 3}, x.m.revision()) == Status::Ok);
      assert(x.b.usedSec(x.z1) == 20);
      PASS("emergency stop / config change do not refund"); }
    { Env x; uint32_t id, t = 0;
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, t, id) == Status::Ok);
      // simulated reboot mid-run: new objects, same durable store. Interrupted run stays charged, no task replay.
      Fake f2; IrrigationEngine e2(f2); MemoryIdAllocator ids2; Store st2; ConfigManager m2(e2, ids2, st2);
      TaskManager q2(m2, e2); DailyBudget b2(x.bs); e2.begin(); b2.begin(); q2.setBudget(&b2, &x.clk);
      assert(!f2.on[0] && !q2.running() && q2.queuedCount() == 0);
      assert(b2.usedSec(x.z1) == 20 && b2.watermarkDay() == 100);
      PASS("reboot keeps interrupted reservation charged; outputs off; no replay"); }
    { Env x; uint32_t id, t = 0;
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::Ok); t += 10000; x.q.tick(t);
      x.clk.t.dayNumber = 99; // clock rolled back
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::Ok); t += 10000; x.q.tick(t);
      assert(x.b.usedSec(x.z1) == 20 && x.b.watermarkDay() == 100);
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::DailyLimitExceeded);
      PASS("clock rollback cannot reset the budget"); }
    { Env x; uint32_t id, t = 0;
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::Ok); t += 10000; x.q.tick(t);
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::Ok); t += 10000; x.q.tick(t);
      x.clk.t.dayNumber = 101;
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::Ok);
      assert(x.b.usedSec(x.z1) == 10 && x.b.watermarkDay() == 101);
      PASS("new day resets counters"); }
    { Env x(100, 15); uint32_t id, t = 0; // global cap 15 s across zones
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::Ok); t += 10000; x.q.tick(t);
      assert(x.q.enqueue(x.z2, 10, TaskSource::Manual, t, id) == Status::DailyLimitExceeded);
      assert(x.q.enqueue(x.z2, 5, TaskSource::Manual, t, id) == Status::Ok);
      PASS("optional global cap spans zones"); }
    { BStore bs; bs.corrupt = true; DailyBudget b(bs); b.begin(); Clock c; uint32_t d;
      assert(b.faulted() && b.reserve("zone_001", 5, 100, c, d) == Status::StorageError && bs.saves == 0);
      bs.failSave = true; assert(!b.recoverFromFault() && b.faulted());
      bs.failSave = false; bs.corrupt = false; assert(b.recoverFromFault() && !b.faulted());
      assert(b.reserve("zone_001", 5, 100, c, d) == Status::Ok);
      PASS("corrupt store fails closed until explicit recovery"); }
    { Env x; uint32_t id, t = 0; // lowered limit applies immediately; queued task rechecked at dispatch
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::Ok);
      uint32_t id2; assert(x.q.enqueue(x.z2, 10, TaskSource::Manual, t, id2) == Status::Ok); // queued
      assert(x.m.updateZone(x.z2, ZoneInput{"B", "", "", x.d2, true, 5, 30, 5, 3}, x.m.revision()) == Status::Ok);
      assert(x.q.find(id2)->status == TaskStatus::Cancelled); // critical edit cancelled it
      assert(x.q.enqueue(x.z2, 10, TaskSource::Manual, t, id2) == Status::DailyLimitExceeded);
      PASS("lowering daily limit takes effect immediately"); }
    { Env x; // zone slots: deleted zones keep their budget slot until the day rolls (no reset-by-recreate)
      uint32_t id, t = 0; char z[kIdLen];
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::Ok); t += 10000; x.q.tick(t);
      assert(x.m.deleteZone(x.z1, x.m.revision()) == Status::Ok);
      assert(x.m.createZone(ZoneInput{"A", "", "", x.d1, true, 10, 30, 25, 3}, z) == Status::Ok);
      assert(x.b.usedSec(z) == 0 && x.b.totalSec() == 10); // aggregate still remembers it
      PASS("budget slot and total survive zone deletion"); }
    { Env x(100); uint32_t id, t = 0; x.clk.t.dayNumber = 500; // a wrong far-future day was recorded
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, t, id) == Status::Ok && x.b.watermarkDay() == 500);
      assert(x.b.alignDay(499) == Status::Ok && x.b.watermarkDay() == 500 && x.bs.saves == 1); // one day back: the mark stays
      x.bs.failSave = true; assert(x.b.alignDay(100) == Status::StorageError && x.b.watermarkDay() == 500); x.bs.failSave = false;
      assert(x.b.alignDay(100) == Status::Ok && x.b.watermarkDay() == 100 && x.bs.rec.day == 100 && x.b.usedSec(x.z1) == 20 && x.bs.rec.entries[0].usedSec == 20);
      assert(x.b.alignDay(466) == Status::Ok && x.b.watermarkDay() == 100);                    // +366: the normal day change handles it
      assert(x.b.alignDay(467) == Status::Ok && x.b.watermarkDay() == 467 && x.bs.rec.day == 467 && x.b.usedSec(x.z1) == 20 && x.b.totalSec() == 20); // a mistyped year must not refund anything
      PASS("setting the clock repairs a far-off day and keeps the seconds already used"); }
    { Env x; assert(x.b.alignDay(5) == Status::Ok && !x.b.dayKnown() && x.bs.saves == 0); // nothing recorded yet
      x.bs.corrupt = true; x.b.begin(); assert(x.b.alignDay(5) == Status::StorageError);
      PASS("aligning the day: no record is fine, a faulted budget is not"); }
    { Env x; uint32_t id, t = 0; x.clk.ok = false; // LED bench without an RTC
      assert(!x.q.benchBypass() && x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::ClockInvalid);
      x.q.setBenchBypass(true);
      assert(x.q.enqueue(x.z1, 10, TaskSource::Scheduled, t, id) == Status::ClockInvalid && !x.f.on[0]);
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::Ok && x.f.on[0] && x.b.usedSec(x.z1) == 0 && x.bs.saves == 0);
      x.q.cancelTask(id, 1000); assert(!x.f.on[0] && x.bs.saves == 0); // nothing reserved, nothing given back
      x.clk.ok = true; // valid clock: the bypass changes nothing
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, t = 2000, id) == Status::Ok && x.b.usedSec(x.z1) == 20); x.q.tick(t = 30000);
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id) == Status::DailyLimitExceeded);
      PASS("bench bypass: manual starts only, and only while the clock is invalid"); }
    { Env x; uint32_t a, s; x.q.setBenchBypass(true); // the clock is lost while a scheduled task waits
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 0, a) == Status::Ok && x.q.enqueue(x.z2, 10, TaskSource::Scheduled, 0, s) == Status::Ok);
      x.clk.ok = false; x.q.tick(10000);
      assert(!x.f.on[0] && !x.f.on[1] && x.q.find(s)->status == TaskStatus::Failed && x.q.find(s)->reason == StopReason::ClockInvalid);
      PASS("bench bypass never lets a waiting scheduled task run"); }
    { Env x(100); uint32_t id; assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 0, id) == Status::Ok);
      const int saves = x.bs.saves; assert(!x.b.recoverFromFault() && x.b.usedSec(x.z1) == 10 && x.bs.saves == saves); // not a "reset my quota" command
      PASS("recovery is refused while the budget is healthy"); }
    { Env x(100); uint32_t id;
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 0, id) == Status::Ok && x.b.usedSec(x.z1) == 20);
      x.e.lock(); // emergency lock between ticks: stopZone must NOT refund the locked task
      x.q.stopZone(x.z1, 1000);
      assert(x.b.usedSec(x.z1) == 20 && x.q.find(id)->reason == StopReason::EmergencyStop);
      x.e.unlock();
      assert(x.q.enqueue(x.z1, 20, TaskSource::Scheduled, 2000, id) == Status::Ok && x.b.usedSec(x.z1) == 40);
      x.e.lock(); // emergency lock between ticks: pause must NOT refund the locked task
      x.q.setAutomationPaused(true, 3000);
      assert(x.b.usedSec(x.z1) == 40 && x.q.find(id)->reason == StopReason::EmergencyStop);
      x.e.unlock();
      // extreme elapsed delta near UINT32_MAX must not wrap +999u and refund
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 10000, id) == Status::Ok && x.b.usedSec(x.z1) == 60);
      x.q.stopAll(10000u + 0xFFFFFE00u);
      assert(x.b.usedSec(x.z1) == 60);
      // alignDay must not overflow on UINT32_MAX
      assert(x.b.alignDay(UINT32_MAX) == Status::Ok && x.b.watermarkDay() == UINT32_MAX);
      assert(x.b.alignDay(100) == Status::Ok && x.b.watermarkDay() == 100);
      PASS("stopZone/pause never refund locked tasks; releaseUnused and alignDay are overflow-safe"); }
    { Env x(25, 30); uint32_t id;
      x.f.durable = &x.bs.rec;
      x.f.expectedCharge = 20;
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 0, id) == Status::Ok);
      assert(x.q.enqueue(x.z2, 10, TaskSource::Scheduled, 1, id) == Status::Ok);
      x.f.expectedCharge = 30;
      x.q.tick(20000);
      assert(x.f.on[1]);
      DailyBudget reboot(x.bs, 30); reboot.begin();
      x.clk.t.dayNumber = 99;
      assert(reboot.check(x.z1, 1, 25, x.clk) == Status::DailyLimitExceeded);
      x.clk.t.dayNumber = 100; x.clk.t.minuteOfDay = 1439;
      assert(reboot.check(x.z2, 1, 100, x.clk) == Status::MidnightGuard);
      x.clk.t.dayNumber = 101; x.clk.t.minuteOfDay = 0;
      uint32_t day = 0;
      x.bs.failSave = true;
      assert(reboot.reserve(x.z2, 5, 100, x.clk, day) == Status::StorageError);
      assert(reboot.totalSec() == 30 && x.bs.rec.day == 100);
      x.bs.failSave = false;
      assert(reboot.reserve(x.z2, 5, 100, x.clk, day) == Status::Ok && day == 101);
      assert(reboot.totalSec() == 5 && !reboot.release(x.z2, 10, 100));
      PASS("mixed starts persist before ON, rollback and failed rollover never refund the shared cap"); }
    { Env x; uint32_t day;
      assert(x.b.reserve(x.z1, UINT32_MAX, UINT32_MAX, x.clk, day) == Status::Ok);
      assert(x.b.reserve(x.z2, 1, 100, x.clk, day) == Status::DailyLimitExceeded);
      x.bs.rec.totalSec = 0;
      DailyBudget reboot(x.bs, 30); reboot.begin();
      assert(reboot.faulted() && reboot.check(x.z2, 1, 100, x.clk) == Status::StorageError);
      PASS("aggregate overflow and inconsistent durable total fail closed"); }
    for (bool stale : {false, true}) {
      Env x(25, 10); uint32_t id;
      x.clk.t.minuteOfDay = 1438;
      if (stale) x.bs.invalidate = &x.clk.ok;
      else x.bs.advanceMinute = &x.clk.t;
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 0, id) == Status::Ok);
      assert(x.q.find(id)->reason == StopReason::ClockInvalid && x.f.allInactive());
      assert(x.bs.rec.totalSec == 10 && x.b.totalSec() == 10);
      PASS(stale ? "RTC expires during save: no ON" : "midnight guard starts during save: no ON");
    }
    printf("%d passed\n", count);
}
