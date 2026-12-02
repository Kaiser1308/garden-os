#include <Arduino.h>
#include <driver/gpio.h>
#include <string.h>
#include <esp_task_wdt.h>
#include "IrrigationEngine.h"
#include "NvsBlobStore.h"
#include "Storage.h"
#include "Esp32Crypto.h"
#if !defined(GARDEN_LED_PROTOTYPE) || GARDEN_LED_PROTOTYPE != 1
#error This firmware is a bench-only LED prototype. Relay deployment is not supported.
#endif
using namespace garden;
// First-boot config creation + NVS multi-page writes need more than the default 8 KB loop-task stack (found in Velxio:
// the default stack overflowed and crashed inside nvs_set_blob). Large buffers below are also static. Measure the
// real high-water mark on hardware (serial command "stack") before trusting this value.
SET_LOOP_TASK_STACK_SIZE(16 * 1024);
namespace {
constexpr gpio_num_t pins[] = {GPIO_NUM_25, GPIO_NUM_26};
class LedOutput : public Output {
public:
    void begin() {
        for (auto pin : pins) {
            gpio_set_level(pin, 0); // preload latch before output enable
            gpio_set_direction(pin, GPIO_MODE_OUTPUT);
        }
        allOff();
    }
    void allOff() override { for (auto pin : pins) gpio_set_level(pin, 0); }
    void energize(uint8_t zone) override {
        allOff();
        if (zone < 2) gpio_set_level(pins[zone], 1);
    }
};
LedOutput output;
IrrigationEngine engine(output);

// M5c wiring: every start goes ConfigManager/TaskManager -> engine -> LedOutput (the only GPIO writer).
// Bench limits, stated honestly: there is NO physical STOP input and NO RTC, so (a) the STOP input is a constant
// "not asserted" stub, (b) the clock is invalid so schedules never fire, and (c) the daily budget is NOT attached
// (it would deny every start without a trusted day). The hardware task watchdog IS armed: a hung loop resets the
// chip, which boots LOCKED with outputs OFF.
class NoStopInput : public StopInput { public: bool asserted() override { return false; } };
class NullClock : public WallClock { public: bool valid() const override { return false; } LocalTime now() const override { return LocalTime{0, 0, 0}; } };
class TaskWatchdog : public HardwareWatchdog {
public:
    void feed() override {
        if (esp_task_wdt_reset() != ESP_OK && !reported_) { // never silent: a feed that is not accepted means the loop watchdog is not armed
            reported_ = true; Serial.printf("WDT_FEED_FAIL task=%s\n", pcTaskGetName(nullptr));
        }
    }
private:
    bool reported_ = false;
};
constexpr uint32_t kWatchdogSeconds = 5;
NvsBlobStore nvs;
DurableIdAllocator ids(nvs);
DurableConfigStorage cfgStore(nvs);
DurableScheduleStorage schedStore(nvs);
DurableLockStore lockStore(nvs);
ConfigManager cfg(engine, ids, cfgStore);
TaskManager tasks(cfg, engine);
NullClock wallClock;
Scheduler sched(cfg, tasks, wallClock);
NoStopInput stopInput;
TaskWatchdog watchdog;
EventLog events;
SafetySupervisor safety(engine, tasks, lockStore, stopInput, watchdog);
char line[48];
size_t used = 0;
bool overflow = false;
const char* stateName(State s) {
    switch (s) { case State::Idle: return "IDLE"; case State::Running: return "RUNNING"; default: return "LOCKED"; }
}
// Avoid blocking on serial output; status lines may be dropped if the TX buffer is full.
void say(const char* text) {
    const size_t n = strlen(text);
    if (Serial.availableForWrite() >= static_cast<int>(n + 1)) {
        Serial.write(reinterpret_cast<const uint8_t*>(text), n); Serial.write('\n');
    }
}
void status() {
    char msg[90];
    snprintf(msg, sizeof(msg), "%s zone=%c remaining_ms=%lu", stateName(engine.state()),
        engine.activeZone() < 0 ? '-' : static_cast<char>('A' + engine.activeZone()),
        static_cast<unsigned long>(engine.remainingMs(millis())));
    say(msg);
}
const ZoneConfig* zoneForChannel(uint8_t channel) {
    for (size_t i = 0; i < cfg.zoneCount(); ++i) {
        const ZoneConfig* z = cfg.zoneAt(i);
        const DeviceConfig* d = cfg.findDevice(z->deviceId);
        if (d && d->channel == channel) return z;
    }
    return nullptr;
}
void stopAll(uint32_t now) {
    for (size_t i = 0; i < cfg.zoneCount(); ++i) tasks.stopZone(cfg.zoneAt(i)->id, now);
    engine.stop();
}
const char* startResultName(Status s) {
    switch (s) {
        case Status::Ok: return "OK"; case Status::SystemLocked: return "LOCKED";
        case Status::InvalidDuration: return "INVALID_DURATION";
        case Status::DuplicateTask: case Status::Busy: return "BUSY";
        default: return "REJECTED";
    }
}
// ---- crypto (M6b-2): adapters only; not yet used by any network service. All heavy work runs on the core-0 worker; the loop only polls flags.
EspCryptoStack crypto; CryptoCheck chk; CryptoBench bench; bool chkPending = false, benchPending = false;
void pollCrypto() {
    char m[96];
    if (chkPending && chk.done) {
        chkPending = false;
        snprintf(m, sizeof m, "CRYPTO selftest=%s rng_source=%s rng=%s health=%s", chk.selfTest ? "PASS" : "FAIL", chk.rngReady ? "READY" : "NOT_READY", chk.rngOk ? "OK" : "FAIL", chk.rngHealthy ? "OK" : "FAIL");
        say(m);
    }
    if (benchPending && bench.done) {
        benchPending = false;
        snprintf(m, sizeof m, "CRYPTO_BENCH iterations=%u ms=%u result=%s", static_cast<unsigned>(bench.iterations), static_cast<unsigned>(bench.us / 1000), bench.result == CryptoResult::Ok ? "OK" : "FAIL");
        say(m);
    }
}
// First boot only: two bench channels/zones. Returns false on any failure (caller faults).
bool createDefaults() {
    char d[2][kIdLen], z[kIdLen];
    if (cfg.createDevice(DeviceInput{"Bench A", 0, true}, d[0]) != Status::Ok) return false;
    if (cfg.createDevice(DeviceInput{"Bench B", 1, true}, d[1]) != Status::Ok) return false;
    if (cfg.createZone(ZoneInput{"Bench A", "", "", d[0], true, 5, 60, 86400, 3}, z) != Status::Ok) return false;
    return cfg.createZone(ZoneInput{"Bench B", "", "", d[1], true, 5, 60, 86400, 3}, z) == Status::Ok;
}
// Boot sequence: outputs OFF + locked (done by caller), supervisor checks, config load -> restore, schedules.
// Any failure leaves the system faulted (locked); nothing is auto-formatted or auto-repaired.
void bootStack() {
    const uint32_t now = millis();
    cfg.addObserver(&tasks); cfg.addObserver(&sched);
    tasks.setLog(&events); safety.setLog(&events);
    const bool nvsOk = nvs.begin(); // must precede safety.begin(): the persistent fault lock lives in NVS
    safety.begin(now);
    bool ok = nvsOk;
    if (ok) {
        ids.begin();
        static ConfigState c; // static: keep the 8..16 KB loop stack free
        switch (cfgStore.load(c)) {
            case LoadResult::Ok: ok = cfg.restore(c) == Status::Ok; break;
            case LoadResult::Empty: ok = createDefaults(); break;
            default: ok = false; break;
        }
        sched.setStorage(&schedStore);
        static ScheduleState ss;
        const LoadResult sr = schedStore.load(ss);
        if (ok && sr == LoadResult::Ok) ok = sched.restore(ss) == Status::Ok;
        else if (sr == LoadResult::Corrupt) ok = false;
    }
    if (!ok) { safety.raiseFault(FaultReason::BootCheck, now); say("BOOT_FAULT storage_or_config"); }
    char msg[64];
    snprintf(msg, sizeof msg, "CONFIG zones=%u devices=%u rev=%lu", static_cast<unsigned>(cfg.zoneCount()),
        static_cast<unsigned>(cfg.deviceCount()), static_cast<unsigned long>(cfg.revision()));
    say(msg);
}
void command(const char* cmd) {
    if (!strcmp(cmd,"stop")) { stopAll(millis()); say("OK stopped"); return; }
    if (!strcmp(cmd,"lock")) { tasks.emergencyStop(millis()); say("OK locked"); return; }
    if (!strcmp(cmd,"unlock")) {
        const Status s = safety.unlock(millis());
        say(s == Status::Ok ? "OK unlocked (bench)" : s == Status::SafetyFault ? "SAFETY_FAULT" : "STOP_ACTIVE");
        return;
    }
    if (!strcmp(cmd,"clearfault")) { say(safety.clearFault(millis()) == Status::Ok ? "OK fault cleared (still LOCKED)" : "REJECTED"); return; }
    if (!strcmp(cmd,"fault")) { safety.raiseFault(FaultReason::Manual, millis()); say("OK fault raised"); return; } // bench: exercises the durable lock
    if (!strcmp(cmd,"stack")) { char m[40]; snprintf(m, sizeof m, "STACK_FREE_MIN %u", static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr))); say(m); return; }
    if (!strcmp(cmd,"zones")) {
        char msg[64];
        snprintf(msg, sizeof msg, "CONFIG zones=%u devices=%u rev=%lu", static_cast<unsigned>(cfg.zoneCount()),
            static_cast<unsigned>(cfg.deviceCount()), static_cast<unsigned long>(cfg.revision()));
        say(msg); return;
    }
    if (!strcmp(cmd,"crypto")) { if (chkPending || benchPending) say("BUSY"); else if (crypto.startCheck(chk)) { chkPending = true; say("CRYPTO started"); } else say("CRYPTO unavailable"); return; }
    if (!strncmp(cmd,"cryptobench ",12)) {
        const long n = atol(cmd + 12);
        if (n < static_cast<long>(kPbkdf2MinIterations) || n > static_cast<long>(kPbkdf2MaxIterations)) { say("INVALID_ITERATIONS"); return; }
        if (chkPending || benchPending) say("BUSY"); else if (crypto.startBench(bench, static_cast<uint32_t>(n))) { benchPending = true; say("CRYPTO_BENCH started"); } else say("CRYPTO unavailable");
        return;
    }
    if (!strcmp(cmd,"status")) { status(); return; }
    if (!strcmp(cmd,"reboot")) { tasks.emergencyStop(millis()); say("REBOOTING"); Serial.flush(); delay(20); ESP.restart(); return; } // bench/simulation: software reset, outputs OFF first
    if ((cmd[0]=='a' || cmd[0]=='b') && (cmd[1]=='\0' || cmd[1]==' ')) {
        uint32_t secs = 5;
        if (cmd[1]==' ') {
            const char* p = cmd+2; secs = 0;
            if (!*p) { say("INVALID_DURATION"); return; }
            while (*p) {
                if (*p<'0' || *p>'9') { say("INVALID_DURATION"); return; }
                secs = secs*10 + static_cast<uint32_t>(*p++-'0');
                if (secs>IrrigationEngine::kMaxSeconds) { say("INVALID_DURATION"); return; }
            }
        }
        if (secs == 0) { say("INVALID_DURATION"); return; } // explicit 0 is invalid; the queue would treat 0 as "zone default"
        // Bench policy (no queue on the serial path): refuse while anything runs or waits, like the old engine did.
        if (engine.state() == State::Locked) { say("LOCKED"); return; }
        if (tasks.running() || tasks.queuedCount()) { say("BUSY"); return; }
        const ZoneConfig* z = zoneForChannel(cmd[0]=='a' ? 0 : 1);
        if (!z) { say("ZONE_NOT_FOUND"); return; }
        uint32_t taskId;
        say(startResultName(tasks.enqueue(z->id, secs, TaskSource::Manual, millis(), taskId))); return;
    }
    say("Commands: unlock | a 5 | b 5 | stop | lock | status | zones | fault | clearfault | reboot | !");
}
void pollSerial() {
    // Bound work per iteration. '!' locks immediately when received, even mid-line.
    for (unsigned i=0; i<32 && Serial.available(); ++i) {
        const char c = static_cast<char>(Serial.read());
        if (c=='!') { tasks.emergencyStop(millis()); used=0; overflow=true; say("LOCKED"); continue; }
        if (c=='\r' || c=='\n') {
            if (!overflow && used) { line[used]='\0'; command(line); }
            if (overflow) say("Line discarded");
            used=0; overflow=false; continue;
        }
        if (overflow) continue;
        if (c < 32 || c > 126 || used>=sizeof(line)-1) { overflow=true; continue; }
        line[used++]=c;
    }
}
}
void setup() {
    output.begin(); engine.begin();
    Serial.begin(115200);
    say("GARDEN_OS_BOOT state=LOCKED outputs=OFF"); // simulation scenarios key on this line
    const esp_task_wdt_config_t wcfg = {kWatchdogSeconds * 1000u, 0, true}; // timeout_ms, idle_core_mask, panic -> reset -> boots LOCKED
    if (esp_task_wdt_init(&wcfg) == ESP_ERR_INVALID_STATE) esp_task_wdt_reconfigure(&wcfg); // Arduino core may have armed it already
    const esp_err_t addRc = esp_task_wdt_add(nullptr);
    { char m[64]; snprintf(m, sizeof m, "WDT add=%d subscribed=%d", static_cast<int>(addRc), esp_task_wdt_status(nullptr) == ESP_OK ? 1 : 0); say(m); }
    bootStack();
    say(crypto.begin() ? "CRYPTO init=OK" : "CRYPTO init=FAIL"); // adapters only; failure just leaves crypto (and later auth) unavailable
}
void loop() {
    safety.poll(millis());   // stall detection + watchdog feed
    tasks.tick(millis());    // ticks the engine, completes/expires/dispatches
    sched.poll(millis());    // never fires without a valid clock
    pollSerial();
    pollCrypto();
    tasks.tick(millis());
}
