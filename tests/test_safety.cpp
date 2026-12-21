#include "Safety.h"
#include <cassert>
#include <cstdio>
using namespace garden;
struct Fake : Output {
    int energized = 0; bool on[2] = {false, false}, stuck = false; // stuck: readback says active even after allOff()
    void allOff() override { on[0] = on[1] = false; }
    bool allInactive() const override { return !stuck && !on[0] && !on[1]; }
    void energize(uint8_t z) override { on[0] = on[1] = false; on[z] = true; ++energized; }
};
struct Clock : WallClock { LocalTime t{0, 600, 100}; bool valid() const override { return true; } LocalTime now() const override { return t; } };
struct Store : ConfigStorage { bool save(const ConfigState&) override { return true; } };
struct LStore : LockStore {
    bool locked = false, has = false, corrupt = false, failSave = false; int saves = 0;
    LoadResult load(bool& l) override { if (corrupt) return LoadResult::Corrupt; if (!has) return LoadResult::Empty; l = locked; return LoadResult::Ok; }
    bool save(bool l) override { ++saves; if (failSave) return false; locked = l; has = true; return true; }
};
struct Stop : StopInput { bool down = false; bool asserted() override { return down; } };
struct Wdt : HardwareWatchdog {
    int feeds = 0; bool armedOk = true, feedOk = true;
    bool armed() override { return armedOk; }
    bool feed() override { ++feeds; return feedOk; }
};
struct BStore : BudgetStore {
    bool corrupt = false;
    LoadResult load(BudgetRecord&) override { return corrupt ? LoadResult::Corrupt : LoadResult::Empty; }
    Stop* press = nullptr; int saves = 0;
    bool save(const BudgetRecord&) override { ++saves; if (press) press->down = true; return true; }
};
struct Env {
    Fake f; IrrigationEngine e{f}; MemoryIdAllocator ids; Store st; ConfigManager m{e, ids, st};
    TaskManager q{m, e}; LStore ls; Stop stop; Wdt wdt; BStore bs; DailyBudget b{bs}; Clock clk;
    SafetySupervisor s{e, q, ls, stop, wdt, &b};
    char d1[kIdLen], z1[kIdLen];
    Env() {
        m.addObserver(&q);
        e.begin(); e.unlock();
        assert(m.createDevice(DeviceInput{"V1", 0, true}, d1) == Status::Ok);
        assert(m.createZone(ZoneInput{"A", "", "", d1, true, 10, 30, 100, 3}, z1) == Status::Ok);
        b.begin(); s.begin(0); assert(s.rearm(0) == Status::Ok);
    }
};
static int count = 0;
#define PASS(name) do { ++count; printf("PASS %s\n", name); } while (0)

