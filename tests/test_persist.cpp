#include "Storage.h"
#include <cassert>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
using namespace garden;
struct Mem : BlobStore {
    std::map<std::string, std::vector<uint8_t>> m; bool failWrite = false, tornWrite = false;
    bool read(const char* k, uint8_t* b, size_t cap, size_t& len) override {
        auto it = m.find(k); if (it == m.end() || it->second.size() > cap) return false;
        memcpy(b, it->second.data(), it->second.size()); len = it->second.size(); return true; }
    bool write(const char* k, const uint8_t* b, size_t len) override { if (failWrite) return false;
        if (tornWrite) { m[k].assign(b, b + len / 2); return false; }
        m[k].assign(b, b + len); return true; }
};
struct Fake : Output { bool on[2] = {false, false}; int energize_ = 0;
    void allOff() override { on[0] = on[1] = false; } bool allInactive() const override { return !on[0] && !on[1]; }
    void energize(uint8_t z) override { on[0] = on[1] = false; on[z] = true; ++energize_; } };
struct Clock : WallClock { bool ok = true; LocalTime t{0, 0, 100}; bool valid() const override { return ok; } LocalTime now() const override { return t; }
    void set(uint8_t wd, uint16_t m, uint32_t d) { t.weekday = wd; t.minuteOfDay = m; t.dayNumber = d; } };
// One "boot": all RAM objects rebuilt over the same durable Mem.
struct Boot {
    Mem& mem; Fake f; IrrigationEngine e{f}; DurableIdAllocator ids; DurableConfigStorage cs; ConfigManager m;
    TaskManager q; Clock clk; Scheduler sc; DurableScheduleStorage ss;
    explicit Boot(Mem& s) : mem(s), ids(s), cs(s), m(e, ids, cs), q(m, e, 1800), sc(m, q, clk), ss(s) {
        ids.begin(); e.begin(); m.addObserver(&q); m.addObserver(&sc);
        ConfigState c; if (cs.load(c) == LoadResult::Ok) assert(m.restore(c) == Status::Ok);
        ScheduleState st; if (ss.load(st) == LoadResult::Ok) assert(sc.restore(st) == Status::Ok);
        sc.setStorage(&ss); e.unlock();
    }
};
static int count = 0;
#define PASS(name) do { ++count; printf("PASS %s\n", name); } while (0)

