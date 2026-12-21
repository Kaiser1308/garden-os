#include <future>
#include <sys/socket.h>
#include <unistd.h>
#include "Gateway.h"
#include "SerialInbox.h"
#include "StopCutoff.h"
#include <functional>
#include "Provision.h"
#include "Http.h"
#include <cassert>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
using namespace garden;
static int count = 0;
#define PASS(name) do { ++count; printf("PASS %s\n", name); } while (0)

struct Fake : Output { int edges = 0; bool on[2] = {false, false}; void allOff() override { on[0] = on[1] = false; } bool allInactive() const override { return !on[0] && !on[1]; } void energize(uint8_t z) override { on[0] = on[1] = false; on[z] = true; ++edges; } };
struct Store : ConfigStorage { bool save(const ConfigState&) override { return true; } };
struct LStore : LockStore { bool locked = false, has = false; LoadResult load(bool& l) override { if (!has) return LoadResult::Empty; l = locked; return LoadResult::Ok; } bool save(bool l) override { locked = l; has = true; return true; } };
struct Pin : StopSampler { bool high = true; bool healthy() override { return high; } };
static uint32_t clockMs;
static uint64_t sessionMs;
struct Wdt : HardwareWatchdog { bool armed() override { return true; } bool feed() override { return true; } };
struct MemBlob : BlobStore { std::function<void()> onWrite; std::map<std::string, std::vector<uint8_t>> m; bool failWrite = false; bool failRead = false;
    ReadResult read(const char* k, uint8_t* b, size_t cap, size_t& len) override { auto it = m.find(k); if (it == m.end()) return ReadResult::NotFound; if (failRead || it->second.size() > cap) return ReadResult::Error; memcpy(b, it->second.data(), it->second.size()); len = it->second.size(); return ReadResult::Ok; }
    bool write(const char* k, const uint8_t* b, size_t n) override { if (onWrite) onWrite(); if (failWrite) return false; m[k].assign(b, b + n); return true; } };
struct Rng : RandomSource { std::function<void()> onFill; uint32_t x = 99; bool fill(uint8_t* o, size_t n) override { if (onFill) onFill(); for (size_t i = 0; i < n; ++i) { x = x * 1103515245u + 12345u; o[i] = (uint8_t)(x >> 16); } return true; } };

// Lock that records ownership: the hasher asserts it is NOT held (the whole point of the two-phase design).
struct TLock : Lockable { std::function<void()> beforeLock; int depth = 0, locks = 0, maxDepth = 0; void lock() override { if (beforeLock) beforeLock(); assert(depth == 0); ++depth; ++locks; maxDepth = depth; } void unlock() override { assert(depth == 1); --depth; } };
struct Hash : PasswordHasher { std::function<void()> duringHash; TLock* l = nullptr; CryptoResult mode = CryptoResult::Ok; int calls = 0;
    CryptoResult hash(const uint8_t salt[16], uint32_t it, const char* pw, uint8_t out[32]) override { ++calls; assert(!l || l->depth == 0); if (duringHash) duringHash(); if (mode != CryptoResult::Ok) return mode;
        uint32_t h = 2166136261u ^ it; for (int i = 0; i < 16; ++i) h = (h ^ salt[i]) * 16777619u; for (const char* p = pw; *p; ++p) h = (h ^ (uint8_t)*p) * 16777619u;
        for (int i = 0; i < 32; ++i) { h = h * 1664525u + 1013904223u; out[i] = (uint8_t)(h >> 24); } return CryptoResult::Ok; } };

struct FakeRx : SerialRx {
    using SerialRx::SerialRx;
    std::string data, stash;
    bool error = false;
    int readBytes(char* bytes, int capacity) override {
        if (error) return -1;
        int n = 0;
        while (n < capacity) {
            if (data.empty()) data.swap(stash); // IDF exposes stash on read
            if (data.empty()) break;
            bytes[n++] = data.front();
            data.erase(0, 1);
        }
        return n;
    }
};

struct Env {
    Fake f; Pin pin; StopCutoff<std::mutex> cutoff{f, pin, [] { return clockMs; }};
    DebouncedStop stop{cutoff, [] { return clockMs; }};
    IrrigationEngine e{cutoff}; MemoryIdAllocator ids; Store st; ConfigManager m{e, ids, st}; TaskManager q{m, e}; LStore ls; Wdt wdt;
    SafetySupervisor sup{e, q, ls, stop, wdt}; EventLog log; Hash hh; Rng rng; AuthService auth{hh, rng, 2000}; ApiService api{m, q, sup, log, auth, rng};
    TLock lk; ApiGateway gw; HttpExchange ex{gw}; MemBlob blob; DurableAuthStore as{blob};
    explicit Env(uint32_t (*clock)() = nullptr) : gw(api, auth, hh, lk, &cutoff, clock) { hh.l = &lk; m.addObserver(&q); sup.begin(0); assert(sup.rearm(0) == Status::Ok); api.begin(); auth.setStore(&as); }
    int call(const std::string& method, const std::string& path, const std::string& body, const char* tok, ApiResponse& r, uint32_t now = 1000) {
        ApiRequest rq{method.c_str(), path.c_str(), nullptr, body.empty() ? nullptr : body.c_str(), body.size(), tok}; gw.handle(rq, now, r); return r.status; }
};
static std::string loginBody(const char* u, const char* p) { return std::string("{\"username\":\"") + u + "\",\"password\":\"" + p + "\"}"; }