int main() {
    { Env x; x.ls.has = x.ls.locked = true; x.s.begin(0);
      x.s.raiseFault(FaultReason::BootCheck, 1);
      assert(x.s.clearFault(2) == Status::SafetyFault && x.ls.saves == 0);
      assert(x.s.unlock(3) == Status::SafetyFault && !x.f.energized);
      PASS("a snapshot boot fault behind a persisted lock cannot be cleared"); }
    { Env x; uint32_t id;
      x.s.raiseFault(FaultReason::BootCheck, 1);
      assert(x.s.clearFault(2) == Status::SafetyFault && x.ls.locked && x.ls.saves == 1);
      assert(x.s.rearm(3) == Status::Ok && x.s.unlock(4) == Status::SafetyFault);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 5, id) == Status::SystemLocked && !x.f.energized);
      PASS("BootCheck cannot be cleared with usable zone data still in RAM"); }
    { Env x; uint32_t id;
      x.stop.down = true; x.s.poll(1); x.stop.down = false;
      assert(x.s.unlock(2) == Status::StopActive && x.s.clearFault(3) == Status::Ok);
      assert(x.ls.saves == 0 && x.s.unlock(4) == Status::StopActive);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 5, id) != Status::Ok && x.f.energized == 0);
      assert(x.s.rearm(6) == Status::Ok && x.e.state() == State::Locked);
      assert(x.s.unlock(7) == Status::Ok && x.f.energized == 0);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 8, id) == Status::Ok && x.f.on[0]);
      PASS("clearfault cannot substitute for rearm; only a fresh start energizes"); }
    { Env x; uint32_t id;
      x.s.raiseFault(FaultReason::Manual, 1);
      x.s.raiseFault(FaultReason::BootCheck, 2);
      assert(x.s.clearFault(3) == Status::SafetyFault && x.ls.locked && x.ls.saves == 1);
      assert(x.s.unlock(4) == Status::SafetyFault);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 5, id) != Status::Ok && !x.f.energized);
      x.s.begin(6); // successful boot checks, durable lock still set
      assert(x.s.clearFault(7) == Status::Ok && x.s.unlock(8) == Status::StopActive);
      assert(x.s.rearm(9) == Status::Ok && x.s.unlock(10) == Status::Ok);
      PASS("failed boot behind another fault requires a clean boot and explicit recovery"); }
    { Env x; assert(x.s.unlock(1) == Status::Ok);
      x.stop.down = true; assert(x.s.clearFault(2) == Status::StopActive);
      x.stop.down = false; x.s.begin(3);
      assert(x.s.unlock(4) == Status::StopActive && x.s.rearm(5) == Status::Ok);
      x.f.stuck = true; assert(x.s.unlock(6) == Status::OutputActive && x.e.state() == State::Locked);
      PASS("reset after release cannot bypass rearm; unlock checks both pads again"); }
    { Env x; uint32_t id;
      assert(x.e.state() == State::Locked && !x.f.on[0] && x.s.mode() == SafetyMode::Locked);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 0, id) == Status::SystemLocked);
      assert(x.s.unlock(1) == Status::Ok && x.s.mode() == SafetyMode::Ready);
      PASS("boot: outputs off, locked, explicit unlock needed"); }
    { Env x; x.ls.has = true; x.ls.locked = true; x.s.begin(0);
      assert(x.s.mode() == SafetyMode::Fault && x.s.unlock(1) == Status::SafetyFault && x.e.state() == State::Locked);
      assert(x.s.clearFault(2) == Status::Ok && x.e.state() == State::Locked && !x.ls.locked); // clear != unlock
      assert(x.s.unlock(3) == Status::StopActive && x.s.rearm(4) == Status::Ok && x.s.unlock(5) == Status::Ok);
      PASS("persistent lock survives reboot; recovery and unlock are separate acts"); }
    { Env x; x.ls.corrupt = true; x.s.begin(0);
      assert(x.s.mode() == SafetyMode::Fault && x.s.unlock(1) == Status::SafetyFault);
      assert(x.s.clearFault(2) == Status::SafetyFault && !x.ls.saves);
      PASS("unreadable lock store fails closed"); }
    { Env x; x.bs.corrupt = true; x.b.begin(); x.s.begin(0);
      assert(x.s.mode() == SafetyMode::Fault && x.s.clearFault(1) == Status::SafetyFault);
      PASS("faulted budget blocks boot and fault clearing"); }
    { Env x; uint32_t id; assert(x.s.unlock(1) == Status::Ok);
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 10, id) == Status::Ok && x.f.on[0]);
      x.stop.down = true; x.s.poll(20);
      assert(!x.f.on[0] && x.e.state() == State::Locked && x.s.stopLatched() && !x.q.running());
      assert(x.s.unlock(30) == Status::StopActive); // still held
      x.stop.down = false; assert(x.s.unlock(40) == Status::StopActive); // released but not rearmed
      assert(x.s.rearm(50) == Status::Ok && x.e.state() == State::Locked && !x.q.running()); // rearm does not unlock/resume
      assert(x.s.unlock(60) == Status::Ok && !x.f.on[0] && !x.q.running());
      PASS("physical STOP latches; needs release + rearm + explicit unlock; no resume"); }
    { Env x; uint32_t id; assert(x.s.unlock(1) == Status::Ok);
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 10, id) == Status::Ok);
      x.stop.down = true; x.s.poll(20); x.stop.down = false;
      x.f.stuck = true;
      assert(x.s.rearm(30) == Status::OutputActive && x.s.stopLatched());
      x.f.stuck = false;
      assert(x.s.rearm(40) == Status::Ok && !x.s.stopLatched());
      PASS("rearm refused while output readback is active; ok once inactive"); }
    { Env x; assert(x.s.unlock(1) == Status::Ok);
      x.stop.down = true; x.f.stuck = true; x.s.poll(20);
      assert(x.s.stopLatched() && x.s.mode() == SafetyMode::Fault && x.s.faultReason() == FaultReason::StopAsserted);
      x.s.poll(30); assert(x.s.faultReason() == FaultReason::StopAsserted);
      PASS("stuck output under STOP raises fault"); }
    { Env x; assert(x.s.unlock(1) == Status::Ok);
      x.stop.down = true; x.f.stuck = true; x.s.poll(20); x.stop.down = false;
      assert(x.s.mode() == SafetyMode::Fault && x.s.stopLatched());
      assert(x.s.clearFault(30) == Status::OutputActive);
      assert(x.s.mode() == SafetyMode::Fault && x.s.stopLatched() && x.s.unlock(31) == Status::SafetyFault);
      x.f.stuck = false;
      assert(x.s.clearFault(40) == Status::Ok && x.s.mode() == SafetyMode::Locked && x.s.stopLatched());
      PASS("clearFault refused while output readback is active; ok once inactive"); }
    { Env x; x.stop.down = true; x.s.begin(0);
      assert(x.s.stopLatched() && x.s.unlock(1) == Status::StopActive && x.s.rearm(1) == Status::StopActive);
      PASS("STOP held at boot blocks unlock"); }
    { Env x; uint32_t id; assert(x.s.unlock(1) == Status::Ok);
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 100, id) == Status::Ok);
      x.s.poll(200); x.s.poll(300); assert(x.f.on[0] && x.s.mode() == SafetyMode::Ready);
      x.s.poll(300 + kLoopStallMs + 1); // loop was blocked
      assert(!x.f.on[0] && x.s.mode() == SafetyMode::Fault && x.s.faultReason() == FaultReason::LoopStall && x.ls.locked && x.s.stalls() == 1);
      assert(x.s.unlock(5000) == Status::SafetyFault);
      PASS("loop stall while running => outputs off, durable fault lock"); }
    { Env x; assert(x.s.unlock(1) == Status::Ok);
      x.s.poll(10); x.s.poll(10 + 60000); // idle gap is harmless
      assert(x.s.mode() == SafetyMode::Ready && x.s.stalls() == 0);
      PASS("long idle gap is not a fault"); }
    { Env x; x.ls.failSave = true; x.s.raiseFault(FaultReason::Manual, 5);
      assert(x.s.mode() == SafetyMode::Fault && x.e.state() == State::Locked && x.s.unlock(6) == Status::SafetyFault);
      assert(x.s.clearFault(7) == Status::StorageError && x.s.mode() == SafetyMode::Fault);
      PASS("fault stays locked in RAM if durable save fails; clear needs durable save"); }
    { Env x; int before = x.wdt.feeds; x.s.poll(1); x.s.poll(2); assert(x.wdt.feeds == before + 2);
      PASS("watchdog fed once per completed loop pass"); }
    { Env x; uint32_t id, t = 0; assert(x.s.unlock(1) == Status::Ok);
      for (int i = 0; i < 3; ++i) { // STOP works even if the queue is saturated with a busy engine
          x.q.enqueue(x.z1, 10, TaskSource::Manual, t, id); }
      x.stop.down = true; x.s.poll(5); assert(!x.f.on[0] && x.q.queuedCount() == 0);
      PASS("STOP priority independent of queue state"); }
    { Env x; x.wdt.armedOk = false; x.s.begin(0);
      assert(x.s.mode() == SafetyMode::Fault && x.s.faultReason() == FaultReason::Watchdog && x.e.state() == State::Locked && !x.f.on[0]);
      assert(x.s.unlock(1) == Status::SafetyFault && x.e.state() == State::Locked);
      PASS("watchdog not armed at boot => Fault, locked, outputs off"); }
    { Env x; x.wdt.armedOk = false; x.s.begin(0);
      assert(x.s.mode() == SafetyMode::Fault && x.s.clearFault(1) == Status::SafetyFault && x.s.mode() == SafetyMode::Fault);
      x.wdt.armedOk = true;
      assert(x.s.clearFault(2) == Status::Ok && x.e.state() == State::Locked && x.s.mode() == SafetyMode::Locked);
      PASS("clearFault refused while watchdog not armed; allowed once armed, still locked"); }
    { Env x; uint32_t id; assert(x.s.unlock(1) == Status::Ok);
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 100, id) == Status::Ok);
      x.s.poll(200); assert(x.f.on[0]);
      x.wdt.feedOk = false; x.s.poll(300);
      assert(!x.f.on[0] && x.s.mode() == SafetyMode::Fault && x.s.faultReason() == FaultReason::Watchdog && x.ls.locked);
      assert(x.s.unlock(400) == Status::SafetyFault);
      PASS("watchdog feed rejected => outputs off, durable lock"); }
    { Env x; assert(x.s.unlock(1) == Status::Ok);
      for (uint32_t t = 10; t < 50; t += 10) x.s.poll(t);
      assert(x.s.mode() == SafetyMode::Ready && x.e.state() != State::Locked && !x.ls.locked);
      PASS("watchdog armed and feeding => no fault"); }
    { Env x; uint32_t id; assert(x.s.unlock(1) == Status::Ok);
      // kQueueCap (16) is unreachable: the queue allows one task per zone, a zone needs its own device (DeviceInUse),
      // and channelGpio() maps only channels 0 and 1 (LED bench GPIO25/26), so at most 2 zones exist.
      // Maximum reachable fill = 1 running + 1 queued.
      char d2[kIdLen], z2[kIdLen];
      assert(x.m.createDevice(DeviceInput{"V2", 1, true}, d2) == Status::Ok);
      assert(x.m.createZone(ZoneInput{"B", "", "", d2, true, 10, 30, 100, 3}, z2) == Status::Ok);
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 10, id) == Status::Ok);
      assert(x.q.enqueue(z2, 10, TaskSource::Manual, 10, id) == Status::Ok);
      assert(x.q.running() && x.q.queuedCount() == 1 && x.f.on[0]);
      x.stop.down = true; x.s.poll(20);
      assert(x.q.queuedCount() == 0 && !x.q.running() && !x.f.on[0] && !x.f.on[1] && x.e.state() == State::Locked);
      x.stop.down = false;
      assert(x.s.rearm(30) == Status::Ok && x.s.unlock(40) == Status::Ok);
      for (uint32_t t = 50; t < 60000; t += 500) { x.s.poll(t); x.q.tick(t); assert(!x.f.on[0] && !x.f.on[1] && !x.q.running() && x.q.queuedCount() == 0); }
      PASS("stop_with_full_queue_flushes_and_never_replays"); }
    { Env x; uint32_t id; assert(x.s.unlock(1) == Status::Ok);
      assert(!x.s.stopActive());
      x.stop.down = true; assert(x.s.stopActive()); // live read, no poll needed
      x.stop.down = false; assert(x.s.stopActive() && x.s.stopLatched()); // a STOP seen by stopActive() is latched (M1)
      x.s.enforceStop(3); assert(x.e.state() == State::Locked);             // the latch alone locks the engine
      assert(x.s.rearm(5) == Status::Ok && !x.s.stopActive() && x.e.state() == State::Locked); // rearm never unlocks
      assert(x.s.unlock(6) == Status::Ok);                                     // explicit unlock before any new start
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 10, id) == Status::Ok && x.f.on[0]);
      const int feeds = x.wdt.feeds;
      x.stop.down = true; x.s.enforceStop(20);
      assert(!x.f.on[0] && x.e.state() == State::Locked && x.s.stopLatched() && x.s.stopActive() && !x.q.running());
      assert(x.wdt.feeds == feeds); // enforceStop never feeds the watchdog
      x.stop.down = false; assert(x.s.stopActive()); // latched until rearm
      assert(x.s.rearm(30) == Status::Ok && !x.s.stopActive());
      PASS("enforceStop latches and flushes without feeding the watchdog; stopActive reads live and latches"); }
    { Env x; assert(x.s.unlock(1) == Status::Ok);
      EventLog ev; x.s.setLog(&ev); const int saves0 = x.ls.saves;
      x.stop.down = true; x.f.stuck = true; x.wdt.feedOk = false; // double fault: stuck output under STOP + rejected watchdog feed
      for (uint32_t t = 20; t < 220; t += 10) { x.s.poll(t); x.s.enforceStop(t + 1); x.s.raiseFault(FaultReason::Manual, t + 2); }
      assert(x.s.mode() == SafetyMode::Fault && x.s.faultReason() == FaultReason::StopAsserted); // first fault's reason is kept
      assert(x.ls.saves == saves0 + 1 && x.ls.locked); // one durable (flash) write, not one per pass
      assert(ev.size() == 1);                          // one FaultRaised entry, not one per pass
      assert(!x.f.on[0] && !x.f.on[1] && x.e.state() == State::Locked); // outputs still forced off on every call
      PASS("double fault: one durable save and one log entry, first reason kept"); }
    { Env x; uint32_t id; assert(x.s.unlock(1) == Status::Ok);
      char d2[kIdLen], z2[kIdLen];
      assert(x.m.createDevice(DeviceInput{"V2", 1, true}, d2) == Status::Ok);
      assert(x.m.createZone(ZoneInput{"B", "", "", d2, true, 10, 30, 100, 3}, z2) == Status::Ok);
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 10, id) == Status::Ok && x.q.enqueue(z2, 10, TaskSource::Manual, 10, id) == Status::Ok);
      assert(x.f.on[0] && x.q.queuedCount() == 1);
      x.stop.down = true; assert(x.s.stopActive()); // STOP seen only by a command source (network task), not by the loop
      x.stop.down = false;                          // released before the loop polls (loop stalled past the release window)
      assert(x.s.stopLatched() && x.s.stopActive() && x.s.unlock(15) == Status::StopActive);
      x.s.poll(20); x.q.tick(20); x.q.tick(20000);   // next loop pass: the latch alone locks and flushes
      assert(!x.f.on[0] && !x.f.on[1] && !x.q.running() && x.q.queuedCount() == 0 && x.e.state() == State::Locked && x.s.stopLatched());
      assert(x.s.rearm(30) == Status::Ok && x.e.state() == State::Locked);   // rearm never unlocks
      assert(x.s.unlock(40) == Status::Ok && !x.q.running() && !x.f.on[0] && !x.f.on[1]); // and nothing resumes
      PASS("STOP seen only via stopActive() stays latched after release; next pass locks and flushes"); }
    { Env x; uint32_t id; assert(x.s.unlock(1) == Status::Ok && x.e.state() != State::Locked && !x.q.running());
      x.stop.down = true; assert(x.s.stopActive()); // idle, nothing running: STOP seen only via stopActive()
      x.stop.down = false;                          // released before the loop's next pass
      x.s.poll(20);
      assert(x.e.state() == State::Locked && x.s.stopLatched()); // the latch alone locks, no output needs to be active
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 25, id) == Status::SystemLocked && !x.f.on[0]);
      assert(x.s.rearm(30) == Status::Ok && x.e.state() == State::Locked);
      assert(x.q.enqueue(x.z1, 10, TaskSource::Manual, 35, id) == Status::SystemLocked && !x.f.on[0]); // still locked until unlock
      assert(x.s.unlock(40) == Status::Ok && x.q.enqueue(x.z1, 10, TaskSource::Manual, 45, id) == Status::Ok);
      PASS("idle: a latch set via stopActive() locks the engine on the next pass; release -> rearm -> unlock"); }
    { Env x; uint32_t id; x.q.setBudget(&x.b, &x.clk); // STOP is pressed while the budget is being written to flash
      assert(x.s.unlock(1) == Status::Ok); x.bs.press = &x.stop;
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 2, id) == Status::Ok);
      assert(x.f.energized == 0 && !x.q.running() && x.q.find(id)->status == TaskStatus::Cancelled && x.q.find(id)->reason == StopReason::EmergencyStop && x.b.usedSec(x.z1) == 0);
      x.stop.down = false; x.s.poll(3); assert(x.e.state() == State::Locked && x.s.unlock(4) == Status::StopActive); // latched
      PASS("STOP pressed during the durable reservation: the valve never opens"); }
    { Env x; EventLog ev; x.s.setLog(&ev);
      assert(x.s.rearm(10) == Status::Ok && ev.size() == 0); // not latched: no fake Rearmed event
      x.stop.down = true; x.s.poll(20); assert(x.s.stopLatched());
      x.stop.down = false; assert(x.s.rearm(30) == Status::Ok && !x.s.stopLatched());
      assert(ev.size() == 1 && ev.at(0)->type == EventType::Rearmed && ev.at(0)->tsMs == 30);
      PASS("rearm emits EventType::Rearmed only when clearing an active STOP latch"); }
    { Env x; uint32_t id; x.q.setBudget(&x.b, &x.clk); // STOP already asserted before dispatch: zero flash writes
      assert(x.s.unlock(1) == Status::Ok);
      const int saves0 = x.bs.saves;
      x.stop.down = true; // asserted without poll yet
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 2, id) == Status::Ok);
      assert(x.f.energized == 0 && x.bs.saves == saves0 && x.q.find(id)->status == TaskStatus::Cancelled && x.q.find(id)->reason == StopReason::EmergencyStop);
      PASS("STOP already asserted before dispatch skips budget flash write and never energizes"); }
    printf("%d passed\n", count);
}