int main() {
    Mem mem; char d[kIdLen], z[kIdLen], s1[kIdLen];
    { Boot b(mem);
      assert(b.m.createDevice(DeviceInput{"V1", 0, true}, d) == Status::Ok);
      assert(b.m.createZone(ZoneInput{"A", "", "", d, true, 10, 30, 120, 3}, z) == Status::Ok);
      assert(b.sc.add(ScheduleInput{z, 0x7F, 360, 10, true}, s1) == Status::Ok); }
    { Boot b(mem); // reboot
      assert(b.sc.count() == 1 && b.sc.find(s1) && b.sc.find(s1)->minuteOfDay == 360);
      char s2[kIdLen]; assert(b.sc.add(ScheduleInput{z, 0x01, 400, 5, true}, s2) == Status::Ok && strcmp(s2, "sched_002") == 0);
      assert(b.sc.remove(s2) == Status::Ok); }
    { Boot b(mem); char s3[kIdLen]; assert(b.sc.count() == 1);
      assert(b.sc.add(ScheduleInput{z, 0x01, 400, 5, true}, s3) == Status::Ok && strcmp(s3, "sched_003") == 0); // never reused
      PASS("schedules persist across reboot; schedule IDs never reused"); }
    { Mem m2; Boot b(m2); char dd[kIdLen], zz[kIdLen], ss_[kIdLen];
      b.m.createDevice(DeviceInput{"V", 0, true}, dd); b.m.createZone(ZoneInput{"A", "", "", dd, true, 10, 30, 120, 3}, zz);
      m2.failWrite = true;
      assert(b.sc.add(ScheduleInput{zz, 0x7F, 360, 10, true}, ss_) == Status::StorageError && b.sc.count() == 0);
      PASS("schedule add fails (and is not applied) when the save fails"); }
    { Mem m2; char dd[kIdLen], zz[kIdLen], a[kIdLen], c[kIdLen]; // issue #17: delete must be durable or reported as failed
      { Boot b(m2);
        b.m.createDevice(DeviceInput{"V", 0, true}, dd); b.m.createZone(ZoneInput{"A", "", "", dd, true, 10, 30, 120, 3}, zz);
        assert(b.sc.add(ScheduleInput{zz, 0x7F, 360, 10, true}, a) == Status::Ok);
        assert(b.sc.add(ScheduleInput{zz, 0x7F, 400, 5, true}, c) == Status::Ok);
        m2.failWrite = true;
        assert(b.sc.remove(a) == Status::StorageError);
        assert(b.sc.count() == 2 && b.sc.find(a) && strcmp(b.sc.at(0)->id, a) == 0 && strcmp(b.sc.at(1)->id, c) == 0); // not applied, order kept
        m2.failWrite = false; }
      { Boot b(m2); assert(b.sc.count() == 2 && b.sc.find(a) && b.sc.find(c)); // RAM and durable agreed
        assert(b.sc.remove(a) == Status::Ok && b.sc.count() == 1 && !b.sc.find(a) && b.sc.find(c)); }
      { Boot b(m2); assert(b.sc.count() == 1 && !b.sc.find(a) && b.sc.find(c)); } // successful delete stays deleted
      PASS("schedule remove fails (and is not applied) when the save fails; success survives reboot"); }
    { Mem m2; char dd[kIdLen], zz[kIdLen], a[kIdLen]; // torn write: power lost while the delete record is half written
      { Boot b(m2);
        b.m.createDevice(DeviceInput{"V", 0, true}, dd); b.m.createZone(ZoneInput{"A", "", "", dd, true, 10, 30, 120, 3}, zz);
        assert(b.sc.add(ScheduleInput{zz, 0x7F, 360, 10, true}, a) == Status::Ok);
        m2.tornWrite = true;
        assert(b.sc.remove(a) == Status::StorageError && b.sc.find(a));
        m2.tornWrite = false; }
      { Boot b(m2); assert(b.sc.count() == 1 && b.sc.find(a)); // A/B: the older valid copy is still there
        assert(b.sc.remove(a) == Status::Ok); }
      { Boot b(m2); assert(b.sc.count() == 0); }
      PASS("torn schedule delete: old copy recovered, retry succeeds"); }
    { Mem m2; Boot b(m2); char dd[kIdLen], zz[kIdLen], ss_[kIdLen];
      b.m.createDevice(DeviceInput{"V", 0, true}, dd); b.m.createZone(ZoneInput{"A", "", "", dd, true, 10, 30, 120, 3}, zz);
      b.sc.add(ScheduleInput{zz, 0x7F, 360, 10, true}, ss_);
      b.clk.set(0, 359, 100); b.sc.poll(0); b.clk.set(0, 360, 100);
      m2.failWrite = true;
      assert(b.sc.poll(1) == 0 && b.f.energize_ == 0 && b.sc.skipped() == 1); // occurrence not durable => skip, never fire
      m2.failWrite = false; assert(b.sc.poll(2) == 0); // same minute is not retried
      PASS("occurrence marker not durable => skipped, not retried"); }
    { Mem m2; { Boot b(m2); char dd[kIdLen], zz[kIdLen], ss_[kIdLen];
        b.m.createDevice(DeviceInput{"V", 0, true}, dd); b.m.createZone(ZoneInput{"A", "", "", dd, true, 10, 30, 120, 3}, zz);
        b.sc.add(ScheduleInput{zz, 0x7F, 360, 10, true}, ss_);
        b.clk.set(0, 359, 100); b.sc.poll(0); b.clk.set(0, 360, 100); assert(b.sc.poll(1) == 1 && b.f.energize_ == 1); }
      Boot b(m2); // power loss during the 360 minute, same minute after reboot, then clock steps back over it
      b.clk.set(0, 360, 100); assert(b.sc.poll(0) == 0);        // baseline minute
      b.clk.set(0, 359, 100); assert(b.sc.poll(1) == 0);        // step back: no refire
      b.clk.set(0, 360, 100); assert(b.sc.poll(2) == 0 && b.f.energize_ == 0 && !b.q.running()); // marker: already fired
      PASS("reboot mid-minute / clock step-back cannot refire a persisted occurrence"); }
    { Mem m2; Boot b(m2); char dd[kIdLen], zz[kIdLen];
      b.m.createDevice(DeviceInput{"V", 0, true}, dd); b.m.createZone(ZoneInput{"A", "", "", dd, true, 10, 30, 120, 3}, zz);
      ScheduleState bad; bad.count = 1; strcpy(bad.s[0].id, "sched_001"); strcpy(bad.s[0].zoneId, "zone_077");
      bad.s[0].weekdayMask = 1; bad.s[0].minuteOfDay = 5; bad.s[0].durationSec = 5; bad.s[0].enabled = true; bad.nextId = 1;
      assert(b.sc.restore(bad) == Status::ZoneNotFound && b.sc.count() == 0); // dangling zone
      strcpy(bad.s[0].zoneId, zz); bad.s[0].durationSec = 31; assert(b.sc.restore(bad) == Status::InvalidDuration); // over zone max
      bad.s[0].durationSec = 5; bad.nextId = 0; assert(b.sc.restore(bad) == Status::InvalidPayload);              // id counter behind
      bad.nextId = 1; bad.s[0].minuteOfDay = 1500; assert(b.sc.restore(bad) == Status::InvalidPayload);
      PASS("schedule restore revalidates references, limits and ID counter"); }
    { EventLog log; for (uint32_t i = 0; i < kLogCap + 10; ++i) log.add(EventType::TaskFinished, "task_001", 0, 0, i);
      assert(log.size() == kLogCap && log.total() == kLogCap + 10 && log.overwritten() == 10 && log.at(0)->tsMs == 10);
      const Event* pg[20]; assert(log.page(kLogCap - 5, 20, pg) == 5 && pg[4]->tsMs == kLogCap + 9); assert(!log.at(kLogCap));
      PASS("event log is bounded, oldest overwritten, paginated"); }
    { Mem m2; Boot b(m2); EventLog log; b.q.setLog(&log); char dd[kIdLen], zz[kIdLen]; uint32_t id;
      b.m.createDevice(DeviceInput{"V", 0, true}, dd); b.m.createZone(ZoneInput{"A", "", "", dd, true, 10, 30, 120, 3}, zz);
      assert(b.q.enqueue(zz, 5, TaskSource::Manual, 100, id) == Status::Ok); b.q.tick(5100);
      assert(log.size() == 1 && log.at(0)->type == EventType::TaskFinished && log.at(0)->status == (uint8_t)TaskStatus::Completed && log.at(0)->tsMs == 5100);
      PASS("task transitions are logged once, not per tick"); }
    printf("%d passed\n", count);
}
