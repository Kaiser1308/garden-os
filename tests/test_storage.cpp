#include "Storage.h"
#include <cassert>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
using namespace garden;
struct Mem : BlobStore { // simulated flash/NVS with injectable failures
    std::map<std::string, std::vector<uint8_t>> m; bool failWrite = false; int tearAfter = -1; // tearAfter: write N bytes then "power loss"
    bool read(const char* k, uint8_t* b, size_t cap, size_t& len) override {
        auto it = m.find(k); if (it == m.end() || it->second.size() > cap) return false;
        memcpy(b, it->second.data(), it->second.size()); len = it->second.size(); return true; }
    bool write(const char* k, const uint8_t* b, size_t len) override {
        if (failWrite) return false;
        if (tearAfter >= 0) { m[k].assign(b, b + ((size_t)tearAfter < len ? (size_t)tearAfter : len)); return false; }
        m[k].assign(b, b + len); return true; }
};
struct Fake : Output { void allOff() override {} bool allInactive() const override { return true; } void energize(uint8_t) override {} };
static int count = 0;
#define PASS(name) do { ++count; printf("PASS %s\n", name); } while (0)

int main() {
    { assert(crc32(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u); PASS("crc32 known vector"); }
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
    printf("%d passed\n", count);
}
