#include "Scheduler.h"
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace garden;
struct Fake : Output {
    bool on[2] = {false, false}; int energizeCalls = 0;
    void allOff() override { on[0] = on[1] = false; } bool allInactive() const override { return !on[0] && !on[1]; }
    void energize(uint8_t z) override { assert(z < 2); on[0] = on[1] = false; on[z] = true; ++energizeCalls; }
};
struct Store : ConfigStorage { bool fail = false; bool save(const ConfigState&) override { return !fail; } };
struct Clock : WallClock {
    bool ok = true; LocalTime t{0, 0, 100};
    bool valid() const override { return ok; }
    LocalTime now() const override { return t; }
    void set(uint8_t wd, uint16_t min, uint32_t day) { t.weekday = wd; t.minuteOfDay = min; t.dayNumber = day; }
};
struct Env {
    Fake f; IrrigationEngine e{f}; MemoryIdAllocator ids; Store st; ConfigManager m{e, ids, st};
    TaskManager q{m, e, 30}; Clock clk; Scheduler sc{m, q, clk};
    char d1[kIdLen], d2[kIdLen], z1[kIdLen], z2[kIdLen];
    Env(uint8_t p1 = 3, uint8_t p2 = 3) {
        e.begin(); e.unlock(); m.addObserver(&q); m.addObserver(&sc);
        assert(m.createDevice(DeviceInput{"Van 1", 0, true}, d1) == Status::Ok);
        assert(m.createDevice(DeviceInput{"Van 2", 1, true}, d2) == Status::Ok);
        assert(m.createZone(ZoneInput{"A", "", "", d1, true, 10, 30, 120, p1}, z1) == Status::Ok);
        assert(m.createZone(ZoneInput{"B", "", "", d2, true, 10, 30, 120, p2}, z2) == Status::Ok);
    }
};
static int count = 0;
#define PASS(name) do { ++count; printf("PASS %s\n", name); } while (0)

