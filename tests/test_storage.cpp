#include "Storage.h"
#include <cassert>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>
using namespace garden;
struct Mem : BlobStore { // simulated flash/NVS with injectable failures
    std::map<std::string, std::vector<uint8_t>> m; std::set<std::string> badRead; bool failWrite = false; int tearAfter = -1; // tearAfter: write N bytes then "power loss"
    ReadResult read(const char* k, uint8_t* b, size_t cap, size_t& len) override {
        auto it = m.find(k); if (it == m.end()) return ReadResult::NotFound;
        if (badRead.count(k) || it->second.size() > cap) return ReadResult::Error;
        memcpy(b, it->second.data(), it->second.size()); len = it->second.size(); return ReadResult::Ok; }
    bool write(const char* k, const uint8_t* b, size_t len) override {
        if (failWrite) return false;
        if (tearAfter >= 0) { m[k].assign(b, b + ((size_t)tearAfter < len ? (size_t)tearAfter : len)); return false; }
        m[k].assign(b, b + len); return true; }
};
struct Fake : Output { void allOff() override {} bool allInactive() const override { return true; } void energize(uint8_t) override {} };
static int count = 0;
#define PASS(name) do { ++count; printf("PASS %s\n", name); } while (0)

int main() {
    { Mem s; Fake f; IrrigationEngine e(f); e.begin(); MemoryIdAllocator ids;
      RedundantRecord old(s, "cfg", 0x47434647u);
      struct LegacyConfig {
          DeviceConfig devices[kMaxDevices]; uint8_t deviceCount;
          ZoneConfig zones[kMaxZones]; uint8_t zoneCount;
          uint32_t revision;
      };
      LegacyConfig seed{}; seed.revision = 7;
      seed.devices[0] = DeviceConfig{"dev_001", "Van", 0, true}; seed.deviceCount = 1;
      seed.zones[0] = ZoneConfig{"zone_001", "Khu", "", "", "dev_001", true, 5, 10, 20, 1}; seed.zoneCount = 1;
      static_assert(sizeof seed == offsetof(ConfigState, deviceName), "legacy snapshot layout changed");
      const auto* bytes = reinterpret_cast<const uint8_t*>(&seed);
      assert(old.save(bytes, sizeof seed));
      DurableConfigStorage ds(s); ConfigManager m(e, ids, ds); ConfigState loaded;
      assert(ds.load(loaded) == LoadResult::Ok && m.restore(loaded) == Status::Ok);
      assert(m.revision() == 7 && !strcmp(m.deviceName(), "Garden OS"));
      assert(m.renameController("Vườn", 7) == Status::Ok);
      s.tearAfter = 20;
      assert(m.renameController("Other", 8) == Status::StorageError && m.revision() == 8);
      DurableConfigStorage reboot(s); ConfigManager after(e, ids, reboot);
      assert(reboot.load(loaded) == LoadResult::Ok && after.restore(loaded) == Status::Ok);
      assert(!strcmp(after.deviceName(), "Vườn") && after.revision() == 8);
      assert(after.findZone("zone_001") && after.channelOfZone(*after.findZone("zone_001")) == 0);
      strcpy(loaded.zones[0].deviceId, "dev_999");
      assert(after.restore(loaded) == Status::DeviceNotFound);
      strcpy(loaded.zones[0].deviceId, "dev_001");
      assert(after.renameController("Vườn", 8) == Status::Ok && after.revision() == 8);
      memset(loaded.deviceName, 'x', sizeof loaded.deviceName);
      assert(after.restore(loaded) == Status::InvalidPayload);
      s.tearAfter = -1;
      RedundantRecord malformed(s, "cfg", 0x47434647u);
      assert(malformed.save(reinterpret_cast<const uint8_t*>(&loaded), sizeof seed + 1));
      assert(reboot.load(loaded) == LoadResult::Corrupt && !reboot.save(loaded));
      PASS("legacy config defaults, rename survives torn next write, malformed sizes and names refused"); }
    { assert(crc32(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u); PASS("crc32 known vector"); }
    {
        Mem store;
        std::vector<uint8_t> payload(kMaxRecordPayload), output(kMaxRecordPayload);
        for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<uint8_t>(i);
        RedundantRecord writer(store, "max", 1);
        assert(writer.save(payload.data(), payload.size()));
        for (int generation = 2; generation <= 3; ++generation) {
            payload.back()++;
            RedundantRecord coldWriter(store, "max", 1);
            assert(coldWriter.save(payload.data(), payload.size()));
            RedundantRecord reader(store, "max", 1);
            size_t len = 0;
            assert(reader.load(output.data(), output.size(), len) == LoadResult::Ok);
            assert(len == payload.size() && output == payload);
            uint8_t sentinel = 42;
            len = 99;
            assert(reader.load(&sentinel, 1, len) == LoadResult::Corrupt);
            assert(sentinel == 42 && len == 99);
        }
        PASS("cold saves preserve full-size alternating payloads; short reads leave caller untouched");
    }
    { Mem s; DurableObject<uint32_t> o(s, "t", 1); uint32_t v = 0;
      assert(o.load(v) == LoadResult::Empty);
      assert(o.save(7u) && o.save(8u) && o.save(9u));
      DurableObject<uint32_t> o2(s, "t", 1); assert(o2.load(v) == LoadResult::Ok && v == 9 && o2.generation() == 3);
      PASS("round trip; newest generation wins across A/B"); }
    { Mem s; DurableObject<uint32_t> o(s, "t", 1); uint32_t v;
      assert(o.save(1u) && o.save(2u));
      s.tearAfter = 5; assert(!o.save(3u)); s.tearAfter = -1; // torn write damages only the older slot
      DurableObject<uint32_t> o2(s, "t", 1); assert(o2.load(v) == LoadResult::Ok && v == 2);
      assert(o2.save(4u)); DurableObject<uint32_t> o3(s, "t", 1); assert(o3.load(v) == LoadResult::Ok && v == 4);
      PASS("interrupted write keeps previous generation; later save recovers"); }
    { Mem s; DurableObject<uint32_t> o(s, "t", 1); uint32_t v;
      assert(o.save(1u)); s.failWrite = true; assert(!o.save(2u)); s.failWrite = false;
      assert(o.load(v) == LoadResult::Ok && v == 1);
      PASS("failed write reports false; old value intact"); }
    { Mem s; DurableObject<uint32_t> o(s, "t", 1); uint32_t v;
      assert(o.save(1u) && o.save(2u));
      s.m["t.b"][16] ^= 0x40; s.m["t.a"][16] ^= 0x40; // bit rot in both
      assert(o.load(v) == LoadResult::Corrupt);
      s.m["t.a"][16] ^= 0x40; assert(o.load(v) == LoadResult::Ok);
      PASS("CRC detects corruption; one good copy is enough"); }
    { Mem s; DurableObject<uint32_t> o(s, "t", 1); uint32_t v; assert(o.save(5u));
      DurableObject<uint16_t> wrong(s, "t", 1); uint16_t w; assert(wrong.load(w) == LoadResult::Corrupt); // size mismatch
      DurableObject<uint32_t> other(s, "t", 2); assert(other.load(v) == LoadResult::Corrupt);             // wrong magic
      PASS("size/magic mismatch rejected, never reinterpreted"); }
    { Mem s; DurableConfigStorage ds(s); Fake f; IrrigationEngine e(f); DurableIdAllocator ids(s); ids.begin();
      ConfigManager m(e, ids, ds); e.begin(); char d[kIdLen], z[kIdLen];
      assert(m.createDevice(DeviceInput{"Van 1", 0, true}, d) == Status::Ok);
      assert(m.createZone(ZoneInput{"Sầu riêng", "", "", d, true, 10, 30, 60, 2}, z) == Status::Ok);
      // reboot
      DurableConfigStorage ds2(s); DurableIdAllocator ids2(s); ids2.begin(); Fake f2; IrrigationEngine e2(f2); ConfigManager m2(e2, ids2, ds2); e2.begin();
      ConfigState loaded; assert(ds2.load(loaded) == LoadResult::Ok && m2.restore(loaded) == Status::Ok);
      assert(m2.findZone(z) && m2.findDevice(d) && m2.revision() == m.revision() && m2.channelOfZone(*m2.findZone(z)) == 0);
      char d2[kIdLen]; assert(m2.createDevice(DeviceInput{"Van 2", 1, true}, d2) == Status::Ok);
      assert(strcmp(d2, "dev_002") == 0); // ID not reused after reboot
      assert(m2.deleteZone(z, m2.revision()) == Status::Ok); char z2[kIdLen];
      assert(m2.createZone(ZoneInput{"X", "", "", d, true, 10, 30, 60, 2}, z2) == Status::Ok && strcmp(z2, "zone_002") == 0);
      PASS("config + ID counters survive reboot; IDs never reused"); }
    { Mem s; DurableConfigStorage ds(s); Fake f; IrrigationEngine e(f); DurableIdAllocator ids(s); ids.begin(); ConfigManager m(e, ids, ds); e.begin();
      char d[kIdLen]; s.failWrite = true;
      assert(m.createDevice(DeviceInput{"Van 1", 0, true}, d) == Status::IdExhausted); // ID counter not durable => no ID
      assert(m.deviceCount() == 0);
      PASS("storage failure: no config success reported, nothing created"); }
    { Mem s; DurableConfigStorage ds(s); Fake f; IrrigationEngine e(f); DurableIdAllocator ids(s); ids.begin(); ConfigManager m(e, ids, ds); e.begin();
      char d[kIdLen]; assert(m.createDevice(DeviceInput{"Van 1", 0, true}, d) == Status::Ok);
      s.failWrite = true; const uint32_t rev = m.revision();
      assert(m.updateDevice(d, DeviceInput{"Van 1b", 0, true}, rev) == Status::StorageError && m.revision() == rev && strcmp(m.findDevice(d)->name, "Van 1") == 0);
      PASS("failed config save leaves old config and revision in force"); }
    { ConfigState bad; bad.deviceCount = 1; bad.revision = 1; strcpy(bad.devices[0].id, "dev_001"); strcpy(bad.devices[0].name, "V"); bad.devices[0].channel = 7;
      Mem s; DurableIdAllocator ids(s); DurableConfigStorage ds(s); Fake f; IrrigationEngine e(f); ConfigManager m(e, ids, ds); e.begin();
      assert(m.restore(bad) == Status::InvalidChannel && m.deviceCount() == 0); // arbitrary channel rejected
      bad.devices[0].channel = 0; bad.zoneCount = 1; strcpy(bad.zones[0].id, "zone_001"); strcpy(bad.zones[0].name, "Z"); strcpy(bad.zones[0].deviceId, "dev_099");
      bad.zones[0].defaultSec = 5; bad.zones[0].maxSec = 10; bad.zones[0].dailyLimitSec = 20; bad.zones[0].priority = 1;
      assert(m.restore(bad) == Status::DeviceNotFound && m.zoneCount() == 0); // dangling relation rejected
      bad.zones[0].maxSec = 9999; strcpy(bad.zones[0].deviceId, "dev_001");
      assert(m.restore(bad) == Status::InvalidDuration);
      memset(bad.devices[0].name, 'a', sizeof bad.devices[0].name); bad.zones[0].maxSec = 10;
      assert(m.restore(bad) == Status::InvalidPayload); // unterminated string
      e.unlock(); bad.devices[0].name[0] = 'V'; bad.devices[0].name[1] = 0; assert(m.restore(bad) == Status::Busy); // only while locked
      PASS("restore revalidates untrusted snapshot (channel, relations, limits, strings, lock)"); }
    { Mem s; DurableLockStore l(s); bool v; assert(l.load(v) == LoadResult::Empty);
      assert(l.save(true) && l.load(v) == LoadResult::Ok && v); assert(l.save(false) && l.load(v) == LoadResult::Ok && !v);
      DurableBudgetStore b(s); BudgetRecord r; r.dayValid = true; r.day = 42; r.totalSec = 5; assert(b.save(r));
      BudgetRecord q; assert(b.load(q) == LoadResult::Ok && q.day == 42 && q.totalSec == 5);
      PASS("lock and budget stores round trip"); }
    // ---- issue #21: an unreadable record is never mistaken for a factory-fresh one
    { Mem s; bool v = false; { DurableLockStore l(s); assert(l.save(true) && l.save(true)); }
      s.badRead = {"lock.a", "lock.b"}; { DurableLockStore l(s); assert(l.load(v) == LoadResult::Corrupt); }
      s.badRead.clear(); { DurableLockStore l(s); assert(l.load(v) == LoadResult::Ok && v); }            // transient error: lock still there
      Mem fresh; DurableLockStore f(fresh); assert(f.load(v) == LoadResult::Empty);                        // really empty stays Empty
      PASS("both copies unreadable is Corrupt, not Empty; a fresh store is still Empty"); }
    { Mem s; uint32_t v = 0; { DurableObject<uint32_t> o(s, "t", 1); assert(o.save(1u) && o.save(2u)); }      // newest = t.b
      s.badRead = {"t.b"}; DurableObject<uint32_t> o(s, "t", 1);
      assert(o.load(v) == LoadResult::Corrupt);                                                            // the older copy may be stale: not trusted
      assert(o.save(9u)); s.badRead.clear();                                                                // explicit save replaces the unreadable copy
      DurableObject<uint32_t> o2(s, "t", 1); assert(o2.load(v) == LoadResult::Ok && v == 9);
      PASS("one unreadable copy never falls back to a possibly stale one; explicit save recovers"); }
    { Mem s; uint32_t v = 0; { DurableObject<uint32_t> o(s, "t", 1); for (uint32_t i = 1; i <= 6; ++i) assert(o.save(i)); }
      s.badRead = {"t.a", "t.b"}; DurableObject<uint32_t> o(s, "t", 1); assert(o.load(v) == LoadResult::Corrupt && o.save(9u)); s.badRead.clear();
      DurableObject<uint32_t> o2(s, "t", 1); assert(o2.load(v) == LoadResult::Ok && v == 9);                  // old generation 6 must not win over the recovery save
      PASS("recovery save over two unreadable copies is not undone when they become readable"); }
    { Mem s; uint32_t v = 0; s.m["t.a"].assign(kMaxRecordPayload * 2, 0); DurableObject<uint32_t> o(s, "t", 1);
      assert(o.load(v) == LoadResult::Corrupt);
      PASS("oversized record is Corrupt, not Empty"); }
    { Mem s; bool v = false; { DurableLockStore l(s); assert(l.save(false) && l.save(true)); }               // newest (lock.b) says locked
      s.m["lock.b"][16] ^= 0x40; { DurableLockStore l(s); assert(l.load(v) == LoadResult::Corrupt);            // would otherwise fall back to "not locked"
        assert(l.save(false)); }
      { DurableLockStore l(s); assert(l.load(v) == LoadResult::Ok && !v); }
      s.m["lock.a"][16] ^= 0x40; s.m["lock.b"][16] ^= 0x40; { DurableLockStore l(s); assert(l.load(v) == LoadResult::Corrupt && l.save(false)); }
      { DurableLockStore l(s); assert(l.load(v) == LoadResult::Ok && !v); }                                    // one explicit recovery repairs both copies
      PASS("a damaged fault-lock copy fails closed until an explicit recovery"); }
    { Mem s; uint32_t n = 0; { DurableIdAllocator a(s); a.begin(); assert(a.next(IdKind::Zone, n) && n == 1); }
      s.badRead = {"ids.a"}; DurableIdAllocator a(s); a.begin(); assert(!a.next(IdKind::Zone, n));
      PASS("unreadable ID counter hands out no IDs"); }
    { Mem s; char d[kIdLen]; ConfigState c; // config unreadable at boot => RAM config is empty: an edit must not replace the real one
      { DurableConfigStorage ds(s); Fake f; IrrigationEngine e(f); DurableIdAllocator ids(s); ids.begin(); ConfigManager m(e, ids, ds); e.begin();
        assert(m.createDevice(DeviceInput{"V1", 0, true}, d) == Status::Ok && m.createDevice(DeviceInput{"V2", 1, true}, d) == Status::Ok); }
      s.badRead = {"cfg.b"};
      { DurableConfigStorage ds(s); Fake f; IrrigationEngine e(f); DurableIdAllocator ids(s); ids.begin(); ConfigManager m(e, ids, ds); e.begin();
        assert(ds.load(c) == LoadResult::Corrupt && m.createDevice(DeviceInput{"New", 0, true}, d) == Status::StorageError && m.deviceCount() == 0); }
      s.badRead.clear(); DurableConfigStorage ds(s); assert(ds.load(c) == LoadResult::Ok && c.deviceCount == 2);
      ScheduleState st; st.nextId = 7; { DurableScheduleStorage ss(s); assert(ss.save(st)); }
      s.badRead = {"sched.a"}; { DurableScheduleStorage ss(s); ScheduleState x; assert(ss.load(x) == LoadResult::Corrupt && !ss.save(x)); }
      s.badRead.clear(); DurableScheduleStorage ss(s); assert(ss.load(st) == LoadResult::Ok && st.nextId == 7);
      PASS("config and schedules that could not be loaded are never overwritten by a later edit"); }
    // ---- issue #22: losing only the ID counter must not hand out IDs the surviving config already uses
    for (int behind = 0; behind < 2; ++behind) { Mem s; char d[kIdLen], z[kIdLen];
      { DurableConfigStorage ds(s); Fake f; IrrigationEngine e(f); DurableIdAllocator ids(s); ids.begin(); ConfigManager m(e, ids, ds); e.begin();
        assert(m.createDevice(DeviceInput{"V0", 0, true}, d) == Status::Ok && m.deleteDevice(d, m.revision()) == Status::Ok);
        const std::map<std::string, std::vector<uint8_t>> old = s.m;                                          // counter as of device 1, no zone
        assert(m.createDevice(DeviceInput{"V1", 0, true}, d) == Status::Ok && !strcmp(d, "dev_002"));
        assert(m.createZone(ZoneInput{"A", "", "", d, true, 10, 30, 60, 2}, z) == Status::Ok && !strcmp(z, "zone_001"));
        for (const char* k : {"ids.a", "ids.b"}) { s.m.erase(k); if (behind && old.count(k)) s.m[k] = old.at(k); } }
      for (int boot = 0; boot < 3; ++boot) {                                                                   // repeated reboots stay consistent
        DurableConfigStorage ds(s); Fake f; IrrigationEngine e(f); DurableIdAllocator ids(s); ids.begin(); ConfigManager m(e, ids, ds); e.begin();
        ConfigState c; assert(ds.load(c) == LoadResult::Ok && m.restore(c) == Status::Ok);
        if (boot == 0) { char d2[kIdLen], z2[kIdLen];
          assert(m.createDevice(DeviceInput{"V2", 1, true}, d2) == Status::Ok && !strcmp(d2, "dev_003"));
          assert(m.createZone(ZoneInput{"B", "", "", d2, true, 10, 30, 60, 2}, z2) == Status::Ok && !strcmp(z2, "zone_002")); }
        else assert(m.deviceCount() == 2 && m.zoneCount() == 2); } }
    PASS("lost or stale ID counter is raised above every ID in the surviving config");
    { struct Stuck : IdAllocator { bool next(IdKind, uint32_t& o) override { o = 1; return true; } } ids; // a counter that repeats itself
      Mem s; DurableConfigStorage ds(s); Fake f; IrrigationEngine e(f); ConfigManager m(e, ids, ds); e.begin(); char d[kIdLen], d2[kIdLen], z[kIdLen];
      assert(m.createDevice(DeviceInput{"V1", 0, true}, d) == Status::Ok && m.createDevice(DeviceInput{"V2", 1, true}, d2) == Status::IdExhausted && m.deviceCount() == 1);
      assert(m.createZone(ZoneInput{"A", "", "", d, true, 10, 30, 60, 2}, z) == Status::Ok);
      PASS("a duplicate ID is refused before anything is saved"); }
    { ConfigState bad; bad.deviceCount = 1; bad.revision = 1; strcpy(bad.devices[0].name, "V"); bad.devices[0].channel = 0;
      Mem s; DurableIdAllocator ids(s); DurableConfigStorage ds(s); Fake f; IrrigationEngine e(f); ConfigManager m(e, ids, ds); e.begin();
      for (const char* id : {"dev_", "dev_x", "dev_000", "dev_1", "dev_001x", "dev_-01"}) { memset(bad.devices[0].id, 0, kIdLen); strcpy(bad.devices[0].id, id); assert(m.restore(bad) == Status::InvalidPayload); }
      memset(bad.devices[0].id, 0, kIdLen); strcpy(bad.devices[0].id, "dev_001"); assert(m.restore(bad) == Status::Ok);
      PASS("restore accepts only IDs this firmware can generate"); }
    { Mem s; BudgetRecord r;
      DurableBudgetStore store(s);
      assert(store.save(r));
      r.dayValid = true; r.day = 42; r.entryCount = 1;
      strcpy(r.entries[0].zoneId, "zone_001");
      r.entries[0].usedSec = r.totalSec = 10;
      assert(store.save(r));
      s.m["bud.b"].back() ^= 1;
      DurableBudgetStore after(s); DailyBudget budget(after, 10); budget.begin();
      assert(budget.faulted());
      PASS("damage to newest reservation never restores the older unused allowance"); }
    { Mem s; DurableBudgetStore store(s); DailyBudget first(store, 10); first.begin();
      assert(!first.faulted() && !first.dayKnown() && s.m.empty());
      BudgetRecord r; r.dayValid = true; r.day = 100; assert(store.save(r));
      r.entryCount = 1; strcpy(r.entries[0].zoneId, "zone_001");
      r.entries[0].usedSec = r.totalSec = 10; assert(store.save(r));
      for (bool both : {false, true}) {
          Mem lost = s; lost.m.erase("bud.b"); if (both) lost.m.erase("bud.a");
          const auto before = lost.m;
          DurableBudgetStore after(lost); DailyBudget reboot(after, 10); reboot.begin();
          assert(reboot.faulted() && lost.m == before);
      }
      PASS("first boot is empty but loss of newest or both budget slots faults without repair"); }
    { Mem s; BudgetRecord r; r.dayValid = true; r.day = 100;
      DurableObject<BudgetRecord> legacy(s, "bud", 0x47425547u);
      assert(legacy.save(r));
      DurableBudgetStore upgraded(s); BudgetRecord restored;
      assert(upgraded.load(restored) == LoadResult::Ok && restored.day == 100);
      assert(s.m.count("bud.check") && !s.m.count("bud.b"));
      s.badRead.insert("bud.check");
      DurableBudgetStore unreadable(s); assert(unreadable.load(restored) == LoadResult::Corrupt);
      s.badRead.clear();
      Mem interrupted = s;
      r.day = 101; assert(upgraded.save(r));
      interrupted.m["bud.check"] = s.m["bud.check"]; // cut after check, before A/B write
      DurableBudgetStore incomplete(interrupted);
      assert(incomplete.load(restored) == LoadResult::Corrupt);
      PASS("legacy migration preserves budget, unreadable check and interrupted save fail closed"); }
    printf("%d passed\n", count);
}