// Pause inside the real gateway critical section, with no scheduler timing
// assumptions. The loop cannot poll until this callback returns.
static void stopDuringDispatch(bool storage) {
    Env x;
    clockMs = 1000;
    assert(x.sup.unlock(clockMs) == Status::Ok);
    assert(x.e.start(0, 30, clockMs) == Result::Ok);
    bool visited = false;
    auto pause = [&] {
        if (visited) return;
        visited = true;
        assert(x.lk.depth == 1 && x.f.on[0]);
        x.pin.high = false;
        x.cutoff.monitor();
        assert(x.f.allInactive() && x.e.state() == State::Running);
        x.pin.high = true;
        assert(!x.cutoff.startTimed(1, clockMs, 1000)); // stale start after release, before supervisor runs
        assert(x.f.allInactive());
    };
    if (storage) x.blob.onWrite = pause;
    assert(provisionUser(x.auth, x.hh, x.lk, "admin", "correct-horse", Role::Admin) == Status::Ok);
    if (!storage) {
        x.rng.onFill = pause;
        ApiResponse r;
        assert(x.call("POST", "/api/v1/auth/login", loginBody("admin", "correct-horse"), nullptr, r) == 200);
    }
    assert(visited && !x.lk.depth);
    x.sup.enforceStop(clockMs);
    assert(x.e.state() == State::Locked && x.sup.rearm(clockMs) == Status::StopActive);
    clockMs += kStopReleaseMs;
    assert(x.sup.clearFault(clockMs) == Status::Ok);
    assert(x.sup.unlock(clockMs) == Status::StopActive);
    assert(x.sup.rearm(clockMs) == Status::Ok && x.e.state() == State::Locked);
    assert(x.sup.unlock(clockMs) == Status::Ok && x.f.allInactive());
    PASS(storage ? "STOP during locked blob write" : "STOP during locked HTTP login");
}

static void queuePair(Env& x) {
    char device[kIdLen], zone[kIdLen];
    uint32_t id;
    assert(x.sup.unlock(clockMs) == Status::Ok);
    for (uint8_t i = 0; i < 2; ++i) {
        assert(x.m.createDevice(DeviceInput{i ? "V2" : "V1", i, true}, device) == Status::Ok);
        assert(x.m.createZone(ZoneInput{i ? "B" : "A", "", "", device, true, 1, 30, 120, 3}, zone) == Status::Ok);
        assert(x.q.enqueue(zone, 1, TaskSource::Manual, clockMs, id) == Status::Ok);
    }
    assert(x.f.on[0] && x.q.queuedCount() == 1);
}

static void stalledWrite(bool usb) {
    Env x;
    SerialInbox inbox(x.cutoff);
    clockMs = 0xffffff00u;
    queuePair(x);
    bool seen = false;
    x.blob.onWrite = [&] {
        if (seen) return;
        seen = true;
        assert(x.lk.depth == 1);
        clockMs += 999;
        x.cutoff.monitor();
        assert(x.f.on[0]);
        if (usb) {
            for (char c : std::string("unlock\na 2\nb 3\na 1\na 1\nstop\nstop\n")) inbox.feed(c);
            assert(x.f.allInactive());
        }
        ++clockMs;
        x.cutoff.monitor();
        assert(x.f.allInactive() && x.e.state() == State::Running);
    };
    assert(provisionUser(x.auth, x.hh, x.lk, "admin", "correct-horse", Role::Admin) == Status::Ok);
    assert(seen);
    x.q.tick(clockMs);
    if (usb) {
        SerialInbox::Message m;
        assert(inbox.take(m) && m.stop && !m.emergency);
        x.q.stopAll(clockMs);
        x.cutoff.release();
        assert(!x.q.running() && !x.q.queuedCount() && x.f.edges == 1);
        assert(x.e.start(1, 1, clockMs) == Result::Ok);
        inbox.feed('!');
        assert(x.f.allInactive() && inbox.take(m) && m.emergency);
        x.q.emergencyStop(clockMs);
        x.cutoff.release();
        assert(x.e.state() == State::Locked);
    } else {
        assert(x.f.on[1] && x.f.edges == 2);
        x.q.stopAll(clockMs);
        assert(x.e.start(1, 1, clockMs - 1000) != Result::Ok && x.f.edges == 2);
    }
    PASS(usb ? "USB STOP during flash suppresses queued edges despite inbox overflow" :
         "deadline during flash across rollover, stale start rejected, next valid dispatch permitted");
}