int main() {
    { Env x; uint32_t t1;
      assert(x.q.enqueue(x.z1, 0, TaskSource::Manual, 1000, t1) == Status::Ok);
      assert(x.q.running() && x.q.running()->id == t1 && x.f.on[0] && x.q.running()->durationSec == 10);
      x.q.tick(1000 + 9999); assert(x.f.on[0]);
      x.q.tick(1000 + 10000); assert(!x.f.on[0] && !x.q.running());
      assert(x.q.find(t1)->status == TaskStatus::Completed && x.q.find(t1)->reason == StopReason::DurationReached);
      PASS("immediate dispatch, completes at deadline, outputs off"); }
    { Env x; uint32_t a, b;
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 0, a) == Status::Ok);
      assert(x.q.enqueue(x.z2, 5, TaskSource::Manual, 0, b) == Status::Ok);
      assert(x.q.running()->id == a && x.q.queuedCount() == 1 && !x.f.on[1]); // one active zone only
      x.q.tick(5000); assert(x.q.running() && x.q.running()->id == b && x.f.on[1] && !x.f.on[0]);
      PASS("second task waits; runs after first; one active zone"); }
    { Env x; uint32_t a;
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 0, a) == Status::Ok);
      uint32_t d; assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 1, d) == Status::DuplicateTask); // active
      uint32_t b; assert(x.q.enqueue(x.z2, 5, TaskSource::Scheduled, 1, b) == Status::Ok);
      assert(x.q.enqueue(x.z2, 5, TaskSource::Manual, 2, d) == Status::DuplicateTask); // queued
      assert(x.q.queuedCount() == 1);
      PASS("no duplicate active/queued task for a zone"); }
    { Env x; uint32_t a, b, c;
      // priority: manual beats scheduled even with worse zone priority; then zone priority; then FIFO
      Env y(5, 2); uint32_t r, s;
      assert(y.q.enqueue(y.z1, 5, TaskSource::Manual, 0, r) == Status::Ok);        // runs now
      assert(y.q.enqueue(y.z2, 5, TaskSource::Scheduled, 1, s) == Status::Ok);
      y.q.tick(5000); assert(y.q.running()->id == s);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 0, a) == Status::Ok);
      assert(x.q.enqueue(x.z2, 5, TaskSource::Scheduled, 1, b) == Status::Ok);
      (void)c;
      PASS("dispatch order basics"); }
    { // manual beats scheduled; scheduled ties sort by zone priority
      Env x(5, 2); uint32_t a, s1, s2;
      // occupy engine with a bench start so both tasks stay queued
      assert(x.e.start(0, 5, 0) == Result::Ok);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Scheduled, 1, s1) == Status::Ok);
      assert(x.q.enqueue(x.z2, 5, TaskSource::Scheduled, 2, s2) == Status::Ok);
      assert(x.q.queuedCount() == 2 && !x.q.running());
      x.q.tick(5000);
      assert(x.q.running()->id == s2); // zone B priority 2 beats zone A priority 5 despite later enqueue
      Env y; uint32_t m1, m2, sc1;
      assert(y.e.start(0, 5, 0) == Result::Ok);
      assert(y.q.enqueue(y.z1, 5, TaskSource::Scheduled, 1, sc1) == Status::Ok);
      assert(y.q.enqueue(y.z2, 5, TaskSource::Manual, 2, m1) == Status::Ok);
      y.q.tick(5000); assert(y.q.running()->id == m1); // manual first
      (void)a; (void)m2;
      PASS("manual before scheduled, then zone priority"); }
    { Env x(3, 3); uint32_t a, b;
      assert(x.e.start(0, 5, 0) == Result::Ok);
      assert(x.q.enqueue(x.z2, 5, TaskSource::Scheduled, 1, a) == Status::Ok);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Scheduled, 2, b) == Status::Ok);
      x.q.tick(5000); assert(x.q.running()->id == a); // equal priority: FIFO
      PASS("equal priority keeps FIFO order"); }
    { Env x; uint32_t a, b;
      assert(x.e.start(0, 60, 0) == Result::Ok); // engine owned elsewhere
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 10, a) == Status::Ok);
      x.q.tick(10 + 29999); assert(x.q.find(a)->status == TaskStatus::Queued);
      x.q.tick(10 + 30000); assert(x.q.find(a)->status == TaskStatus::Expired && x.q.find(a)->reason == StopReason::QueueTimeout);
      assert(x.q.queuedCount() == 0 && x.f.energizeCalls == 1);
      (void)b; PASS("queued task expires on monotonic timeout and never runs"); }
    { Env x; uint32_t a; const uint32_t near = 0xFFFFFF00u;
      assert(x.e.start(0, 1, near) == Result::Ok);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, near + 1, a) == Status::Ok);
      x.q.tick(near + 1000); // engine done, task dispatched
      assert(x.q.running() && x.q.running()->id == a);
      x.q.tick(near + 1000 + 5000); // wraps past 2^32
      assert(!x.q.running() && x.q.find(a)->status == TaskStatus::Completed);
      PASS("millis rollover handled in queue timing"); }
    { Env x; uint32_t a, b;
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 0, a) == Status::Ok);
      assert(x.q.enqueue(x.z2, 5, TaskSource::Manual, 0, b) == Status::Ok);
      assert(x.q.cancelTask(b, 1) == Status::Ok && x.q.find(b)->status == TaskStatus::Cancelled);
      assert(x.q.cancelTask(b, 1) == Status::TaskNotFound || x.q.find(b)->status == TaskStatus::Cancelled);
      assert(x.q.cancelTask(999, 1) == Status::TaskNotFound);
      assert(x.q.cancelTask(a, 2) == Status::Ok && !x.f.on[0] && x.q.find(a)->reason == StopReason::ManualStop);
      PASS("cancel queued and running tasks; unknown id rejected"); }
    { Env x; uint32_t a, b;
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 0, a) == Status::Ok);
      assert(x.q.enqueue(x.z2, 5, TaskSource::Manual, 0, b) == Status::Ok);
      x.q.stopZone(x.z1, 10); // running zone stopped; queued one then starts
      assert(x.q.find(a)->status == TaskStatus::Cancelled && x.q.running() && x.q.running()->id == b);
      x.q.stopZone(x.z2, 11); assert(!x.q.running() && !x.f.on[1] && x.q.queuedCount() == 0);
      x.q.stopZone("zone_777", 12); // idempotent
      PASS("zone STOP cancels running + matching queued, idempotent"); }
    { Env x; uint32_t a, b, c; // issue #16: stop-all must never energize the queued zone on its way out
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 0, a) == Status::Ok);
      assert(x.q.enqueue(x.z2, 5, TaskSource::Manual, 0, b) == Status::Ok);
      assert(x.q.queuedCount() == 1 && x.f.energizeCalls == 1); // two zones: one running + one queued is the most there can be
      x.q.stopAll(10);
      assert(x.f.energizeCalls == 1 && !x.f.on[0] && !x.f.on[1] && !x.q.running() && x.q.queuedCount() == 0);
      assert(x.q.find(a)->reason == StopReason::ManualStop && x.q.find(b)->reason == StopReason::ManualStop);
      x.q.stopAll(11); x.q.tick(12); assert(x.f.energizeCalls == 1 && !x.q.running()); // repeated STOP; nothing resumes
      assert(x.e.state() == State::Idle); // not a lock: a new explicit START works
      assert(x.q.enqueue(x.z2, 5, TaskSource::Manual, 13, c) == Status::Ok && x.f.on[1] && x.f.energizeCalls == 2);
      PASS("stop-all never energizes queued work, does not lock, repeatable"); }
    { const uint32_t at[] = {19999, 20000, 25000}; // just before, at, and past the running task's deadline
      for (uint32_t now : at) { Env x; uint32_t a, b;
        assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 0, a) == Status::Ok);
        assert(x.q.enqueue(x.z2, 5, TaskSource::Manual, 0, b) == Status::Ok);
        x.q.stopAll(now);
        assert(x.f.energizeCalls == 1 && !x.f.on[0] && !x.f.on[1] && !x.q.running() && x.q.queuedCount() == 0);
        assert(x.q.find(a)->status == (now < 20000 ? TaskStatus::Cancelled : TaskStatus::Completed));
        assert(x.q.find(b)->status == TaskStatus::Cancelled); }
      PASS("stop-all around the deadline never hands over to the next zone"); }
    { Env x; uint32_t a, b;
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 0, a) == Status::Ok);
      assert(x.q.enqueue(x.z2, 5, TaskSource::Manual, 0, b) == Status::Ok);
      x.q.emergencyStop(5);
      assert(!x.f.on[0] && !x.f.on[1] && x.e.state() == State::Locked && x.q.queuedCount() == 0 && !x.q.running());
      assert(x.q.find(a)->reason == StopReason::EmergencyStop && x.q.find(b)->reason == StopReason::EmergencyStop);
      uint32_t c; assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 6, c) == Status::SystemLocked);
      x.e.unlock(); x.q.tick(7); assert(!x.q.running() && x.f.energizeCalls == 1); // unlock never resumes
      PASS("global STOP locks, flushes, unlock does not resume"); }
    { Env x; uint32_t a, b;
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 0, a) == Status::Ok);
      assert(x.q.enqueue(x.z2, 5, TaskSource::Manual, 0, b) == Status::Ok);
      x.e.lock(); x.e.unlock(); // direct lock/unlock between ticks (e.g. serial '!' then 'u')
      x.q.tick(10);
      assert(!x.q.running() && x.q.queuedCount() == 0 && !x.f.on[0] && !x.f.on[1] && x.f.energizeCalls == 1);
      assert(x.q.find(b)->status == TaskStatus::Cancelled);
      PASS("lock/unlock between ticks still flushes old tasks"); }
    { Env x; uint32_t a;
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 0, a) == Status::Ok);
      x.e.stop(); x.q.tick(1); assert(x.q.find(a)->status == TaskStatus::Cancelled && !x.q.running());
      PASS("engine stopped directly is recorded as cancelled"); }
    { Env x; uint32_t a, b; char id[kIdLen];
      assert(x.e.start(0, 60, 0) == Result::Ok);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Scheduled, 1, a) == Status::Ok);
      assert(x.q.enqueue(x.z2, 5, TaskSource::Scheduled, 1, b) == Status::Ok);
      // critical edit on zone A cancels its queued task; zone B untouched
      assert(x.m.updateZone(x.z1, ZoneInput{"A", "", "", x.d1, true, 10, 25, 120, 3}, x.m.revision()) == Status::Ok);
      assert(x.q.find(a)->status == TaskStatus::Cancelled && x.q.find(a)->reason == StopReason::ConfigChanged);
      assert(x.q.find(b)->status == TaskStatus::Queued);
      // cosmetic edit keeps queued task
      assert(x.m.updateZone(x.z2, ZoneInput{"B2", "x", "", x.d2, true, 10, 30, 120, 4}, x.m.revision()) == Status::Ok);
      assert(x.q.find(b)->status == TaskStatus::Queued);
      // delete zone cancels its task
      assert(x.m.deleteZone(x.z2, x.m.revision()) == Status::Ok);
      assert(x.q.find(b)->status == TaskStatus::Cancelled && x.q.queuedCount() == 0);
      (void)id; PASS("critical edits/deletes cancel affected queued tasks; cosmetic do not"); }
    { Env x; uint32_t a, b;
      assert(x.e.start(0, 60, 0) == Result::Ok);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 1, a) == Status::Ok);
      assert(x.m.updateDevice(x.d1, DeviceInput{"Van 1", 0, false}, x.m.revision()) == Status::Ok);
      assert(x.q.find(a)->status == TaskStatus::Cancelled);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 2, b) == Status::DeviceDisabled);
      PASS("disabling a device cancels its zones' tasks and blocks new ones"); }
    { Env x; uint32_t a;
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 0, a) == Status::Ok);
      assert(x.m.updateZone(x.z1, ZoneInput{"A", "", "", x.d1, false, 10, 30, 120, 3}, x.m.revision()) == Status::Ok);
      assert(!x.f.on[0] && !x.q.running() && x.q.find(a)->reason == StopReason::ConfigChanged);
      PASS("critical edit on running zone cancels the running task"); }
    { Env x; uint32_t a; x.st.fail = true;
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 0, a) == Status::Ok);
      assert(x.m.updateZone(x.z1, ZoneInput{"A", "", "", x.d1, true, 10, 25, 120, 3}, x.m.revision()) == Status::StorageError);
      assert(!x.f.on[0] && x.q.find(a)->status == TaskStatus::Cancelled); // never auto-resumed
      PASS("failed commit never resumes cancelled work"); }
    { Env x; uint32_t a;
      assert(x.q.enqueue("zone_777", 5, TaskSource::Manual, 0, a) == Status::ZoneNotFound);
      assert(x.q.enqueue(x.z1, 31, TaskSource::Manual, 0, a) == Status::InvalidDuration);
      assert(x.q.enqueue(nullptr, 5, TaskSource::Manual, 0, a) == Status::ZoneNotFound);
      assert(x.f.energizeCalls == 0 && x.q.queuedCount() == 0);
      PASS("invalid zone/duration rejected, nothing energized"); }
    { Env x; uint32_t a, b, c;
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 0, a) == Status::Ok);
      x.q.tick(5000);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 5001, b) == Status::Ok);
      assert(b > a);
      x.q.stopZone(x.z1, 5002);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 5003, c) == Status::Ok && c > b);
      char s[kIdLen]; TaskManager::formatId(c, s); assert(!strcmp(s, "task_003"));
      PASS("task IDs monotonic, never reused"); }
    { Env x; uint32_t a, b;
      assert(x.q.enqueue(x.z1, 20, TaskSource::Scheduled, 0, a) == Status::Ok);
      assert(x.q.enqueue(x.z2, 5, TaskSource::Scheduled, 0, b) == Status::Ok);
      x.q.setAutomationPaused(true, 1);
      assert(!x.q.running() && !x.f.on[0] && x.q.find(a)->reason == StopReason::Paused && x.q.find(b)->reason == StopReason::Paused);
      uint32_t c; assert(x.q.enqueue(x.z1, 5, TaskSource::Scheduled, 2, c) == Status::Paused);
      assert(x.q.enqueue(x.z1, 5, TaskSource::Manual, 2, c) == Status::Ok && x.f.on[0]); // manual still allowed
      PASS("pause blocks/cancels scheduled work, manual still allowed"); }
    // ---- Scheduler ----
    { Env x; char a[kIdLen], b[kIdLen]; uint32_t ta, tb, tm;
      assert(x.sc.add(ScheduleInput{x.z1, 0x7F, 360, 10, true}, a) == Status::Ok && x.sc.add(ScheduleInput{x.z2, 0x7F, 360, 10, true}, b) == Status::Ok);
      const uint32_t r0 = x.sc.revision();
      assert(x.q.enqueue(x.z1, 20, TaskSource::Scheduled, 0, ta, a) == Status::Ok && x.q.enqueue(x.z2, 20, TaskSource::Scheduled, 0, tb, b) == Status::Ok);
      assert(x.sc.update(a, ScheduleInput{x.z1, 0, 360, 10, true}) == Status::InvalidPayload && x.f.on[0] && x.sc.revision() == r0); // refused: nothing stops
      assert(x.sc.update("sched_099", ScheduleInput{x.z1, 1, 360, 10, true}) == Status::ScheduleNotFound);
      assert(x.sc.update(b, ScheduleInput{x.z2, 0x7F, 361, 10, false}) == Status::Ok && x.f.on[0] && x.q.queuedCount() == 0 && x.q.find(tb)->reason == StopReason::ConfigChanged);
      assert(!x.sc.find(b)->enabled && x.sc.find(b)->minuteOfDay == 361 && x.sc.revision() != r0);
      assert(x.sc.remove(a) == Status::Ok && !x.f.on[0] && !x.q.running() && x.q.find(ta)->reason == StopReason::ConfigChanged);
      assert(x.q.enqueue(x.z1, 20, TaskSource::Manual, 1, tm) == Status::Ok && x.sc.remove(b) == Status::Ok && x.f.on[0]); // unrelated manual run continues
      PASS("editing or deleting a schedule stops only the runs it started"); }
    { Env x; char sid[kIdLen];
      assert(x.sc.add(ScheduleInput{x.z1, 0x01, 360, 10, true}, sid) == Status::Ok && !strcmp(sid, "sched_001"));
      assert(x.sc.add(ScheduleInput{"zone_777", 1, 360, 10, true}, sid) == Status::ZoneNotFound);
      assert(x.sc.add(ScheduleInput{x.z1, 0, 360, 10, true}, sid) == Status::InvalidPayload);
      assert(x.sc.add(ScheduleInput{x.z1, 0x80, 360, 10, true}, sid) == Status::InvalidPayload);
      assert(x.sc.add(ScheduleInput{x.z1, 1, 1440, 10, true}, sid) == Status::InvalidPayload);
      assert(x.sc.add(ScheduleInput{x.z1, 1, 360, 0, true}, sid) == Status::InvalidDuration);
      assert(x.sc.add(ScheduleInput{x.z1, 1, 360, 31, true}, sid) == Status::InvalidDuration);
      assert(x.sc.count() == 1 && x.sc.remove("sched_001") == Status::Ok && x.sc.remove("sched_001") == Status::ScheduleNotFound);
      assert(x.sc.add(ScheduleInput{x.z1, 1, 360, 10, true}, sid) == Status::Ok && !strcmp(sid, "sched_002")); // no ID reuse
      PASS("schedule validation, remove, IDs not reused"); }
    { Env x; char sid[kIdLen];
      assert(x.sc.add(ScheduleInput{x.z1, 0x05 /*Mon,Wed*/, 360, 10, true}, sid) == Status::Ok);
      x.clk.set(0, 359, 100); assert(x.sc.poll(0) == 0);          // baseline
      x.clk.set(0, 360, 100); assert(x.sc.poll(1) == 1 && x.f.on[0]); // Monday 06:00 fires
      assert(x.sc.poll(2) == 0 && x.sc.poll(3) == 0);             // same minute: once only
      x.e.stop(); x.q.tick(4);
      x.clk.set(1, 360, 101); assert(x.sc.poll(5) == 0);          // Tuesday: no
      x.clk.set(2, 360, 102); assert(x.sc.poll(6) == 1);          // Wednesday: yes
      PASS("fires on matching weekday/minute exactly once"); }
    { Env x; char sid[kIdLen];
      assert(x.sc.add(ScheduleInput{x.z1, 0x7F, 360, 10, true}, sid) == Status::Ok);
      x.clk.set(0, 360, 100); assert(x.sc.poll(0) == 0 && !x.f.on[0]); // reboot mid-minute: baseline, no double fire
      x.clk.set(0, 361, 100); assert(x.sc.poll(1) == 0);
      PASS("boot minute never fires (reboot mid-minute)"); }
    { Env x; char sid[kIdLen];
      assert(x.sc.add(ScheduleInput{x.z1, 0x7F, 360, 10, true}, sid) == Status::Ok);
      x.clk.ok = false; x.clk.set(0, 360, 100); assert(x.sc.poll(0) == 0 && x.sc.poll(1) == 0);
      x.clk.ok = true; assert(x.sc.poll(2) == 0); // first valid minute becomes baseline
      x.clk.set(0, 361, 100); x.sc.poll(3);
      x.clk.ok = false; x.clk.set(1, 360, 101); assert(x.sc.poll(4) == 0 && !x.f.on[0]);
      PASS("invalid clock never fires"); }
    { Env x; char sid[kIdLen];
      assert(x.sc.add(ScheduleInput{x.z1, 0x7F, 360, 10, true}, sid) == Status::Ok);
      x.clk.set(0, 100, 100); x.sc.poll(0);
      x.clk.set(0, 500, 100); assert(x.sc.poll(1) == 0);  // forward jump over 06:00: no catch-up
      x.clk.set(0, 360, 100); assert(x.sc.poll(2) == 0);  // backward jump to an already-passed minute: no refire
      x.clk.set(0, 361, 100); assert(x.sc.poll(3) == 0);
      x.clk.set(1, 360, 101); assert(x.sc.poll(4) == 1);  // next day fires normally
      PASS("clock jumps: no catch-up, no refire after step back"); }
    { Env x; char sid[kIdLen];
      assert(x.sc.add(ScheduleInput{x.z1, 0x7F, 360, 10, false}, sid) == Status::Ok);
      x.clk.set(0, 359, 100); x.sc.poll(0); x.clk.set(0, 360, 100); assert(x.sc.poll(1) == 0);
      PASS("disabled schedule does not fire"); }
    { Env x; char sid[kIdLen];
      assert(x.sc.add(ScheduleInput{x.z1, 0x7F, 360, 10, true}, sid) == Status::Ok);
      x.clk.set(0, 359, 100); x.sc.poll(0);
      x.q.setAutomationPaused(true, 0);
      x.clk.set(0, 360, 100); assert(x.sc.poll(1) == 0 && x.sc.skipped() == 1 && !x.f.on[0]);
      PASS("paused automation skips due occurrence (counted, not replayed)"); }
    { Env x; char s1[kIdLen], s2[kIdLen];
      assert(x.sc.add(ScheduleInput{x.z1, 0x7F, 360, 30, true}, s1) == Status::Ok);
      assert(x.sc.add(ScheduleInput{x.z2, 0x7F, 360, 10, true}, s2) == Status::Ok);
      // lowering zone max disables the over-long schedule; deleting zone removes its schedule
      assert(x.m.updateZone(x.z1, ZoneInput{"A", "", "", x.d1, true, 10, 20, 120, 3}, x.m.revision()) == Status::Ok);
      assert(!x.sc.find(s1)->enabled && x.sc.find(s2)->enabled);
      assert(x.m.deleteZone(x.z2, x.m.revision()) == Status::Ok);
      assert(!x.sc.find(s2) && x.sc.count() == 1);
      PASS("no dangling schedules after zone edit/delete"); }
    { Env x; char sid[kIdLen];
      assert(x.sc.add(ScheduleInput{x.z1, 0x7F, 360, 10, true}, sid) == Status::Ok);
      assert(x.sc.add(ScheduleInput{x.z2, 0x7F, 360, 10, true}, sid) == Status::Ok);
      x.clk.set(0, 359, 100); x.sc.poll(0); x.clk.set(0, 360, 100);
      assert(x.sc.poll(1) == 2 && x.q.running() && x.q.queuedCount() == 1 && x.f.energizeCalls == 1);
      PASS("simultaneous schedules serialize through the queue"); }
    { Env x; char sid[kIdLen];
      x.e.lock();
      assert(x.sc.add(ScheduleInput{x.z1, 0x7F, 360, 10, true}, sid) == Status::Ok);
      x.clk.set(0, 359, 100); x.sc.poll(0); x.clk.set(0, 360, 100);
      assert(x.sc.poll(1) == 0 && x.f.energizeCalls == 0 && x.sc.skipped() == 1);
      PASS("locked system: scheduled start refused"); }
    printf("%d passed\n", count);
}
