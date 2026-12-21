#include "RtcClock.h"
#include "Storage.h"
#include <cassert>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
using namespace garden;
struct Mem : BlobStore {
    std::map<std::string, std::vector<uint8_t>> m; bool failWrite = false, tornWrite = false; std::string tearKey, failKey; // failKey: only writes to keys with this prefix fail
    ReadResult read(const char* k, uint8_t* b, size_t cap, size_t& len) override {
        auto it = m.find(k); if (it == m.end()) return ReadResult::NotFound;
        if (it->second.size() > cap) return ReadResult::Error;
        memcpy(b, it->second.data(), it->second.size()); len = it->second.size(); return ReadResult::Ok; }
    bool write(const char* k, const uint8_t* b, size_t len) override { if (failWrite || (!failKey.empty() && std::string(k).compare(0, failKey.size(), failKey) == 0)) return false;
        if (tornWrite || (!tearKey.empty() && std::string(k).compare(0, tearKey.size(), tearKey) == 0)) { m[k].assign(b, b + len / 2); return false; }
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
        sc.setStorage(&ss); // same order as bootStack()
        ScheduleState st; if (ss.load(st) == LoadResult::Ok) assert(sc.restore(st) == Status::Ok);
        assert(f.energize_ == 0 && e.state() == State::Locked); e.unlock();
    }
};
static int count = 0;
#define PASS(name) do { ++count; printf("PASS %s\n", name); } while (0)