static void stopDuringLogin(uint32_t sampled) {
    clockMs = sampled;
    sessionMs = sampled;
    Env x([] { return clockMs; });
    x.auth.setSessionClock([] { return sessionMs; });
    assert(provisionUser(x.auth, x.hh, x.lk, "user", "correct-horse", Role::Operator) == Status::Ok);
    char token[33], second[33]; Role role;
    assert(x.auth.login("user", "correct-horse", sampled, token, role) == Status::Ok);
    queuePair(x);
    uint8_t salt[16], hash[32]; uint32_t iterations;
    assert(x.auth.loginPrepare("user", sampled, salt, iterations) == Status::Ok);
    assert(x.hh.hash(salt, iterations, "correct-horse", hash) == CryptoResult::Ok);
    // Login owns the firmware lock and sampled time before STOP touched the session.
    ++clockMs;
    ++sessionMs;
    bool completed = false;
    x.lk.beforeLock = [&] {
        assert(x.f.allInactive() && x.q.running() && x.q.queuedCount() == 1);
        assert(x.auth.loginComplete("user", hash, sampled, second, role) == Status::Ok);
        completed = true;
    };
    struct CheckedCutoff : SoftwareCutoff {
        Env& env;
        bool released = false;
        explicit CheckedCutoff(Env& x) : env(x) {}
        uint64_t commandGeneration() const override { return env.cutoff.commandGeneration(); }
        void hold() override { env.cutoff.hold(); }
        void release() override {
            assert(env.lk.depth == 1 && env.f.allInactive() && env.e.state() == State::Locked);
            assert(!env.q.running() && !env.q.queuedCount());
            env.cutoff.release();
            released = true;
        }
    } cutoff(x);
    ApiGateway gateway(x.api, x.auth, x.hh, x.lk, &cutoff, [] { return clockMs; });
    ApiRequest req{"POST", "/api/v1/system/stop", nullptr, "{}", 2, token};
    ApiResponse r;
    gateway.handle(req, clockMs, r);
    assert(r.status == 200 && completed && cutoff.released);
    assert(x.e.state() == State::Locked && !x.q.running() && !x.q.queuedCount());
    clockMs += 1100;
    x.q.tick(clockMs);
    assert(x.f.allInactive() && x.f.edges == 1);
    assert(x.auth.check(second) == Role::Operator);
    sessionMs += kSessionIdleMs;
    assert(x.auth.check(second) == Role::None);
    PASS(sampled == UINT32_MAX ? "STOP during login across rollover" : "STOP during login with stale sample");
}

// Pause login after sampling the firmware tick, until STOP has checked its token.
static void concurrentStop(uint64_t idle) {
    struct Gate : Lockable {
        std::mutex mutex;
        std::promise<void> sampled, waiting;
        int locks = 0;
        void lock() override {
            if (++locks == 3) waiting.set_value();
            mutex.lock();
        }
        void unlock() override { mutex.unlock(); }
    } gate;
    static Gate* current;
    current = &gate;
    Env x;
    x.auth.setSessionClock([] { return sessionMs; });
    ApiGateway gateway(x.api, x.auth, x.hh, gate, &x.cutoff, [] { return clockMs; });
    gateway.setLoginClock([] {
        const auto tick = clockMs;
        if (current->locks == 2) {
            current->sampled.set_value();
            current->waiting.get_future().wait();
        }
        return tick;
    });
    assert(x.auth.addUser("user", "correct-horse", Role::Operator) == Status::Ok);
    char token[33]; Role role;
    sessionMs = (uint64_t{5} << 32) - idle;
    assert(x.auth.login("user", "correct-horse", uint32_t(sessionMs), token, role) == Status::Ok);
    sessionMs += idle - 1;
    clockMs = UINT32_MAX;
    queuePair(x);
    auto login = std::async(std::launch::async, [&] {
        const auto body = loginBody("user", "correct-horse");
        ApiRequest req{"POST", "/api/v1/auth/login", nullptr, body.c_str(), body.size(), nullptr};
        ApiResponse r;
        gateway.handle(req, clockMs, r);
        assert(r.status == 200);
    });
    gate.sampled.get_future().wait();
    ++clockMs;
    ++sessionMs;
    ApiRequest stop{"POST", "/api/v1/system/stop", nullptr, "{}", 2, token};
    ApiResponse r;
    gateway.handle(stop, clockMs, r);
    login.get();
    current = nullptr;
    const bool valid = idle < kSessionIdleMs;
    if (valid) {
        assert(r.status == 200 && x.e.state() == State::Locked && x.f.allInactive());
        assert(!x.q.running() && !x.q.queuedCount());
    } else {
        assert(r.status == 401 && x.f.on[0] && x.q.running() && x.q.queuedCount() == 1);
    }
    clockMs += 1100;
    x.q.tick(clockMs);
    assert(valid ? x.f.allInactive() && x.f.edges == 1 : x.f.on[1] && x.f.edges == 2);
}

static void sessionExpiry() {
    const uint64_t cycle = uint64_t{1} << 32;
    concurrentStop(kSessionIdleMs - 1);
    concurrentStop(kSessionIdleMs);
    concurrentStop(cycle);
    concurrentStop(3 * cycle + 17);
    PASS("concurrent login and STOP at idle boundary and after untouched 32-bit cycles");

    Env x;
    x.auth.setSessionClock([] { return sessionMs; });
    assert(x.auth.addUser("user", "correct-horse", Role::Operator) == Status::Ok);
    sessionMs = cycle - 1;
    char token[33]; Role role;
    for (size_t i = 0; i < kMaxSessions; ++i)
        assert(x.auth.login("user", "correct-horse", 0, token, role) == Status::Ok);
    sessionMs += 2 * cycle;
    assert(x.auth.login("user", "correct-horse", 0, token, role) == Status::Ok);
    sessionMs += kSessionIdleMs - 1;
    assert(x.auth.check(token) == Role::Operator);
    sessionMs += kSessionIdleMs - 1;
    assert(x.auth.check(token) == Role::Operator);
    sessionMs += kSessionIdleMs;
    assert(x.auth.check(token) == Role::None);
    PASS("login reclaims dormant slots and refresh extends idle until exactly 30 minutes");
}

