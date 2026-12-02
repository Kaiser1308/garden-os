#include "Config.h"
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace garden;
struct Fake : Output {
    bool on[2] = {false, false}; int energizeCalls = 0;
    void allOff() override { on[0] = on[1] = false; } bool allInactive() const override { return !on[0] && !on[1]; }
    void energize(uint8_t z) override { assert(z < 2); on[0] = on[1] = false; on[z] = true; ++energizeCalls; }
};
struct Store : ConfigStorage {
    bool fail = false; int saves = 0; uint32_t lastRev = 0; const ConfigManager* mgr = nullptr; uint32_t revSeenDuringSave = 0;
    bool save(const ConfigState& c) override {
        if (mgr) revSeenDuringSave = mgr->revision(); // must still be the OLD revision: persist before publish
        if (fail) return false;
        ++saves; lastRev = c.revision; return true;
    }
};
struct Env {
    Fake f; IrrigationEngine e{f}; MemoryIdAllocator ids; Store st; ConfigManager m{e, ids, st};
    Env() { e.begin(); e.unlock(); st.mgr = &m; }
    char d1[kIdLen], d2[kIdLen], z1[kIdLen], z2[kIdLen];
    void seed() { // two devices (ch 0,1), two zones
        DeviceInput a{"Van 1", 0, true}, b{"Van 2", 1, true};
        assert(m.createDevice(a, d1) == Status::Ok); assert(m.createDevice(b, d2) == Status::Ok);
        assert(m.createZone(zin("Sau rieng", d1), z1) == Status::Ok); assert(m.createZone(zin("Rau", d2), z2) == Status::Ok);
    }
    static ZoneInput zin(const char* name, const char* dev) { return ZoneInput{name, "mo ta", "trees", dev, true, 10, 30, 120, 3}; }
};
static int count = 0;
#define PASS(name) do { ++count; printf("PASS %s\n", name); } while (0)

