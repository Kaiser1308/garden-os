#include <Arduino.h>
#include <driver/gpio.h>
#include <driver/uart.h>
#include <string.h>
#include <esp_task_wdt.h>
#include "IrrigationEngine.h"
#include "NvsBlobStore.h"
#include "Storage.h"
#include "Esp32Crypto.h"
#include "Esp32Net.h"
#include "Esp32Rtc.h"
#include "Provision.h"
#include "StopCutoff.h"
#include "SerialInbox.h"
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
            gpio_set_direction(pin, GPIO_MODE_INPUT_OUTPUT); // input buffer on so gpio_get_level() reads the pad
        }
        allOff();
    }
    void allOff() override { for (auto pin : pins) gpio_set_level(pin, 0); }
    // Reads the pad level of each pin (not valve position or flow): active if any pin reads high.
    bool allInactive() const override { for (auto pin : pins) if (gpio_get_level(pin) != 0) return false; return true; }
    void energize(uint8_t zone) override {
        allOff();
        if (zone < 2) gpio_set_level(pins[zone], 1);
    }
};
LedOutput leds;

// M5c wiring: every start goes ConfigManager/TaskManager -> engine -> LedOutput (the only GPIO writer).
// Physical STOP: GPIO34 (input-only, no internal pull) with an external 10k pull-down and a normally-closed contact to
// 3V3. Healthy = HIGH; LOW (pressed, wire break, lost supply) asserts STOP immediately; release needs 50 ms of HIGH and
// STOP never auto-resumes (release -> rearm -> unlock). The clock is a DS3231 set over USB; without a valid time schedules
// never fire and every start is refused, except manual starts after "bench on" (LED bench only, lost at reboot: remove it
// together with the LED-only guard). The hardware task watchdog IS armed: a hung loop resets the chip, which boots LOCKED with outputs OFF.
class GpioStopSampler : public StopSampler { public: bool healthy() override { return gpio_get_level(GPIO_NUM_34) == 1; } };
class PinMutex {
public:
    void lock() { portENTER_CRITICAL(&mux_); }
    void unlock() { portEXIT_CRITICAL(&mux_); }
private:
    portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
};
GpioStopSampler stopSampler;
// UART0 on esp32dev. Bypass the Arduino TX mutex on the safety path.
class ConsoleRx final : public SerialRx {
    size_t available() override {
        size_t n = 0;
        return uart_get_buffered_data_len(UART_NUM_0, &n) == ESP_OK ? n : SIZE_MAX;
    }
    int readByte() override {
        uint8_t c;
        return uart_read_bytes(UART_NUM_0, &c, 1, 0) == 1 ? c : -1;
    }
} consoleRx;
StopCutoff<PinMutex> output(leds, stopSampler, []() -> uint32_t { return millis(); }, &consoleRx);
IrrigationEngine engine(output);

void monitorStop(void*) {
    for (;;) {
        output.monitor();
        vTaskDelay(1);
    }
}