static void httpStop() {
    Env x([] { return clockMs; });
    x.auth.setSessionClock([] { return uint64_t(clockMs); });
    clockMs = 1000;
    assert(provisionUser(x.auth, x.hh, x.lk, "user", "correct-horse", Role::Operator) == Status::Ok);
    char token[33]; Role role;
    assert(x.auth.login("user", "correct-horse", clockMs, token, role) == Status::Ok);
    queuePair(x);
    ApiResponse r;
    const char* path = "/api/v1/system/stop";
    x.lk.beforeLock = [&] { assert(x.f.on[0]); };
    assert(x.call("POST", path, "", nullptr, r) == 401);
    assert(x.call("POST", path, "{", token, r) == 400);
    assert(x.call("GET", path, "", token, r) == 405);
    assert(x.call("POST", "/api/v1/system/unlock", "", token, r) == 403);
    bool waited = false;
    x.lk.beforeLock = [&] {
        waited = true;
        assert(x.f.allInactive() && x.q.running());
        clockMs += 1000;
        x.q.tick(clockMs); // lock owner finishes A before the waiting HTTP handler enters
        assert(x.f.edges == 1);
    };
    assert(x.call("POST", path, "{}", token, r) == 200 && waited);
    assert(x.e.state() == State::Locked && !x.q.running() && !x.q.queuedCount() && x.f.edges == 1);
    x.lk.beforeLock = nullptr;
    clockMs += kSessionIdleMs;
    assert(x.sup.unlock(clockMs) == Status::Ok && x.e.start(0, 1, clockMs) == Result::Ok);
    assert(x.call("POST", path, "", token, r) == 401 && x.f.on[0]);
    PASS("authenticated HTTP STOP inhibits dispatch before firmware lock, rejected requests do not trip");
}

static void overlappingStops() {
    Env x;
    clockMs = 100;
    queuePair(x);
    SerialInbox inbox(x.cutoff);
    inbox.feed('!');
    SerialInbox::Message m;
    assert(inbox.take(m) && m.emergency);
    x.cutoff.hold(); // concurrent HTTP STOP
    x.q.emergencyStop(clockMs);
    x.cutoff.release();
    assert(x.sup.unlock(clockMs) == Status::Ok);
    assert(x.e.start(1, 1, clockMs) != Result::Ok && x.f.edges == 1);
    x.pin.high = false;
    x.cutoff.monitor();
    x.pin.high = true;
    x.q.emergencyStop(clockMs);
    x.cutoff.release();
    x.sup.enforceStop(clockMs);
    assert(x.sup.unlock(clockMs) == Status::StopActive);
    assert(x.sup.rearm(clockMs) == Status::StopActive);
    clockMs += kStopReleaseMs;
    assert(x.sup.unlock(clockMs) == Status::StopActive && x.f.edges == 1);
    assert(x.sup.rearm(clockMs) == Status::Ok && x.e.state() == State::Locked);
    PASS("overlapping software stops cannot clear each other or bypass physical rearm");
}

static void sendUsb(SerialInbox& inbox, const std::string& bytes) {
    for (char c : bytes) inbox.feed(c);
}

static void unreadRecovery() {
    for (bool physical : {false, true}) {
        clockMs = 1000;
        Env x([] { return clockMs; });
        assert(provisionUser(x.auth, x.hh, x.lk, "user", "correct-horse", Role::Operator) == Status::Ok);
        char token[33]; Role role;
        assert(x.auth.login("user", "correct-horse", clockMs, token, role) == Status::Ok);
        queuePair(x);
        SerialInbox inbox(x.cutoff);
        SerialInbox::Message msg;
        FakeRx rx(x.cutoff, inbox);
        x.cutoff.attachRx(rx);
        auto drain = [&] { while (rx.pump()) {} };
        rx.data = std::string(256, '\n');
        rx.stash = "rearm\nunlock\na 1\n";
        if (physical) {
            x.pin.high = false;
            x.cutoff.monitor();
            assert(x.f.allInactive());
            x.sup.poll(clockMs);
            x.pin.high = true;
            x.sup.enforceStop(++clockMs);
            clockMs += kStopReleaseMs - 1;
            x.sup.enforceStop(clockMs);
            assert(!x.cutoff.commandGeneration());
            rx.stash += "rea";
            x.sup.enforceStop(++clockMs);
        } else {
            rx.stash += "rea";
            ApiResponse r;
            assert(x.call("POST", "/api/v1/system/stop", "{}", token, r) == 200);
        }
        assert(x.cutoff.commandGeneration());
        rx.data += "rm\n";
        drain();
        for (int i = 0; i < 4; ++i) {
            assert(inbox.take(msg) && msg.stale && !msg.text[0]);
            x.q.tick(++clockMs);
            assert(x.f.edges == 1 && x.f.allInactive() && !x.q.running() && !x.q.queuedCount());
        }
        rx.data = "rearm\nunlock\na 1\n";
        drain();
        assert(inbox.take(msg) && !strcmp(msg.text, "rearm") && x.sup.rearm(clockMs) == Status::Ok);
        assert(inbox.take(msg) && !strcmp(msg.text, "unlock") && x.sup.unlock(clockMs) == Status::Ok);
        uint32_t id;
        assert(inbox.take(msg) && !strcmp(msg.text, "a 1"));
        assert(x.q.enqueue(x.m.zoneAt(0)->id, 1, TaskSource::Manual, clockMs, id) == Status::Ok);
        assert(x.f.edges == 2);
        rx.data = "rearm\n";
        rx.error = true;
        x.cutoff.hold();
        x.cutoff.release();
        rx.error = false;
        drain();
        assert(inbox.take(msg) && msg.stale);
        rx.data = std::string(256, '\n');
        rx.stash = std::string(121, '\n') + "stop\n!\n";
        x.cutoff.hold();
        x.cutoff.release();
        assert(inbox.take(msg) && msg.stop && msg.emergency);
        PASS(physical ? "unread RX through GPIO debounce" : "unread RX through authenticated HTTP STOP");
    }
}