int main() {
    for (auto key : {"cfg.head", "sched.head"}) {
        for (bool tear : {false, true}) {
            Mem disk;
            ConfigState c{}; ScheduleState st{};
            DurableConfigStorage cs(disk); DurableScheduleStorage ss(disk);
            assert(cs.save(c) && ss.save(st));
            (tear ? disk.tearKey : disk.failKey) = key;
            ++c.revision; ++st.nextId;
            const bool config = key[0] == 'c';
            assert(!(config ? cs.save(c) : ss.save(st)));
            disk.tearKey.clear(); disk.failKey.clear();
            const auto before = disk.m;
            DurableConfigStorage rc(disk); DurableScheduleStorage rs(disk);
            if (config) assert(rc.load(c) == LoadResult::Corrupt && !rc.save(c));
            else assert(rs.load(st) == LoadResult::Corrupt && !rs.save(st));
            assert(disk.m == before);
        }
    }
    PASS("cut or short commit proof after complete payload blocks recovery and edits");
    { Mem disk; ConfigState c{}; ScheduleState st{};
      DurableObject<ConfigState> legacyConfig(disk, "cfg", 0x47434647u);
      DurableObject<ScheduleState> legacySchedules(disk, "sched", 0x47534348u);
      c.revision = 7; st.nextId = 9;
      assert(legacyConfig.save(c) && legacySchedules.save(st));
      const auto original = disk.m;
      DurableConfigStorage cs(disk); DurableScheduleStorage ss(disk);
      assert(cs.load(c) == LoadResult::Ok && ss.load(st) == LoadResult::Ok && disk.m == original);
      assert(cs.save(c) && ss.save(st));
      DurableConfigStorage rc(disk); DurableScheduleStorage rs(disk);
      assert(rc.load(c) == LoadResult::Ok && c.revision == 7);
      assert(rs.load(st) == LoadResult::Ok && st.nextId == 9);
      Mem alternate; alternate.m = original;
      ++c.revision;
      assert(DurableConfigStorage(alternate).save(c));
      disk.m["cfg.b"] = alternate.m.at("cfg.b");
      assert(rc.load(c) == LoadResult::Corrupt);
      PASS("legacy snapshots migrate on edit and another valid payload at the same generation is refused"); }
    { Mem disk; char d[kIdLen], z[kIdLen], a[kIdLen];
      { Boot b(disk);
        assert(b.m.createDevice(DeviceInput{"V", 0, true}, d) == Status::Ok);
        assert(b.m.createZone(ZoneInput{"A", "", "", d, true, 5, 30, 120, 3}, z) == Status::Ok);
        assert(b.sc.add(ScheduleInput{z, 127, 360, 10, true}, a) == Status::Ok);
        assert(b.sc.remove(a) == Status::Ok);
        assert(b.m.updateZone(z, ZoneInput{"A", "", "", d, false, 5, 30, 120, 3}, b.m.revision()) == Status::Ok);
        assert(b.m.revision() == 4); }
      for (auto key : {"sched.b", "cfg.a", "sched.head", "cfg.head"}) {
          for (int mode = 0; mode < 3; ++mode) {
              Mem bad = disk;
              if (!mode) bad.m.at(key).back() ^= 1;
              else if (mode == 1) bad.m.erase(key);
              else bad.m.at(key).resize(5);
              const auto evidence = bad.m;
              for (int reboot = 0; reboot < 2; ++reboot) {
                  if (*key == 's') {
                      DurableScheduleStorage ss(bad); ScheduleState st{};
                      assert(ss.load(st) == LoadResult::Corrupt && !ss.save(st));
                  } else {
                      DurableConfigStorage cs(bad); ConfigState c{};
                      assert(cs.load(c) == LoadResult::Corrupt && !cs.save(c));
                  }
                  assert(bad.m == evidence);
              }
          }
      }
      disk.m.at("sched.a").back() ^= 1;
      disk.m.erase("cfg.b");
      Boot b(disk);
      assert(!b.sc.find(a) && !b.m.zoneAt(0)->enabled && b.m.revision() == 4 && !b.f.energize_);
      PASS("acknowledged schedule deletion and zone disable survive older slot loss or fail closed"); }
    { Mem disk; char dev[kIdLen], zone[kIdLen];
      { Boot b(disk);
        assert(b.m.createDevice(DeviceInput{"V", 0, true}, dev) == Status::Ok);
        assert(b.m.createZone(ZoneInput{"A", "", "", dev, true, 5, 30, 120, 3}, zone) == Status::Ok);
        assert(b.m.deleteZone(zone, b.m.revision()) == Status::Ok);
        assert(b.m.deleteDevice(dev, b.m.revision()) == Status::Ok); }
      disk.m.erase("ids.a"); disk.m.erase("ids.b");
      Boot b(disk);
      assert(b.m.createDevice(DeviceInput{"V", 0, true}, dev) == Status::Ok && !strcmp(dev, "dev_002"));
      assert(b.m.createZone(ZoneInput{"A", "", "", dev, true, 5, 30, 120, 3}, zone) == Status::Ok && !strcmp(zone, "zone_002"));
      PASS("deleted device and zone IDs survive loss of the primary counters"); }
    for (const char* cut : {"ids", "idfloor", "cfg"}) {
        Mem disk; char dev[kIdLen];
        { Boot b(disk);
          assert(b.m.createDevice(DeviceInput{"V", 0, true}, dev) == Status::Ok);
          disk.failKey = cut;
          assert(b.m.createDevice(DeviceInput{"B", 1, true}, dev) != Status::Ok); }
        disk.failKey.clear();
        Boot b(disk);
        assert(b.m.deviceCount() == 1);
        assert(b.m.createDevice(DeviceInput{"B", 1, true}, dev) == Status::Ok);
        assert(!strcmp(dev, !strcmp(cut, "ids") ? "dev_002" : "dev_003"));
    }
    PASS("cuts before each ID and config write preserve published IDs and skip durable reservations");
    { Mem disk; char dev[kIdLen];
      { Boot b(disk);
        assert(b.m.createDevice(DeviceInput{"V", 0, true}, dev) == Status::Ok);
        assert(b.m.deleteDevice(dev, b.m.revision()) == Status::Ok); }
      disk.m.erase("ids.a"); disk.m.erase("idfloor.a");
      Boot b(disk);
      assert(b.m.createDevice(DeviceInput{"V", 0, true}, dev) == Status::IdExhausted);
      PASS("restored empty config with no counter history refuses allocation"); }
    { Mem disk; Boot b(disk); char dev[kIdLen], zone[kIdLen], schedule[kIdLen];
      assert(b.m.createDevice(DeviceInput{"V", 0, true}, dev) == Status::Ok);
      assert(b.m.createZone(ZoneInput{"A", "", "", dev, true, 5, 30, 120, 3}, zone) == Status::Ok);
      b.cs.blockWrites(); b.ss.blockWrites();
      const auto snapshot = disk.m;
      assert(b.m.deleteZone(zone, b.m.revision()) == Status::StorageError);
      assert(b.sc.add(ScheduleInput{zone, 0x7F, 360, 10, true}, schedule) == Status::StorageError);
      assert(disk.m == snapshot);
      PASS("failed boot blocks both config and schedule writes"); }
    Mem mem; char d[kIdLen], z[kIdLen], s1[kIdLen];
    { Boot b(mem);
      assert(b.m.createDevice(DeviceInput{"V1", 0, true}, d) == Status::Ok);
      assert(b.m.createZone(ZoneInput{"A", "", "", d, true, 10, 30, 120, 3}, z) == Status::Ok);
      assert(b.sc.add(ScheduleInput{z, 0x7F, 360, 10, true}, s1) == Status::Ok); }
    for (const char* key : {"sched", "cfg"}) {
        Mem disk = mem;
        { Boot b(disk);
          disk.failKey = "sched";
          assert(b.m.updateZone(z, ZoneInput{"A", "", "", d, true, 5, 5, 120, 3}, b.m.revision()) == Status::Ok);
          disk.failKey.clear();
          disk.tearKey = key;
          assert(b.m.updateZone(z, ZoneInput{"A", "", "", d, true, 5, 30, 120, 3}, b.m.revision()) == Status::StorageError); }
        disk.tearKey.clear();
        Boot b(disk);
        assert(b.m.findZone(z)->maxSec == 5 && !b.sc.find(s1)->enabled);
    }
    PASS("torn repair or subsequent config write preserves the lower limit and disabled schedule");
    for (int cut = 0; cut <= 2; ++cut) {
        Mem disk = mem;
        { Boot b(disk); DurableBudgetStore store(disk); DailyBudget budget(store);
          budget.begin(); b.q.setBudget(&budget, &b.clk);
          disk.failKey = cut == 0 ? "sched" : cut == 1 ? "bud" : "";
          b.clk.set(0, 359, 100); b.sc.poll(0);
          b.clk.set(0, 360, 100); b.sc.poll(1);
          assert(b.f.energize_ == (cut == 2 ? 1 : 0)); }
        disk.failKey.clear();
        Boot b(disk); DurableBudgetStore store(disk); DailyBudget budget(store);
        budget.begin(); b.q.setBudget(&budget, &b.clk);
        assert(budget.totalSec() == (cut == 2 ? 10u : 0u));
        uint32_t day;
        assert(b.sc.markerDay(day) == (cut != 0));
        b.clk.set(0, 360, 100);
        assert(b.sc.poll(0) == 0 && !b.q.running() && !b.f.energize_);
    }
    PASS("cuts around occurrence and budget writes never replay a task or refund an interrupted run");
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
      uint32_t mday = 0;
      assert(b.sc.poll(1) == 0 && b.f.energize_ == 0 && b.sc.skipped() == 1 && !b.sc.markerDay(mday)); // occurrence not durable => skip, RAM marker unchanged
      m2.failWrite = false; assert(b.sc.poll(2) == 0); // same minute is not retried
      PASS("occurrence marker not durable => skipped, not retried"); }
    { Mem m2; { Boot b(m2); char dd[kIdLen], zz[kIdLen], ss_[kIdLen];
        b.m.createDevice(DeviceInput{"V", 0, true}, dd); b.m.createZone(ZoneInput{"A", "", "", dd, true, 10, 30, 120, 3}, zz);
        b.sc.add(ScheduleInput{zz, 0x7F, 360, 10, true}, ss_);
        b.clk.set(0, 359, 100); b.sc.poll(0); b.clk.set(0, 360, 100); assert(b.sc.poll(1) == 1 && b.f.energize_ == 1); }
      for (int damage = 0; damage < 3; ++damage) {
          Mem lost = m2;
          if (damage == 0) lost.m["sched.b"].back() ^= 1;
          else lost.m.erase("sched.b");
          if (damage == 2) lost.m.erase("sched.a");
          const auto before = lost.m;
          DurableScheduleStorage ss(lost); ScheduleState st;
          assert(ss.load(st) == LoadResult::Corrupt && !ss.save(st) && lost.m == before);
          Boot reboot(lost); reboot.clk.set(0, 359, 100); reboot.sc.poll(0);
          reboot.clk.set(0, 360, 100); assert(!reboot.sc.poll(1) && !reboot.f.energize_);
      }
      PASS("lost or damaged occurrence cannot replay after reboot before due minute");
      Boot b(m2); // power loss during the 360 minute, same minute after reboot, then clock steps back over it
      b.clk.set(0, 360, 100); assert(b.sc.poll(0) == 0);        // baseline minute
      b.clk.set(0, 359, 100); assert(b.sc.poll(1) == 0);        // step back: no refire
      b.clk.set(0, 360, 100); assert(b.sc.poll(2) == 0 && b.f.energize_ == 0 && !b.q.running()); // marker: already fired
      PASS("reboot mid-minute / clock step-back cannot refire a persisted occurrence"); }
    { Mem m2; Boot b(m2); char dd[kIdLen], zz[kIdLen];
      b.m.createDevice(DeviceInput{"V", 0, true}, dd); b.m.createZone(ZoneInput{"A", "", "", dd, true, 10, 30, 120, 3}, zz);
      ScheduleState bad; bad.count = 1; strcpy(bad.s[0].id, "sched_001"); strcpy(bad.s[0].zoneId, "zone_077");
      bad.s[0].weekdayMask = 1; bad.s[0].minuteOfDay = 5; bad.s[0].durationSec = 5; bad.s[0].enabled = true; bad.nextId = 1;
      assert(b.sc.restore(bad) == Status::Ok && b.sc.count() == 0);             // dangling zone: that schedule is dropped (#18)
      strcpy(bad.s[0].zoneId, zz); bad.s[0].durationSec = 31; assert(b.sc.restore(bad) == Status::Ok && b.sc.count() == 1 && !b.sc.at(0)->enabled); // over zone max: kept, disabled
      bad.s[0].durationSec = 0; assert(b.sc.restore(bad) == Status::InvalidDuration);
      bad.s[0].durationSec = kHardCapSec + 1; assert(b.sc.restore(bad) == Status::InvalidDuration);               // never valid: still rejected
      bad.s[0].durationSec = 5; bad.nextId = 0; assert(b.sc.restore(bad) == Status::InvalidPayload);              // id counter behind
      bad.nextId = 1; bad.s[0].minuteOfDay = 1500; assert(b.sc.restore(bad) == Status::InvalidPayload);
      bad.s[0].minuteOfDay = 5;
      for (const char* sid : {"sched_1", "sched_001x", "sched_000"}) { memset(bad.s[0].id, 0, kIdLen); strcpy(bad.s[0].id, sid); assert(b.sc.restore(bad) == Status::InvalidPayload); }
      strcpy(bad.s[0].id, "sched_001"); bad.nextId = 100000; assert(b.sc.restore(bad) == Status::InvalidPayload);
      PASS("schedule restore revalidates references, limits and ID counter"); }
    // ---- issue #18: a committed zone edit never leaves schedules that break (or revive after) the next boot.
    // lost = 0: both records saved; 1: the schedule save after the config save is lost (failure / power loss).
    for (int lost = 0; lost < 2; ++lost) { Mem m2; char d1[kIdLen], d2[kIdLen], za[kIdLen], zb[kIdLen], a[kIdLen], b1[kIdLen], n[kIdLen];
      { Boot b(m2);
        assert(b.m.createDevice(DeviceInput{"V1", 0, true}, d1) == Status::Ok && b.m.createDevice(DeviceInput{"V2", 1, true}, d2) == Status::Ok);
        assert(b.m.createZone(ZoneInput{"A", "", "", d1, true, 10, 30, 120, 3}, za) == Status::Ok && b.m.createZone(ZoneInput{"B", "", "", d2, true, 10, 30, 120, 3}, zb) == Status::Ok);
        assert(b.sc.add(ScheduleInput{zb, 0x7F, 360, 10, true}, b1) == Status::Ok && b.sc.add(ScheduleInput{za, 0x7F, 360, 10, true}, a) == Status::Ok);
        if (lost) m2.failKey = "sched";
        assert(b.m.deleteZone(za, b.m.revision()) == Status::Ok); m2.failKey.clear(); }
      { Boot b(m2); assert(b.sc.count() == 1 && b.sc.find(b1) && b.sc.find(b1)->enabled && b.sc.find(b1)->durationSec == 10); // untouched schedule intact
        assert(b.sc.add(ScheduleInput{zb, 0x01, 400, 5, true}, n) == Status::Ok && !strcmp(n, "sched_003")); } }  // ID of the dropped one not reused
    PASS("deleting a zone with a schedule survives reboot, even if the schedule save was lost");
    for (int lost = 0; lost < 2; ++lost) { Mem m2; char d1[kIdLen], za[kIdLen], a[kIdLen];
      { Boot b(m2);
        assert(b.m.createDevice(DeviceInput{"V1", 0, true}, d1) == Status::Ok && b.m.createZone(ZoneInput{"A", "", "", d1, true, 10, 30, 120, 3}, za) == Status::Ok);
        assert(b.sc.add(ScheduleInput{za, 0x7F, 360, 20, true}, a) == Status::Ok);
        if (lost) m2.failKey = "sched";
        assert(b.m.updateZone(za, ZoneInput{"A", "", "", d1, true, 5, 15, 120, 3}, b.m.revision()) == Status::Ok && !b.sc.find(a)->enabled);
        if (lost) {
            const auto rev = b.m.revision();
            assert(b.m.updateZone(za, ZoneInput{"A", "", "", d1, true, 5, 30, 120, 3}, rev) == Status::StorageError);
            assert(b.m.revision() == rev && !b.sc.find(a)->enabled);
        }
        if (!lost) assert(b.m.updateZone(za, ZoneInput{"A", "", "", d1, true, 5, 30, 120, 3}, b.m.revision()) == Status::Ok); } // limit back up before the reboot
      { Boot b(m2); assert(b.sc.count() == 1 && !b.sc.find(a)->enabled);
        m2.failKey.clear();
        assert(b.m.updateZone(za, ZoneInput{"A", "", "", d1, true, 5, 30, 120, 3}, b.m.revision()) == Status::Ok); }
      { Boot b(m2); assert(!b.sc.find(a)->enabled);                                                                // stays off until someone enables it
        b.clk.set(0, 359, 100); b.sc.poll(0); b.clk.set(0, 360, 100); assert(b.sc.poll(1) == 0 && b.f.energize_ == 0); } }
    PASS("a schedule disabled by a lower zone limit stays disabled across reboots and a later raise");
    { Mem m2; char d1[kIdLen], za[kIdLen], a[kIdLen];
      { Boot b(m2);
        assert(b.m.createDevice(DeviceInput{"V1", 0, true}, d1) == Status::Ok && b.m.createZone(ZoneInput{"A", "", "", d1, true, 10, 30, 120, 3}, za) == Status::Ok);
        assert(b.sc.add(ScheduleInput{za, 0x7F, 360, 20, true}, a) == Status::Ok);
        m2.failKey = "cfg"; assert(b.m.deleteZone(za, b.m.revision()) == Status::StorageError && b.sc.find(a)->enabled); m2.failKey = "sched"; // config not saved: schedule untouched
        assert(b.m.updateZone(za, ZoneInput{"A", "", "", d1, true, 5, 15, 120, 3}, b.m.revision()) == Status::Ok); m2.failKey.clear();
        assert(b.m.updateZone(za, ZoneInput{"A", "", "", d1, true, 5, 30, 120, 3}, b.m.revision()) == Status::Ok); } // next commit retries the lost schedule save
      { Boot b(m2); assert(b.sc.find(a) && !b.sc.find(a)->enabled); }
      PASS("failed config save leaves schedules alone; a lost schedule save is retried on the next commit"); }
    { Mem m2; char dd[kIdLen], zz[kIdLen], a[kIdLen]; uint32_t day = 0; // a wrong far-future time, corrected by the operator
      { Boot b(m2); b.m.createDevice(DeviceInput{"V", 0, true}, dd); b.m.createZone(ZoneInput{"A", "", "", dd, true, 10, 30, 120, 3}, zz);
        assert(b.sc.add(ScheduleInput{zz, 0x7F, 360, 10, true}, a) == Status::Ok && !b.sc.markerDay(day));
        b.clk.set(0, 100, 4000); b.sc.poll(0); b.clk.set(0, 101, 4000); b.sc.poll(1); // only the RAM mark moved
        b.clk.set(0, 350, 100); assert(b.sc.alignTo(100, 350) == Status::Ok);
        assert(b.sc.poll(2) == 0); b.clk.set(0, 360, 100); assert(b.sc.poll(3) == 1 && b.sc.markerDay(day) && day == 100);
        b.q.tick(20000); b.clk.set(0, 350, 100); assert(b.sc.alignTo(100, 350) == Status::Ok); // ten minutes back: never repeated
        b.clk.set(0, 360, 100); assert(b.sc.poll(20001) == 0);
        b.clk.set(0, 360, 4000); assert(b.sc.poll(20002) == 1); b.q.tick(40000); } // fired on the wrong day: the saved mark is now 4000
      { Boot b(m2); assert(b.sc.markerDay(day) && day == 4000);
        m2.failKey = "sched"; assert(b.sc.alignTo(101, 360) == Status::StorageError && b.sc.markerDay(day) && day == 4000); m2.failKey.clear();
        assert(b.sc.alignTo(101, 360) == Status::Ok); b.clk.set(1, 360, 101); assert(b.sc.poll(0) == 0); } // the minute being set never fires
      { Boot b(m2); assert(b.sc.markerDay(day) && day == 101);
        b.clk.set(2, 359, 102); b.sc.poll(0); b.clk.set(2, 360, 102); assert(b.sc.poll(1) == 1);
        assert(b.sc.alignTo(102 + 367, 10) == Status::Ok && b.sc.markerDay(day) && day == 469); } // long gap: saved now, so the next boot accepts the time
      PASS("setting the clock frees schedules stuck behind a far-future mark, without repeats"); }
    { Mem m2; Boot b(m2); DurableBudgetStore bs(m2); DailyBudget bud(bs); bud.begin(); char dd[kIdLen], zz[kIdLen], a[kIdLen];
      b.m.createDevice(DeviceInput{"V", 0, true}, dd); b.m.createZone(ZoneInput{"A", "", "", dd, true, 10, 30, 120, 3}, zz);
      assert(b.sc.add(ScheduleInput{zz, 0x7F, 360, 10, true}, a) == Status::Ok);
      b.clk.set(0, 359, 30000); b.sc.poll(0); b.clk.set(0, 360, 30000); assert(b.sc.poll(1) == 1);
      struct Dev : RtcDevice { int64_t t = 0; bool ok = true; bool read(RtcReading& o) override { o.utc = t; o.stopped = false; return ok; } bool write(int64_t u) override { t = u; return ok; } } dev;
      RtcClock rc(dev, [] { return 0u; }); int64_t u; assert(parseLocalTime("2026-12-03 10:00:00", u));
      m2.failKey = "sched"; assert(setClock(rc, bud, b.sc, u) == Status::StorageError && !rc.valid() && rc.state() == ClockState::NotSaved); m2.failKey.clear();
      assert(setClock(rc, bud, b.sc, u) == Status::Ok && rc.valid() && rc.now().minuteOfDay == 600);
      uint32_t charged;
      assert(bud.reserve(zz, 10, 10, rc, charged) == Status::Ok);
      m2.failKey = "bud";
      assert(setClock(rc, bud, b.sc, u + 86400) == Status::StorageError && dev.t == u);
      m2.failKey.clear();
      assert(setClock(rc, bud, b.sc, u + 86400) == Status::Ok);
      DurableBudgetStore disk(m2); DailyBudget restarted(disk); restarted.begin();
      RtcClock reboot(dev, [] { return 0u; }); reboot.setKnownDay(restarted.watermarkDay()); reboot.poll(false);
      assert(restarted.check(zz, 1, 10, reboot) == Status::DailyLimitExceeded);
      b.clk.set(0, 0, charged + 2);
      assert(restarted.reserve(zz, 1, 10, b.clk, charged) == Status::Ok && restarted.totalSec() == 1);
      PASS("explicit forward set retains charge through reboot, subsequent natural midnight resets");
      dev.ok = false; assert(setClock(rc, bud, b.sc, u) == Status::ClockInvalid && !rc.valid());
      PASS("the new time counts only after the day marks are durable"); }
    { Mem copy = mem; Boot b(copy);
      b.clk.set(0, 350, 100); b.sc.poll(0);
      assert(b.sc.alignTo(100, 360) == Status::Ok);
      b.clk.set(0, 360, 100); assert(!b.sc.poll(1) && !b.f.energize_);
      PASS("operator jump directly onto due minute never fires"); }
    { EventLog log; for (uint32_t i = 0; i < kLogCap + 10; ++i) log.add(EventType::TaskFinished, "task_001", 0, 0, i);
      assert(log.size() == kLogCap && log.total() == kLogCap + 10 && log.overwritten() == 10 && log.at(0)->tsMs == 10);
      const Event* pg[20]; assert(log.page(kLogCap - 5, 20, pg) == 5 && pg[4]->tsMs == kLogCap + 9); assert(!log.at(kLogCap));
      PASS("event log is bounded, oldest overwritten, paginated"); }
    { Mem m2; Boot b(m2); EventLog log; b.q.setLog(&log); char dd[kIdLen], zz[kIdLen]; uint32_t id;
      b.m.createDevice(DeviceInput{"V", 0, true}, dd); b.m.createZone(ZoneInput{"A", "", "", dd, true, 10, 30, 120, 3}, zz);
      assert(b.q.enqueue(zz, 5, TaskSource::Manual, 100, id) == Status::Ok); b.q.tick(5100);
      assert(log.size() == 1 && log.at(0)->type == EventType::TaskFinished && log.at(0)->status == (uint8_t)TaskStatus::Completed && log.at(0)->tsMs == 5100);
      PASS("task transitions are logged once, not per tick"); }
    { Mem disk; char device[kIdLen], zone[kIdLen], schedule[kIdLen];
      { Boot b(disk); disk.failKey = "cfg";
        assert(b.m.createDevice(DeviceInput{"V", 0, true}, device) == Status::StorageError);
        disk.failKey.clear(); } // only the allocated ID reached storage
      { Boot b(disk);
        assert(b.m.deviceCount() == 0);
        assert(b.m.createDevice(DeviceInput{"V", 0, true}, device) == Status::Ok);
        assert(strcmp(device, "dev_001") != 0);
        assert(b.m.createZone(ZoneInput{"A", "", "", device, true, 10, 30, 120, 3}, zone) == Status::Ok);
        assert(b.sc.add(ScheduleInput{zone, 0x7F, 360, 10, true}, schedule) == Status::Ok);
        DurableBudgetStore store(disk); DailyBudget budget(store); budget.begin();
        b.q.setBudget(&budget, &b.clk); uint32_t task;
        assert(b.q.enqueue(zone, 10, TaskSource::Manual, 100, task) == Status::Ok);
        assert(b.f.energize_ == 1 && budget.usedSec(zone) == 10); } // power loss while ON
      { Boot b(disk); DurableBudgetStore store(disk); DailyBudget budget(store); budget.begin();
        assert(b.sc.find(schedule) && b.m.findZone(zone) && budget.usedSec(zone) == 10);
        b.q.setBudget(&budget, &b.clk); b.q.tick(101);
        assert(!b.q.running() && !b.f.energize_);
        disk.failKey = "bud"; uint32_t task;
        assert(b.q.enqueue(zone, 10, TaskSource::Manual, 102, task) == Status::Ok);
        assert(b.q.find(task) && b.q.find(task)->reason == StopReason::StorageFault);
        assert(!b.q.running() && !b.f.energize_ && budget.usedSec(zone) == 10); }
      PASS("partial setup and mid-task reboot keep IDs, schedule and reservation; failed budget blocks ON"); }
    printf("%d passed\n", count);
}