uint32_t nowMs() { return millis(); }
class TaskWatchdog : public HardwareWatchdog {
public:
    void setArmed(bool a) { armed_ = a; }
    bool armed() override { return armed_; }
    bool feed() override {
        if (esp_task_wdt_reset() == ESP_OK) return true;
        if (!reported_) { // never silent: a feed that is not accepted means the loop watchdog is not armed
            reported_ = true; Serial.printf("WDT_FEED_FAIL task=%s\n", pcTaskGetName(nullptr));
        }
        return false; // supervisor fails closed
    }
private:
    bool reported_ = false, armed_ = false;
};
constexpr uint32_t kWatchdogSeconds = 5;
NvsBlobStore nvs;
DurableIdAllocator ids(nvs);
DurableConfigStorage cfgStore(nvs);
DurableScheduleStorage schedStore(nvs);
DurableLockStore lockStore(nvs);
DurableBudgetStore budgetStore(nvs);
DailyBudget budget(budgetStore); // no cap over all zones yet: set one from measured consumption before any water trial
ConfigManager cfg(engine, ids, cfgStore);
TaskManager tasks(cfg, engine);
Ds3231 rtc;
RtcClock wallClock(rtc, nowMs);
Scheduler sched(cfg, tasks, wallClock);
DebouncedStop stopInput(output, nowMs);
TaskWatchdog watchdog;
EventLog events;
SafetySupervisor safety(engine, tasks, lockStore, stopInput, watchdog, &budget);
SerialInbox inbox(output);
void readSerial(void*) {
    for (;;) {
        for (unsigned i = 0; i < 32; ++i)
            if (!consoleRx.pump(output, inbox)) break;
        vTaskDelay(1);
    }
}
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
    char msg[128];
    snprintf(msg, sizeof(msg), "%s zone=%c remaining_ms=%lu stop=%d latched=%d bench=%d", stateName(engine.state()),
        engine.activeZone() < 0 ? '-' : static_cast<char>('A' + engine.activeZone()),
        static_cast<unsigned long>(engine.remainingMs(millis())), safety.stopActive() ? 1 : 0, safety.stopLatched() ? 1 : 0, tasks.benchBypass() ? 1 : 0);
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
const char* startResultName(Status s) {
    switch (s) {
        case Status::Ok: return "OK"; case Status::SystemLocked: return "LOCKED";
        case Status::InvalidDuration: return "INVALID_DURATION";
        case Status::DuplicateTask: case Status::Busy: return "BUSY";
        case Status::ClockInvalid: case Status::MidnightGuard: return "CLOCK_INVALID";
        case Status::DailyLimitExceeded: return "DAILY_LIMIT";
        default: return "REJECTED";
    }
}
const char* clockStateName(ClockState s) {
    switch (s) {
        case ClockState::Ok: return "ok"; case ClockState::NoDevice: return "no_device"; case ClockState::Stopped: return "stopped";
        case ClockState::OutOfRange: return "out_of_range"; case ClockState::Disagrees: return "disagrees"; case ClockState::DayMismatch: return "day_mismatch";
        case ClockState::Stale: return "stale"; default: return "not_saved";
    }
}
// ---- crypto (M6b-2): adapters only; not yet used by any network service. All heavy work runs on the core-0 worker; the loop only polls flags.
EspCryptoStack crypto;
// ---- M6c: shared firmware lock + API + provisioning. The loop holds fwLock for each pass; the network task and the crypto worker take it per request.
FreeRtosMutex fwLock;
NvsBlobStore wifiNvs("gwifi");                 // dedicated NVS namespace for Wi-Fi settings
DurableWifiStore wifiStore(wifiNvs);
DurableAuthStore authStore(nvs);
AuthService auth(crypto.hasher(), crypto.random());
ApiService api(cfg, tasks, safety, events, auth, crypto.random());
class BoardPort : public SystemPort {
public:
    bool clockValid() override { return wallClock.valid(); }
    void localTime(char (&out)[20]) override { formatLocalTime(wallClock.utc(), out); }
    Status setLocalTime(const char* s) override {
        int64_t utc;
        if (!parseLocalTime(s, utc)) return Status::InvalidPayload;
        return budget.faulted() ? Status::StorageError : setClock(wallClock, budget, sched, utc);
    }
    uint32_t freeHeap() override { return ESP.getFreeHeap(); }
} boardPort;
ApiGateway gateway(api, auth, crypto.hasher(), fwLock, &output, nowMs);
EspNetServer net;
WifiStaging wifiStage;
bool wifiOk = false;
struct UserJob {
    char name[kUserNameMax + 1]; char pass[kPasswordMax + 1]; Role role; std::atomic<bool> done{false}; Status st;
    void reset() { memset(name, 0, sizeof name); memset(pass, 0, sizeof pass); role = Role::None; st = Status::StorageError; done.store(false, std::memory_order_relaxed); }
} ujob;
bool userPending = false;
void userJobFn(void*) { // runs on the crypto worker: hash without holding the firmware lock
    ujob.st = provisionUser(auth, crypto.directHasher(), fwLock, ujob.name, ujob.pass, ujob.role);
    memset(ujob.pass, 0, sizeof ujob.pass);
    ujob.done.store(true, std::memory_order_release);
}
CryptoCheck chk; CryptoBench bench; bool chkPending = false, benchPending = false;
void pollCrypto() {
    char m[96];
    if (userPending && ujob.done.load(std::memory_order_acquire)) {
        userPending = false;
        say(ujob.st == Status::Ok ? "OK user added" : ujob.st == Status::Busy ? "USER_ADD_FAILED BUSY" : ujob.st == Status::LimitReached ? "USER_ADD_FAILED LIMIT" : ujob.st == Status::InvalidPayload ? "USER_ADD_FAILED INVALID" : "USER_ADD_FAILED STORAGE");
    }
    if (chkPending && chk.done.load(std::memory_order_acquire)) {
        chkPending = false;
        snprintf(m, sizeof m, "CRYPTO selftest=%s rng_source=%s rng=%s health=%s", chk.selfTest ? "PASS" : "FAIL", chk.rngReady ? "READY" : "NOT_READY", chk.rngOk ? "OK" : "FAIL", chk.rngHealthy ? "OK" : "FAIL");
        say(m);
    }
    if (benchPending && bench.done.load(std::memory_order_acquire)) {
        benchPending = false;
        snprintf(m, sizeof m, "CRYPTO_BENCH iterations=%u ms=%u result=%s", static_cast<unsigned>(bench.iterations), static_cast<unsigned>(bench.us / 1000), bench.result == CryptoResult::Ok ? "OK" : "FAIL");
        say(m);
    }
}
// First boot only: two bench channels/zones, 600 s a day each (bench value; set a real limit per zone before using water). Returns false on any failure (caller faults).
bool createDefaults() {
    char d[2][kIdLen], z[kIdLen];
    if (cfg.createDevice(DeviceInput{"Bench A", 0, true}, d[0]) != Status::Ok) return false;
    if (cfg.createDevice(DeviceInput{"Bench B", 1, true}, d[1]) != Status::Ok) return false;
    if (cfg.createZone(ZoneInput{"Bench A", "", "", d[0], true, 5, 60, 600, 3}, z) != Status::Ok) return false;
    return cfg.createZone(ZoneInput{"Bench B", "", "", d[1], true, 5, 60, 600, 3}, z) == Status::Ok;
}
// Boot sequence: outputs OFF + locked (done by caller), supervisor checks, config load -> restore, schedules.
// Any failure leaves the system faulted (locked); nothing is auto-formatted or auto-repaired.
void bootStack() {
    const uint32_t now = millis();
    cfg.addObserver(&tasks); cfg.addObserver(&sched);
    tasks.setLog(&events); safety.setLog(&events);
    const bool nvsOk = nvs.begin(); // must precede safety.begin(): the persistent fault lock lives in NVS
    budget.begin();                // must precede safety.begin() too: that is where a damaged budget record becomes a fault
    tasks.setBudget(&budget, &wallClock);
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
        uint32_t day = 0; const bool marked = sched.markerDay(day);
        if (budget.dayKnown() && (!marked || budget.watermarkDay() > day)) day = budget.watermarkDay();
        if (marked || budget.dayKnown()) wallClock.setKnownDay(day);
    }
    if (!ok) { safety.raiseFault(FaultReason::BootCheck, now); say("BOOT_FAULT storage_or_config"); }
    char msg[64];
    snprintf(msg, sizeof msg, "CONFIG zones=%u devices=%u rev=%lu", static_cast<unsigned>(cfg.zoneCount()),
        static_cast<unsigned>(cfg.deviceCount()), static_cast<unsigned long>(cfg.revision()));
    say(msg);
}
void command(const SerialInbox::Message& message) {
    const char* cmd = message.text;
    safety.enforceStop(millis()); // physical STOP before any command: a command that ticks the queue must not dispatch a queued zone
    // Revalidate after dequeue and physical sampling under the firmware lock.
    // Later trips inhibit GPIO independently until STOP cleanup owns this lock.
    if (message.stale || !inbox.current(message)) { say("STOP_ACTIVE stale"); return; }
    if (!strcmp(cmd,"lock")) { tasks.emergencyStop(millis()); say("OK locked"); return; }
    if (!strcmp(cmd,"unlock")) {
        const Status s = safety.unlock(millis());
        say(s == Status::Ok ? "OK unlocked (bench)" : s == Status::SafetyFault ? "SAFETY_FAULT" : s == Status::OutputActive ? "OUTPUT_ACTIVE" : "STOP_ACTIVE");
        return;
    }
    if (!strcmp(cmd,"rearm")) {
        const Status s = safety.rearm(millis());
        say(s == Status::Ok ? "OK rearmed (still LOCKED)" : s == Status::StopActive ? "STOP_ACTIVE" : s == Status::OutputActive ? "OUTPUT_ACTIVE" : "REJECTED");
        return;
    }
    if (!strcmp(cmd,"clearfault")) {
        const Status s = safety.clearFault(millis());
        say(s == Status::Ok ? "OK fault cleared (still LOCKED)" : s == Status::StopActive ? "STOP_ACTIVE" : s == Status::OutputActive ? "OUTPUT_ACTIVE"
            : s == Status::SafetyFault ? "SAFETY_FAULT" : s == Status::StorageError ? "STORAGE_ERROR" : "REJECTED");
        return;
    }
    if (!strcmp(cmd,"fault")) { safety.raiseFault(FaultReason::Manual, millis()); say("OK fault raised"); return; } // bench: exercises the durable lock
    if (!strcmp(cmd,"stack")) { char m[40]; snprintf(m, sizeof m, "STACK_FREE_MIN %u", static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr))); say(m); return; }
    if (!strcmp(cmd,"zones")) {
        char msg[64];
        snprintf(msg, sizeof msg, "CONFIG zones=%u devices=%u rev=%lu", static_cast<unsigned>(cfg.zoneCount()),
            static_cast<unsigned>(cfg.deviceCount()), static_cast<unsigned long>(cfg.revision()));
        say(msg); return;
    }
    if (!strcmp(cmd,"time")) {
        char t[20], m[80]; formatLocalTime(wallClock.utc(), t);
        snprintf(m, sizeof m, "TIME %s valid=%d state=%s", t, wallClock.valid() ? 1 : 0, clockStateName(wallClock.state()));
        say(m); return;
    }
    if (!strncmp(cmd,"time ",5) || !strncmp(cmd,"bench ",6) || !strcmp(cmd,"budget_recover")) {
        if (engine.state() != State::Locked) { say("REJECTED not locked"); return; }
        if (!strcmp(cmd,"bench on") || !strcmp(cmd,"bench off")) { tasks.setBenchBypass(cmd[7] == 'n'); say(tasks.benchBypass() ? "BENCH on" : "BENCH off"); return; }
        if (!strcmp(cmd,"budget_recover")) {
            if (!budget.faulted()) { say("REJECTED not faulted"); return; }
            say(budget.recoverFromFault() ? "OK budget recovered (today's usage forgotten)" : "STORAGE_ERROR"); return;
        }
        int64_t utc;
        if (cmd[0] != 't' || !parseLocalTime(cmd + 5, utc)) { say("INVALID"); return; }
        if (budget.faulted()) { say("BUDGET_FAULT"); return; }
        const Status s = setClock(wallClock, budget, sched, utc);
        say(s == Status::Ok ? "OK time set" : s == Status::StorageError ? "STORAGE_ERROR" : "RTC_ERROR"); return;
    }
    // ---- provisioning (USB serial only, only while LOCKED). Secrets are never echoed, logged or kept after use.
    if (!strncmp(cmd,"wifi_",5) || !strncmp(cmd,"user_add ",9)) {
        if (engine.state() != State::Locked) { say("REJECTED not locked"); return; }
        if (!strncmp(cmd,"wifi_ssid ",10)) { say(wifiStage.setSsid(cmd + 10) == Status::Ok ? "OK ssid staged" : "INVALID"); return; }
        if (!strncmp(cmd,"wifi_pass ",10)) { say(wifiStage.setPass(cmd + 10) == Status::Ok ? "OK pass staged" : "INVALID"); return; }
        if (!strcmp(cmd,"wifi_save")) { const Status s = wifiStage.commit(wifiStore); say(s == Status::Ok ? "OK wifi saved (reboot to apply)" : s == Status::InvalidPayload ? "INVALID need ssid and pass" : "STORAGE_ERROR"); return; }
        if (!strcmp(cmd,"wifi_clear")) { wifiStage.wipe(); say("OK staging cleared"); return; }
        if (!strncmp(cmd,"user_add ",9)) {
            const char* p = cmd + 9; const char* sp = strchr(p, ' ');
            const char* sp2 = sp ? strchr(sp + 1, ' ') : nullptr;
            if (!sp || !sp2 || sp - p > static_cast<long>(kUserNameMax)) { say("INVALID usage: user_add <name> <admin|operator> <password>"); return; }
            const size_t rl = static_cast<size_t>(sp2 - (sp + 1));
            const Role role = (rl == 5 && !strncmp(sp + 1, "admin", 5)) ? Role::Admin : (rl == 8 && !strncmp(sp + 1, "operator", 8)) ? Role::Operator : Role::None;
            const char* pw = sp2 + 1;
            if (role == Role::None || strlen(pw) > kPasswordMax) { say("INVALID"); return; }
            if (!crypto.beginOk()) { say("CRYPTO unavailable"); return; }
            if (userPending) { say("BUSY"); return; }
            ujob.reset();
            memcpy(ujob.name, p, static_cast<size_t>(sp - p)); strcpy(ujob.pass, pw); ujob.role = role;
            if (!crypto.startWorker(userJobFn, nullptr)) { ujob.reset(); say("BUSY"); return; }
            userPending = true; say("USER_ADD started"); return;
        }
        say("INVALID"); return;
    }
    if (!strcmp(cmd,"net")) {
        const NetState ns = net.state();
        const uint32_t ip = net.ip();
        char nm[128]; snprintf(nm, sizeof nm, "NET provisioned=%d wifi=%d users=%u state=%s served=%u ip=%u.%u.%u.%u", provisioned(wifiOk, auth.userCount(), crypto.beginOk()) ? 1 : 0, wifiOk ? 1 : 0, static_cast<unsigned>(auth.userCount()),
            ns == NetState::Off ? "off" : ns == NetState::Connecting ? "connecting" : ns == NetState::Listening ? "listening" : "failed", static_cast<unsigned>(net.served()),
            static_cast<unsigned>(ip & 255), static_cast<unsigned>(ip >> 8 & 255), static_cast<unsigned>(ip >> 16 & 255), static_cast<unsigned>(ip >> 24));
        say(nm); return;
    }
    if (!strcmp(cmd,"crypto")) { if (!crypto.beginOk()) say("CRYPTO unavailable"); else if (chkPending || benchPending || userPending || !crypto.startCheck(chk)) say("BUSY"); else { chkPending = true; say("CRYPTO started"); } return; }
    if (!strncmp(cmd,"cryptobench ",12)) {
        const long n = atol(cmd + 12);
        if (n < static_cast<long>(kPbkdf2MinIterations) || n > static_cast<long>(kPbkdf2MaxIterations)) { say("INVALID_ITERATIONS"); return; }
        if (!crypto.beginOk()) say("CRYPTO unavailable"); else if (chkPending || benchPending || userPending || !crypto.startBench(bench, static_cast<uint32_t>(n))) say("BUSY"); else { benchPending = true; say("CRYPTO_BENCH started"); }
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
        if (safety.stopActive()) { say("STOP_ACTIVE"); return; }
        if (engine.state() == State::Locked) { say("LOCKED"); return; }
        if (tasks.running() || tasks.queuedCount()) { say("BUSY"); return; }
        const ZoneConfig* z = zoneForChannel(cmd[0]=='a' ? 0 : 1);
        if (!z) { say("ZONE_NOT_FOUND"); return; }
        uint32_t taskId;
        say(startResultName(tasks.enqueue(z->id, secs, TaskSource::Manual, millis(), taskId))); return;
    }
    say("Commands: unlock | a 5 | b 5 | stop | lock | status | zones | fault | clearfault | rearm | time | bench on | reboot | !");
}
void pollSerial() {
    SerialInbox::Message m;
    if (!inbox.take(m)) return;
    if (m.stop) {
        if (m.emergency) tasks.emergencyStop(millis());
        else tasks.stopAll(millis());
        output.release();
        say(m.emergency ? "LOCKED" : "OK stopped");
    } else if (m.discarded) say("Line discarded");
    else command(m);
    memset(m.text, 0, sizeof m.text);
}

}
void setup() {
    const bool inputOk = gpio_set_direction(GPIO_NUM_34, GPIO_MODE_INPUT) == ESP_OK; // input-only pad, external pull-down; configured before safety.begin(): the first sample decides the initial STOP state
    leds.begin(); engine.begin();
    Serial.setTxBufferSize(512); // enough headroom for boot diagnostics so say() stays non-blocking without dropping WDT line
    Serial.begin(115200);
    say("GARDEN_OS_BOOT state=LOCKED outputs=OFF"); // simulation scenarios key on this line
    const esp_task_wdt_config_t wcfg = {kWatchdogSeconds * 1000u, 0, true}; // timeout_ms, idle_core_mask, panic -> reset -> boots LOCKED
    const esp_err_t initRc = esp_task_wdt_init(&wcfg);
    esp_err_t reconfRc = ESP_OK;
    if (initRc == ESP_ERR_INVALID_STATE) reconfRc = esp_task_wdt_reconfigure(&wcfg); // Arduino core may have armed it already
    const esp_err_t addRc = esp_task_wdt_add(nullptr);
    const bool subscribed = esp_task_wdt_status(nullptr) == ESP_OK;
    // The Arduino core may already have subscribed loopTask to the TWDT; esp_task_wdt_add() then returns ESP_ERR_INVALID_ARG
    // while status() is ESP_OK. That is a healthy, protected task, so accept it; any other add failure is not armed.
    const bool initOk = initRc == ESP_OK || (initRc == ESP_ERR_INVALID_STATE && reconfRc == ESP_OK);
    const bool wdtArmed = initOk && subscribed && (addRc == ESP_OK || addRc == ESP_ERR_INVALID_ARG);
    watchdog.setArmed(wdtArmed); // known before safety.begin(): an unarmed watchdog faults the supervisor (locked, outputs OFF)
    { char m[96]; snprintf(m, sizeof m, "WDT init=%d reconf=%d add=%d subscribed=%d armed=%d", static_cast<int>(initRc), static_cast<int>(reconfRc), static_cast<int>(addRc), subscribed ? 1 : 0, wdtArmed ? 1 : 0); say(m); }
    bootStack();
    if (!inputOk || xTaskCreate(monitorStop, "stop", 3072, nullptr, 4, nullptr) != pdPASS ||
        xTaskCreate(readSerial, "usb", 3072, nullptr, 3, nullptr) != pdPASS) {
        safety.raiseFault(FaultReason::BootCheck, millis());
        say("BOOT_FAULT stop");
    }
    const bool lockOk = fwLock.begin(); // before any task that uses fwLock starts
    if (!lockOk) { safety.raiseFault(FaultReason::BootCheck, millis()); say("BOOT_FAULT lock"); }
    const bool cryptoOk = lockOk && crypto.begin();
    say(cryptoOk ? "CRYPTO init=OK" : "CRYPTO init=FAIL"); // failure leaves crypto, auth and the network unavailable; irrigation is unaffected
    crypto.setLock(&fwLock);
    api.attach(sched, boardPort);
    if (cryptoOk) api.begin();
    auth.setStore(&authStore);
    static AuthState as;
    const LoadResult ar = authStore.load(as);
    if (ar == LoadResult::Ok) { if (auth.restore(as) != Status::Ok) say("AUTH_STORE_INVALID"); }
    else if (ar != LoadResult::Empty) say("AUTH_STORE_CORRUPT"); // accounts unavailable => network stays off
    memset(&as, 0, sizeof as);
    static WifiConfig wc;
    wifiOk = wifiNvs.begin() && wifiStore.load(wc) == LoadResult::Ok;
    if (provisioned(wifiOk, auth.userCount(), cryptoOk) && net.begin(wc, gateway, crypto.entropy())) say("NET starting (station, HTTP :80, trusted LAN only)");
    else say("NET off (not provisioned)");
    memset(&wc, 0, sizeof wc);
}
void loop() {
    fwLock.lock();           // shared with HTTP and crypto, never taken by monitorStop
    safety.poll(millis());   // stall detection + watchdog feed
    pollSerial();
    wallClock.poll(engine.state() == State::Running); // at most two 20 ms reads, once a minute, never while watering
    tasks.tick(millis());    // ticks the engine, completes/expires/dispatches
    if (!safety.stopActive()) sched.poll(millis()); // never fires without a valid clock, nor while STOP is asserted/latched
    pollCrypto();
    safety.enforceStop(millis()); // STOP pressed during serial/crypto handling is enforced before the final tick
    tasks.tick(millis());
    fwLock.unlock();
    delay(1); // without a gap this loop retakes the lock before the network task on the other core can get it
}