static void staleRecovery() {
    for (bool physical : {false, true}) {
        clockMs = 1000;
        Env x([] { return clockMs; });
        assert(provisionUser(x.auth, x.hh, x.lk, "user", "correct-horse", Role::Operator) == Status::Ok);
        char token[33]; Role role;
        assert(x.auth.login("user", "correct-horse", clockMs, token, role) == Status::Ok);
        queuePair(x);
        SerialInbox inbox(x.cutoff);
        SerialInbox::Message msg;
        sendUsb(inbox, physical ? "status\nrearm\nunlock\na 1\n" : "unlock\na 1\n");
        if (physical) {
            x.pin.high = false;
            x.cutoff.monitor();
            x.sup.poll(clockMs);
            assert(inbox.take(msg) && !strcmp(msg.text, "status"));
            x.pin.high = true;
            x.sup.enforceStop(++clockMs);
            clockMs += kStopReleaseMs + 1;
        } else {
            ApiResponse r;
            assert(x.call("POST", "/api/v1/system/stop", "{}", token, r) == 200);
        }
        // Drain one line per loop, including the poll that completes debounce.
        for (int i = 0; i < (physical ? 3 : 2); ++i) {
            x.sup.poll(++clockMs);
            assert(inbox.take(msg) && msg.stale && !msg.text[0]);
            x.q.tick(clockMs);
            assert(!x.q.running() && !x.q.queuedCount() && x.e.state() == State::Locked);
            assert(x.f.edges == 1 && x.f.allInactive());
        }
        assert(!inbox.take(msg));
        assert(x.sup.stopLatched() == physical);
        sendUsb(inbox, "rearm\nunlock\na 1\n");
        assert(inbox.take(msg) && inbox.current(msg) && !strcmp(msg.text, "rearm"));
        assert(x.sup.rearm(clockMs) == Status::Ok);
        assert(inbox.take(msg) && inbox.current(msg) && !strcmp(msg.text, "unlock"));
        assert(x.sup.unlock(clockMs) == Status::Ok && x.f.edges == 1);
        assert(inbox.take(msg) && inbox.current(msg) && !strcmp(msg.text, "a 1"));
        uint32_t id;
        assert(x.q.enqueue(x.m.zoneAt(0)->id, 1, TaskSource::Manual, clockMs, id) == Status::Ok);
        assert(x.f.edges == 2 && x.f.on[0]);
        PASS(physical ? "GPIO STOP invalidates USB recovery through release" :
                        "operator STOP invalidates USB recovery until fresh input");
    }
}

static void usbBoundaries() {
    clockMs = 100;
    Env x;
    SerialInbox inbox(x.cutoff);
    SerialInbox::Message taken, msg;
    sendUsb(inbox, "unlock\nrea");
    assert(inbox.take(taken));
    ApiResponse r;
    assert(x.call("POST", "/api/v1/system/stop", "{}", nullptr, r) == 401);
    assert(inbox.current(taken));
    const auto beforeRead = x.cutoff.commandGeneration();
    x.cutoff.hold();
    assert(!inbox.current(taken));
    sendUsb(inbox, "rm\nunlock\n");
    x.cutoff.release();
    inbox.feed('a', beforeRead); // preempted between Serial.read and feed
    sendUsb(inbox, " 1\n");
    for (int i = 0; i < 3; ++i) assert(inbox.take(msg) && msg.stale);
    assert(!inbox.current(taken));

    sendUsb(inbox, "rearm\n");
    assert(inbox.take(taken) && inbox.current(taken));
    x.pin.high = false;
    x.cutoff.monitor();
    x.pin.high = true;
    x.sup.enforceStop(++clockMs);
    x.sup.enforceStop(++clockMs);
    clockMs += kStopReleaseMs - 1;
    x.sup.enforceStop(clockMs);
    sendUsb(inbox, "rearm\nunl");
    x.sup.enforceStop(++clockMs);
    sendUsb(inbox, "ock\nrearm\n");
    assert(!inbox.current(taken));
    assert(inbox.take(msg) && msg.stale);
    assert(inbox.take(msg) && msg.stale);
    assert(inbox.take(msg) && inbox.current(msg) && !strcmp(msg.text, "rearm"));
    assert(x.sup.rearm(clockMs) == Status::Ok && !x.f.edges);
    sendUsb(inbox, "unlock\nstop\n");
    assert(inbox.take(msg) && msg.stop);
    x.cutoff.release();
    assert(!inbox.take(msg) && x.f.allInactive());
    PASS("STOP fences partial, dequeued and in-flight bytes including release at 49/50 ms");
}