int main() {
    { Env x; assert(channelGpio(0) == 25 && channelGpio(1) == 26 && channelGpio(2) == -1 && channelGpio(255) == -1); PASS("channel allowlist is only GPIO25/26"); }
    { Env x; char id[kIdLen]; DeviceInput a{"Van 1", 0, true};
      assert(x.m.createDevice(a, id) == Status::Ok); assert(!strcmp(id, "dev_001"));
      assert(x.m.revision() == 2 && x.st.saves == 1 && x.m.deviceCount() == 1);
      assert(x.m.findDevice("dev_001") && x.m.findDevice("dev_001")->channel == 0 && !x.m.findDevice("dev_002") && !x.m.findDevice(nullptr));
      assert(x.f.energizeCalls == 0); PASS("create/read device, never energizes"); }
    { Env x; char id[kIdLen];
      assert(x.m.createDevice(DeviceInput{nullptr, 0, true}, id) == Status::InvalidPayload);
      assert(x.m.createDevice(DeviceInput{"", 0, true}, id) == Status::InvalidPayload);
      assert(x.m.createDevice(DeviceInput{"   ", 0, true}, id) == Status::InvalidPayload);
      assert(x.m.createDevice(DeviceInput{"tab\there", 0, true}, id) == Status::InvalidPayload);
      assert(x.m.createDevice(DeviceInput{"0123456789012345678901234567890X", 0, true}, id) == Status::InvalidPayload); // 32 chars
      assert(x.m.createDevice(DeviceInput{"0123456789012345678901234567890", 0, true}, id) == Status::Ok); // 31 chars
      assert(x.m.createDevice(DeviceInput{"Van", 2, true}, id) == Status::InvalidChannel);
      assert(x.m.createDevice(DeviceInput{"Van", 255, true}, id) == Status::InvalidChannel);
      assert(x.st.saves == 1); PASS("device validation: name, channel allowlist"); }
    { Env x; char id[kIdLen];
      assert(x.m.createDevice(DeviceInput{"A", 0, true}, id) == Status::Ok);
      assert(x.m.createDevice(DeviceInput{"B", 0, true}, id) == Status::ChannelInUse);
      assert(x.m.createDevice(DeviceInput{"Van \xE1\xBA\xA7u", 1, true}, id) == Status::Ok); // UTF-8 ok
      assert(x.m.createDevice(DeviceInput{"C", 1, true}, id) == Status::ChannelInUse || x.m.deviceCount() == 2);
      PASS("duplicate channel rejected, UTF-8 names accepted"); }
    { Env x; x.seed(); const uint32_t r = x.m.revision();
      assert(x.m.updateDevice("dev_001", DeviceInput{"Van A", 0, true}, r) == Status::Ok);
      assert(!strcmp(x.m.findDevice("dev_001")->name, "Van A") && x.m.revision() == r + 1);
      assert(x.m.updateDevice("dev_001", DeviceInput{"Van A", 1, true}, r + 1) == Status::ChannelInUse); // d2 owns ch1
      assert(x.m.updateDevice("dev_001", DeviceInput{"Van A", 0, true}, r) == Status::RevisionConflict);
      assert(x.m.updateDevice("dev_999", DeviceInput{"X", 0, true}, r + 1) == Status::DeviceNotFound);
      PASS("update device: rename, stale revision, channel clash, not found"); }
    { Env x; x.seed(); const uint32_t r = x.m.revision();
      assert(x.m.deleteDevice(x.d1, r) == Status::DeviceBound); assert(x.m.deviceCount() == 2 && x.m.revision() == r);
      assert(x.m.deleteZone(x.z1, r) == Status::Ok);
      assert(x.m.deleteDevice(x.d1, r) == Status::RevisionConflict);
      assert(x.m.deleteDevice(x.d1, r + 1) == Status::Ok && x.m.deviceCount() == 1 && !x.m.findDevice(x.d1));
      assert(x.m.deleteDevice(x.d1, r + 2) == Status::DeviceNotFound);
      PASS("delete device: bound is rejected, free is removed"); }
    { Env x; x.seed(); char id[kIdLen];
      assert(x.m.createZone(Env::zin("Z3", "dev_001"), id) == Status::DeviceInUse);
      assert(x.m.createZone(Env::zin("Z3", "dev_777"), id) == Status::DeviceNotFound);
      assert(x.m.createZone(Env::zin("Z3", nullptr), id) == Status::InvalidPayload);
      assert(x.m.createZone(Env::zin(nullptr, x.d1), id) == Status::InvalidPayload);
      assert(x.m.zoneCount() == 2); PASS("zone binding: unique device, existing device"); }
    { Env x; x.seed(); char id[kIdLen]; char dev[kIdLen];
      assert(x.m.deleteZone(x.z2, x.m.revision()) == Status::Ok);
      auto bad = [&](ZoneInput z) { return x.m.createZone(z, id); };
      ZoneInput g = Env::zin("Z", x.d2);
      ZoneInput t = g; t.defaultSec = 0; assert(bad(t) == Status::InvalidDuration);
      t = g; t.defaultSec = 31; assert(bad(t) == Status::InvalidDuration);           // default > max
      t = g; t.maxSec = 61; assert(bad(t) == Status::InvalidDuration);               // > hard cap
      t = g; t.dailyLimitSec = 9; assert(bad(t) == Status::InvalidDuration);         // daily < default
      t = g; t.dailyLimitSec = 86401; assert(bad(t) == Status::InvalidDuration);
      t = g; t.priority = 0; assert(bad(t) == Status::InvalidPayload);
      t = g; t.priority = 10; assert(bad(t) == Status::InvalidPayload);
      t = g; t.icon = "Bad Icon!"; assert(bad(t) == Status::InvalidPayload);
      t = g; t.description = "0123456789012345678901234567890123456789012345678901234567890123"; assert(bad(t) == Status::InvalidPayload); // 64
      t = g; t.defaultSec = 60; t.maxSec = 60; t.dailyLimitSec = 86400; t.priority = 1; assert(bad(t) == Status::Ok);
      (void)dev; PASS("zone validation: limits, priority, icon, description"); }
    { Env x; char id[kIdLen]; DeviceInput a{"V", 0, true}; char dev[kIdLen]; x.m.createDevice(a, dev);
      ZoneInput z = Env::zin("N", dev); z.description = nullptr; z.icon = nullptr;
      assert(x.m.createZone(z, id) == Status::Ok && !strcmp(x.m.findZone(id)->description, "") && !strcmp(x.m.findZone(id)->icon, ""));
      PASS("optional zone text fields default to empty"); }
    { Env x; x.seed(); const uint32_t r = x.m.revision(); const ZoneConfig* z = x.m.findZone(x.z1);
      ZoneInput u = Env::zin("Ten moi", x.d1); u.description = "khac"; u.icon = "leaf"; u.priority = 5;
      assert(x.m.updateZone(x.z1, u, r) == Status::Ok);
      assert(!strcmp(z->id, "zone_001") && !strcmp(z->name, "Ten moi") && z->priority == 5 && x.m.zoneCount() == 2);
      assert(x.m.updateZone(x.z1, u, r) == Status::RevisionConflict);
      assert(x.m.updateZone("zone_404", u, r + 1) == Status::ZoneNotFound);
      ZoneInput clash = Env::zin("x", x.d2); assert(x.m.updateZone(x.z1, clash, r + 1) == Status::DeviceInUse);
      PASS("rename zone keeps ID; stale revision; binding clash"); }
    { Env x; x.seed(); assert(x.m.startZone(x.z1, 0, 1000) == Status::Ok && x.f.on[0] && !x.f.on[1] && x.e.state() == State::Running);
      assert(x.e.remainingMs(1000) == 10000); // default 10 s
      ZoneInput u = Env::zin("Ten moi", x.d1); u.description = "cosmetic"; u.priority = 2;
      assert(x.m.updateZone(x.z1, u, x.m.revision()) == Status::Ok); assert(x.f.on[0] && x.e.state() == State::Running);
      PASS("cosmetic edit does not stop active zone"); }
    { Env x; x.seed(); x.m.startZone(x.z1, 5, 0); assert(x.f.on[0]);
      ZoneInput u = Env::zin("Sau rieng", x.d1); u.maxSec = 20;
      assert(x.m.updateZone(x.z1, u, x.m.revision()) == Status::Ok); assert(!x.f.on[0] && x.e.state() == State::Idle);
      PASS("critical limit change stops active zone"); }
    { Env x; x.seed(); x.m.startZone(x.z1, 5, 0);
      ZoneInput u = Env::zin("Sau rieng", x.d1); u.enabled = false;
      assert(x.m.updateZone(x.z1, u, x.m.revision()) == Status::Ok); assert(!x.f.on[0]);
      assert(x.m.startZone(x.z1, 5, 10) == Status::ZoneDisabled); assert(x.m.startZone(x.z2, 5, 10) == Status::Ok);
      PASS("disable active zone stops it; disabled zone cannot start"); }
    { Env x; x.seed(); x.m.startZone(x.z1, 5, 0);
      assert(x.m.startZone(x.z2, 5, 1) == Status::Busy && x.f.on[0] && !x.f.on[1]);
      PASS("second zone refused while one is active"); }
    { Env x; x.seed(); x.m.startZone(x.z1, 5, 0); DeviceInput off{"Van 1", 0, false};
      assert(x.m.updateDevice(x.d1, off, x.m.revision()) == Status::Ok); assert(!x.f.on[0]);
      assert(x.m.startZone(x.z1, 5, 10) == Status::DeviceDisabled);
      PASS("disable device stops its zone and blocks start"); }
    { Env x; x.seed(); x.m.startZone(x.z1, 5, 0); DeviceInput mv{"Van 1", 0, true}; // same channel, rename only
      assert(x.m.updateDevice(x.d1, mv, x.m.revision()) == Status::Ok && x.f.on[0]);
      assert(x.m.deleteZone(x.z2, x.m.revision()) == Status::Ok && x.f.on[0]); // other zone deletion leaves active alone
      assert(x.m.deleteZone(x.z1, x.m.revision()) == Status::Ok && !x.f.on[0] && !x.m.findZone(x.z1));
      PASS("delete active zone stops it; unrelated delete does not"); }
    { Env x; x.seed(); x.m.startZone(x.z1, 5, 0);
      DeviceInput mv{"Van 1", 1, true}; assert(x.m.updateDevice(x.d1, mv, x.m.revision()) == Status::ChannelInUse && x.f.on[0]); // rejected: no stop
      assert(x.m.deleteDevice(x.d2, x.m.revision()) == Status::DeviceBound && x.f.on[0]);
      PASS("rejected mutations never stop the active zone"); }
    { Env x; x.seed(); x.m.deleteZone(x.z2, x.m.revision()); x.m.deleteDevice(x.d2, x.m.revision());
      x.m.startZone(x.z1, 5, 0); DeviceInput mv{"Van 1", 1, true}; // move d1 to now-free channel 1
      assert(x.m.updateDevice(x.d1, mv, x.m.revision()) == Status::Ok && !x.f.on[0] && !x.f.on[1]);
      assert(x.m.startZone(x.z1, 5, 100) == Status::Ok && x.f.on[1] && !x.f.on[0]); // runtime lookup follows the new channel
      PASS("re-channeling a device stops old output and routes new starts"); }
    { Env x; x.seed(); x.m.startZone(x.z1, 5, 0); x.st.fail = true; const uint32_t r = x.m.revision();
      ZoneInput u = Env::zin("Sau rieng", x.d1); u.maxSec = 20;
      assert(x.m.updateZone(x.z1, u, r) == Status::StorageError);
      assert(x.m.revision() == r && x.m.findZone(x.z1)->maxSec == 30);   // old config kept
      assert(!x.f.on[0] && x.e.state() == State::Idle);                    // stopped, never auto-resumed
      assert(x.m.deleteZone(x.z1, r) == Status::StorageError && x.m.zoneCount() == 2);
      char id[kIdLen]; assert(x.m.createDevice(DeviceInput{"N", 5, true}, id) == Status::InvalidChannel);
      PASS("storage failure keeps old config, active stays stopped"); }
    { Env x; x.seed(); x.st.saves = 0; const uint32_t r = x.m.revision();
      ZoneInput u = Env::zin("Doi ten", x.d1); assert(x.m.updateZone(x.z1, u, r) == Status::Ok);
      assert(x.st.revSeenDuringSave == r && x.m.revision() == r + 1 && x.st.lastRev == r + 1 && x.st.saves == 1);
      PASS("persist happens before the new revision is published"); }
    { Env x; DeviceInput a{"A", 0, true}; char id[kIdLen];
      assert(x.m.createDevice(a, id) == Status::Ok && !strcmp(id, "dev_001"));
      x.st.fail = true; DeviceInput b{"B", 1, true}; assert(x.m.createDevice(b, id) == Status::StorageError); // burns dev_002
      x.st.fail = false; assert(x.m.createDevice(b, id) == Status::Ok && !strcmp(id, "dev_003"));
      assert(x.m.deleteDevice("dev_003", x.m.revision()) == Status::Ok);
      assert(x.m.createDevice(b, id) == Status::Ok && !strcmp(id, "dev_004"));
      PASS("IDs never reused (after failure or delete)"); }
    { Env x; char id[kIdLen]; for (uint8_t i = 0; i < 2; ++i) assert(x.m.createDevice(DeviceInput{"V", i, true}, id) == Status::Ok);
      assert(x.m.createDevice(DeviceInput{"V", 0, true}, id) == Status::ChannelInUse);
      PASS("only two physical channels exist"); }
    { Env x; x.seed(); // limit tests on zones need more devices than channels: use the allocator/limits directly
      MemoryIdAllocator a; uint32_t n = 0; for (int i = 0; i < 999999; ++i) assert(a.next(IdKind::Zone, n)); assert(n == 999999 && !a.next(IdKind::Zone, n));
      assert(a.next(IdKind::Device, n) && n == 1); PASS("allocator exhaustion is reported, kinds independent"); }
    { Env x; x.seed(); assert(x.m.startZone("zone_404", 1, 0) == Status::ZoneNotFound);
      assert(x.m.startZone(x.z1, 31, 0) == Status::InvalidDuration); // above zone max 30
      assert(x.m.startZone(nullptr, 1, 0) == Status::ZoneNotFound);
      x.e.lock(); assert(x.m.startZone(x.z1, 1, 0) == Status::SystemLocked && !x.f.on[0]);
      PASS("start: not found, over zone max, locked"); }
    { Env x; x.seed(); ZoneInput u = Env::zin("Sau rieng", x.d1); u.defaultSec = 60; u.maxSec = 60; u.dailyLimitSec = 100;
      assert(x.m.updateZone(x.z1, u, x.m.revision()) == Status::Ok);
      assert(x.m.startZone(x.z1, 0, 0) == Status::Ok && x.e.remainingMs(0) == 60000); x.e.tick(60000); assert(!x.f.on[0]);
      PASS("zone at hard cap still bounded by engine deadline"); }
    { Env x; x.seed(); const char* longId = "zone_001zone_001zone_001"; assert(!x.m.findZone(longId) && !x.m.findDevice(longId));
      PASS("over-long ID lookups do not match"); }
    printf("%d passed\n", count);
}