#include "provision_cases.h"
int main() {
    sessionExpiry();
    stopDuringLogin(1000);
    stopDuringLogin(UINT32_MAX);
    { // A second HTTP exchange reaches the gateway while login is waiting on crypto.
      clockMs = 1000;
      Env x;
      assert(provisionUser(x.auth, x.hh, x.lk, "user", "correct-horse", Role::Operator) == Status::Ok);
      char token[33]; Role role;
      assert(x.auth.login("user", "correct-horse", 1000, token, role) == Status::Ok);
      queuePair(x);
      x.hh.mode = CryptoResult::Failed;
      std::promise<void> pending, resume;
      x.hh.duringHash = [&] {
          pending.set_value();
          resume.get_future().wait();
      };
      const std::string body = loginBody("user", "correct-horse");
      const std::string login = "POST /api/v1/auth/login HTTP/1.1\r\nContent-Type: application/json\r\nContent-Length: "
                              + std::to_string(body.size()) + "\r\n\r\n" + body;
      x.ex.begin(1000);
      assert(!x.ex.feed(reinterpret_cast<const uint8_t*>(login.data()), login.size(), 1000, HttpDispatch::DeferLogin));
      assert(x.ex.pendingLogin());
      auto worker = std::async(std::launch::async, [&] { x.ex.dispatchLogin(1000); });
      assert(pending.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready);
      HttpExchange foreground(x.gw);
      auto request = [&](const std::string& raw, const char* expected) {
          int fd[2];
          assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
          assert(send(fd[0], raw.data(), raw.size(), 0) == static_cast<ssize_t>(raw.size()));
          foreground.begin(1100);
          for (size_t i = 0; i < raw.size();) {
              uint8_t bytes[17];
              ssize_t n = recv(fd[1], bytes, sizeof bytes, 0);
              assert(n > 0);
              i += n;
              foreground.feed(bytes, n, 1100, HttpDispatch::StopOnly);
          }
          assert(foreground.ready() && !strncmp(foreground.response(), expected, 12));
          close(fd[0]);
          close(fd[1]);
      };
      request(login, "HTTP/1.1 503");
      const std::string stop = "POST /api/v1/system/stop HTTP/1.1\r\n";
      const std::string content = "Content-Type: application/json\r\nContent-Length: 2\r\n\r\n{}";
      request(stop + content, "HTTP/1.1 401");
      assert(x.f.on[0]);
      request(stop + "Authorization: Bearer " + token + "\r\n" + content, "HTTP/1.1 200");
      assert(x.f.allInactive() && x.e.state() == State::Locked);
      resume.set_value();
      worker.get();
      assert(x.ex.ready() && !strncmp(x.ex.response(), "HTTP/1.1 503", 12));
      assert(x.f.allInactive() && x.e.state() == State::Locked);
      PASS("operator HTTP STOP completes while another login is hashing and stays locked after failure"); }
    provisioningCases();
    unreadRecovery();
    staleRecovery();
    usbBoundaries();
    overlappingStops();
    stalledWrite(false);
    stalledWrite(true);
    httpStop();
    stopDuringDispatch(false);
    stopDuringDispatch(true);
    { Env x; assert(provisionUser(x.auth, x.hh, x.lk, "admin", "correct-horse", Role::Admin) == Status::Ok);
      assert(x.hh.calls == 1 && x.lk.depth == 0 && x.lk.locks == 2);                         // two short locked phases, hash outside
      ApiResponse r; assert(x.call("POST", "/api/v1/auth/login", loginBody("admin", "correct-horse"), nullptr, r) == 200);
      assert(x.hh.calls == 2 && x.lk.depth == 0);
      const std::string b = r.body; const size_t tp = b.find("\"token\":\"") + 9; const std::string tok = b.substr(tp, 32);
      assert(x.call("GET", "/api/v1/system/status", "", tok.c_str(), r, 1500) == 200);
      assert(x.hh.calls == 2);                                                                 // normal requests never hash
      assert(x.call("POST", "/api/v1/auth/login", loginBody("admin", "wrong-password"), nullptr, r) == 401);
      assert(x.call("POST", "/api/v1/auth/login", loginBody("ghost", "whatever-pw"), nullptr, r) == 401 && x.hh.calls == 4);   // unknown user still hashes once
      PASS("two-phase login: hash runs with the lock released; others take the lock once; unknown users hash too"); }
    { Env x; assert(provisionUser(x.auth, x.hh, x.lk, "admin", "correct-horse", Role::Admin) == Status::Ok); ApiResponse r;
      for (int i = 0; i < 5; ++i) assert(x.call("POST", "/api/v1/auth/login", loginBody("admin", "bad-password"), nullptr, r, 1000 + i) == 401);
      const int calls = x.hh.calls;
      assert(x.call("POST", "/api/v1/auth/login", loginBody("admin", "correct-horse"), nullptr, r, 1010) == 429 && x.hh.calls == calls); // rate limited: no hashing at all
      x.hh.mode = CryptoResult::Failed; assert(x.call("POST", "/api/v1/auth/login", loginBody("admin", "correct-horse"), nullptr, r, 400000) == 503);
      x.hh.mode = CryptoResult::Busy; assert(x.call("POST", "/api/v1/auth/login", loginBody("admin", "correct-horse"), nullptr, r, 400001) == 429);
      x.hh.mode = CryptoResult::Ok; assert(x.call("POST", "/api/v1/auth/login", loginBody("admin", "correct-horse"), nullptr, r, 400002) == 200);  // crypto failures never counted as wrong passwords
      assert(x.call("POST", "/api/v1/auth/login", "{bad json", nullptr, r) == 400 || r.status == 422 || r.status == 400);
      assert(x.lk.depth == 0);
      PASS("login lockout, hash failure and busy map to 429/503 without false lockout; malformed body never hashes"); }
    { Env x; ApiResponse r;
      assert(provisionUser(x.auth, x.hh, x.lk, "admin", "correct-horse", Role::Admin) == Status::Ok && provisionUser(x.auth, x.hh, x.lk, "bob", "another-pass", Role::Operator) == Status::Ok);
      assert(provisionUser(x.auth, x.hh, x.lk, "bob", "third-pass-1", Role::Operator) == Status::InvalidPayload);          // duplicate
      assert(provisionUser(x.auth, x.hh, x.lk, "x", "short", Role::Admin) == Status::InvalidPayload);                      // invalid password
      const int calls = x.hh.calls; assert(provisionUser(x.auth, x.hh, x.lk, "bad name", "correct-horse", Role::Admin) == Status::InvalidPayload && x.hh.calls == calls);
      x.hh.mode = CryptoResult::Failed; assert(provisionUser(x.auth, x.hh, x.lk, "carol", "correct-horse", Role::Admin) == Status::StorageError && x.auth.userCount() == 2); x.hh.mode = CryptoResult::Ok;
      x.blob.failWrite = true; assert(provisionUser(x.auth, x.hh, x.lk, "dave", "correct-horse", Role::Admin) == Status::StorageError && x.auth.userCount() == 2); x.blob.failWrite = false;   // not durable => not created
      assert(x.call("POST", "/api/v1/auth/login", loginBody("dave", "correct-horse"), nullptr, r) == 401);
      assert(x.lk.depth == 0);
      PASS("provisioning validates, never half-creates an account, and requires durable storage"); }
    { Env a; assert(provisionUser(a.auth, a.hh, a.lk, "admin", "correct-horse", Role::Admin) == Status::Ok);
      Env b; b.blob.m = a.blob.m; AuthState s; assert(b.as.load(s) == LoadResult::Ok && s.count == 1); assert(b.auth.restore(s) == Status::Ok && b.auth.userCount() == 1);
      ApiResponse r; assert(b.call("POST", "/api/v1/auth/login", loginBody("admin", "correct-horse"), nullptr, r) == 200);   // same fake hash + persisted salt/iterations
      AuthState bad = s; bad.users[0].iterations = 5; Env c; assert(c.auth.restore(bad) == Status::InvalidPayload && c.auth.userCount() == 0);
      bad = s; bad.users[0].role = 9; assert(c.auth.restore(bad) == Status::InvalidPayload);
      bad = s; memset(bad.users[0].name, 'a', 16); assert(c.auth.restore(bad) == Status::InvalidPayload);                   // no NUL
      bad = s; bad.count = 5; assert(c.auth.restore(bad) == Status::InvalidPayload);
      bad = s; bad.count = 2; strcpy(bad.users[1].name, "admin"); bad.users[1].role = 2; bad.users[1].version = 1; bad.users[1].iterations = 2000; assert(c.auth.restore(bad) == Status::InvalidPayload); // duplicate name
      Env d; assert(d.as.load(s) == LoadResult::Empty);
      PASS("accounts survive reboot (salt, iterations, hash); corrupt or hostile snapshots are rejected"); }
    { MemBlob blob; DurableWifiStore ws(blob); WifiStaging g; WifiConfig c;
      assert(ws.load(c) == LoadResult::Empty);
      assert(g.commit(ws) == Status::InvalidPayload && g.setSsid("MyNet") == Status::Ok && g.commit(ws) == Status::InvalidPayload);   // needs both
      assert(g.setPass("short") == Status::InvalidPayload && g.setPass("hunter2hunter2") == Status::Ok);
      assert(g.setSsid("") == Status::InvalidPayload && g.setSsid(std::string(33, 'a').c_str()) == Status::InvalidPayload && g.setSsid("bad\x01") == Status::InvalidPayload);
      assert(g.setPass(std::string(64, 'a').c_str()) == Status::InvalidPayload && g.setPass("tab\there-xx") == Status::InvalidPayload);
      blob.failWrite = true; assert(g.commit(ws) == Status::StorageError); blob.failWrite = false;
      assert(g.commit(ws) == Status::InvalidPayload);                                                   // staging was wiped even by the failed commit
      assert(g.setSsid("MyNet") == Status::Ok && g.setPass("hunter2hunter2") == Status::Ok && g.commit(ws) == Status::Ok);
      assert(ws.load(c) == LoadResult::Ok && !strcmp(c.ssid, "MyNet") && !strcmp(c.pass, "hunter2hunter2"));
      assert(g.commit(ws) == Status::InvalidPayload);                                                   // wiped after success
      for (auto& kv : blob.m) { kv.second[kv.second.size() - 3] ^= 0x5A; }
      WifiConfig d; assert(ws.load(d) != LoadResult::Ok);
      Env a;
      assert(!provisioned(true, a.auth, true));
      assert(a.auth.addUser("op", "another-pass", Role::Operator) == Status::Ok);
      Env b; b.blob.m = a.blob.m; AuthState snapshot;
      assert(b.as.load(snapshot) == LoadResult::Ok && b.auth.restore(snapshot) == Status::Ok);
      assert(!provisioned(true, b.auth, true));
      assert(b.auth.addUser("op2", "another-pass", Role::Operator) == Status::Ok);
      assert(b.auth.addUser("op3", "another-pass", Role::Operator) == Status::Ok);
      assert(b.auth.addUser("op4", "another-pass", Role::Operator) == Status::LimitReached);
      b.blob.failWrite = true;
      assert(b.auth.addUser("owner", "another-pass", Role::Admin) == Status::StorageError);
      assert(!provisioned(true, b.auth, true));
      b.blob.failWrite = false;
      assert(b.auth.addUser("owner", "another-pass", Role::Admin) == Status::Ok);
      assert(!provisioned(false, b.auth, true) && !provisioned(true, b.auth, false) && provisioned(true, b.auth, true));
      PASS("operator-only restore keeps LAN off and reserves the last slot for a durable admin");
      PASS("Wi-Fi staging: validated, needs both parts, wiped after commit, durable; server needs Wi-Fi + admin + crypto"); }
    { Env x; std::string raw = "POST /api/v1/auth/login HTTP/1.1\r\nContent-Type: application/json\r\nContent-Length: "; std::string body = loginBody("ghost", "whatever-pw");
      raw += std::to_string(body.size()) + "\r\n\r\n" + body; x.ex.begin(1000); assert(x.ex.feed((const uint8_t*)raw.data(), raw.size(), 1000));
      assert(strncmp(x.ex.response(), "HTTP/1.1 401", 12) == 0 && x.lk.depth == 0 && x.hh.calls == 1);
      PASS("HTTP exchange drives the gateway end to end"); }
    { Env x; assert(provisionUser(x.auth, x.hh, x.lk, "admin", "correct-horse", Role::Admin) == Status::Ok);
      ApiResponse r; const int calls0 = x.hh.calls;
      // empty and >64-char passwords must be 401 + rate-limited, never 503 UNAVAILABLE
      assert(x.call("POST", "/api/v1/auth/login", loginBody("admin", ""), nullptr, r, 1000) == 401 && x.hh.calls == calls0);
      const std::string tooLong(kPasswordMax + 1, 'a');
      for (int i = 0; i < 4; ++i) assert(x.call("POST", "/api/v1/auth/login", loginBody("admin", tooLong.c_str()), nullptr, r, 1001 + i) == 401);
      assert(x.hh.calls == calls0);
      assert(x.call("POST", "/api/v1/auth/login", loginBody("admin", "correct-horse"), nullptr, r, 1010) == 429); // locked out after 5 bad logins
      // direct AuthService::login rejects empty/overlong password as InvalidPayload (not StorageError)
      char tok[33]; Role role;
      assert(x.auth.login("admin", "", 50000, tok, role) == Status::InvalidPayload && x.hh.calls == calls0);
      assert(x.auth.login("admin", tooLong.c_str(), 50001, tok, role) == Status::InvalidPayload && x.hh.calls == calls0);
      PASS("empty or over-long login passwords return 401 and count toward lockout, never 503"); }
    { Env a; assert(provisionUser(a.auth, a.hh, a.lk, "admin", "correct-horse", Role::Admin) == Status::Ok);
      Env b; b.blob.m = a.blob.m; b.blob.failRead = true; AuthState s;
      assert(b.as.load(s) == LoadResult::Corrupt);
      assert(provisionUser(b.auth, b.hh, b.lk, "other", "another-pass", Role::Admin) == Status::StorageError && b.auth.userCount() == 0);
      b.blob.failRead = false;
      assert(b.as.load(s) == LoadResult::Ok && s.count == 1 && !strcmp(s.users[0].name, "admin")); // original account preserved
      PASS("unreadable auth store refuses saves so existing accounts are never overwritten"); }
    printf("%d passed\n", count);
}
