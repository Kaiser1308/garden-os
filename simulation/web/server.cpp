// Garden OS web UI on this computer: the firmware's own API/queue/scheduler code, simulated valves, storage in RAM.
// Not a hardware test. Loopback only. Run with: sh simulation/web/run.sh
#include "Gateway.h"
#include "Http.h"
#include "RtcClock.h"
#include <arpa/inet.h>
#include <chrono>
#include <fstream>
#include <iostream>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <poll.h>
#include <signal.h>
#include <sstream>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
using namespace garden;

static bool scenario = false;
static uint32_t virtualMs = 0;
static uint32_t nowMs() {
    if (scenario) return virtualMs;
    static const auto t0 = std::chrono::steady_clock::now();
    return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
}
struct Valves : Output {
    int on = -1;
    std::string trace;
    void transition(const char* state) {
        if (scenario) trace += std::to_string(nowMs()) + "ms " + std::to_string(on) + state + "\n";
    }
    void allOff() override { if (on >= 0) { transition(" OFF"); std::cout << "valve " << on << " OFF" << std::endl; } on = -1; }
    bool allInactive() const override { return on < 0; }
    void energize(uint8_t z) override { allOff(); on = z; transition(" ON"); std::cout << "valve " << on << " ON (simulated)" << std::endl; }
};
struct CfgStore : ConfigStorage { bool save(const ConfigState&) override { return true; } };
struct Lock : LockStore { bool v = false; LoadResult load(bool& l) override { l = v; return LoadResult::Ok; } bool save(bool l) override { v = l; return true; } };
struct Bud : BudgetStore { LoadResult load(BudgetRecord&) override { return LoadResult::Empty; } bool save(const BudgetRecord&) override { return true; } };
struct Stop : StopInput { bool asserted() override { return false; } };
struct Wdt : HardwareWatchdog { bool armed() override { return true; } bool feed() override { return true; } };
struct Rtc : RtcDevice { // this computer's clock plus whatever the web page set
    int64_t offset = 0;
    bool read(RtcReading& o) override { o.utc = time(nullptr) + offset; o.stopped = false; return true; }
    bool write(int64_t utc) override { offset = utc - time(nullptr); return true; }
};
struct Hash : PasswordHasher { CryptoResult hash(const uint8_t salt[16], uint32_t it, const char* pw, uint8_t out[32]) override {
    return PKCS5_PBKDF2_HMAC(pw, static_cast<int>(strlen(pw)), salt, 16, static_cast<int>(it), EVP_sha256(), 32, out) == 1 ? CryptoResult::Ok : CryptoResult::Failed; } };
struct Rng : RandomSource { bool fill(uint8_t* o, size_t n) override { return RAND_bytes(o, static_cast<int>(n)) == 1; } };
struct NoLock : Lockable { void lock() override {} void unlock() override {} }; // single thread

struct HarnessRtc : Rtc {
    bool read(RtcReading& o) override {
        if (!scenario) return Rtc::read(o);
        o.utc = 1767225600 + virtualMs / 1000;
        o.stopped = false;
        return true;
    }
};

Valves valves; IrrigationEngine engine(valves); MemoryIdAllocator ids; CfgStore cfgStore; ConfigManager cfg(engine, ids, cfgStore);
TaskManager tasks(cfg, engine); Bud budStore; DailyBudget budget(budStore); HarnessRtc rtc; RtcClock wall(rtc, nowMs); Scheduler sched(cfg, tasks, wall);
Lock lockStore; Stop stopIn; Wdt wdt; SafetySupervisor safety(engine, tasks, lockStore, stopIn, wdt, &budget);
EventLog events; Hash hasher; Rng rng; AuthService auth(hasher, rng); ApiService api(cfg, tasks, safety, events, auth, rng); NoLock noLock;
ApiGateway gateway(api, auth, hasher, noLock);
struct Port : SystemPort {
    bool clockValid() override { return wall.valid(); }
    void localTime(char (&out)[20]) override { formatLocalTime(wall.utc(), out); }
    Status setLocalTime(const char* s) override { int64_t utc; return parseLocalTime(s, utc) ? setClock(wall, budget, sched, utc) : Status::InvalidPayload; }
    uint32_t freeHeap() override { return 0; }
} port;

static void must(bool ok, const char* what) { if (!ok) { std::cerr << "FAILED: " << what << std::endl; exit(1); } }
static void pass() { // same order as loop() in src/main.cpp
    safety.poll(nowMs()); wall.poll(engine.state() == State::Running); tasks.tick(nowMs());
    if (!safety.stopActive()) sched.poll(nowMs());
}

int main(int argc, char** argv) {
    scenario = argc == 2 && !strcmp(argv[1], "--stop-trace");
    const int portNo = argc > 1 ? atoi(argv[1]) : 8090;
    const char* page = argc > 2 ? argv[2] : "web/index.html";
    signal(SIGPIPE, SIG_IGN);
    engine.begin(); cfg.addObserver(&tasks); cfg.addObserver(&sched); tasks.setLog(&events); safety.setLog(&events);
    budget.begin(); tasks.setBudget(&budget, &wall); safety.begin(nowMs()); api.attach(sched, port); api.begin();
    char d[2][kIdLen], first[kIdLen], z[kIdLen];
    must(cfg.createDevice(DeviceInput{"Van 1", 0, true}, d[0]) == Status::Ok && cfg.createDevice(DeviceInput{"Van 2", 1, true}, d[1]) == Status::Ok, "devices");
    must(cfg.createZone(ZoneInput{"Sầu riêng", "Cây quanh nhà", "", d[0], true, 30, 60, 600, 1}, first) == Status::Ok, "zone 1");
    must(cfg.createZone(ZoneInput{"Vườn rau", "", "", d[1], true, 20, 60, 600, 2}, z) == Status::Ok, "zone 2");
    if (scenario) {
        pass();
        must(safety.unlock(nowMs()) == Status::Ok, "unlock");
        uint32_t a, b;
        must(tasks.enqueue(first, 5, TaskSource::Manual, nowMs(), a) == Status::Ok, "start A");
        must(tasks.enqueue(z, 5, TaskSource::Manual, nowMs(), b) == Status::Ok, "queue B");
        for (virtualMs = 10; virtualMs < 1000; virtualMs += 10) pass();
        pass();
        must(tasks.running() && tasks.running()->id == a && tasks.queuedCount() == 1 && valves.on == 0, "A running, B waiting");
        tasks.stopAll(nowMs()); // Serial STOP leaves the engine idle. HTTP system STOP also locks it.
        must(valves.allInactive() && !tasks.running() && !tasks.queuedCount(), "immediate STOP");
        for (; virtualMs <= 11000; virtualMs += 10) {
            pass();
            must(engine.state() == State::Idle && valves.allInactive() && !tasks.running() && !tasks.queuedCount(), "idle and empty");
        }
        std::cout << valves.trace;
        must(valves.trace == "0ms 0 ON\n1000ms 0 OFF\n", "unexpected output transition");
        std::cout << "PASS STOP trace through 11000ms" << std::endl;
        return 0;
    }
    must(auth.addUser("admin", "vuon-demo", Role::Admin) == Status::Ok && auth.addUser("bame", "vuon-demo", Role::Operator) == Status::Ok, "users");

    const int ls = socket(AF_INET, SOCK_STREAM, 0); const int one = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(static_cast<uint16_t>(portNo)); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    must(bind(ls, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 && listen(ls, 16) == 0, "listen (port in use?)");
    std::cout << "http://127.0.0.1:" << portNo << "  (admin / vuon-demo, bame / vuon-demo)  simulated valves, nothing is saved after exit" << std::endl;
    static HttpExchange ex(gateway); std::string html;
    for (;;) { // one connection at a time, like the board
        pass();
        pollfd lp{ls, POLLIN, 0};
        if (::poll(&lp, 1, 10) <= 0) continue;
        const int c = accept(ls, nullptr, nullptr); if (c < 0) continue;
        std::ifstream f(page); std::stringstream ss; ss << f.rdbuf(); html = ss.str(); ex.setPage(html.data(), html.size()); // edits show on reload
        ex.begin(nowMs()); const uint32_t t0 = nowMs(); bool silent = true;
        while (!ex.ready()) {
            pass();
            pollfd p{c, POLLIN, 0}; uint8_t b[1024];
            if (::poll(&p, 1, 10) > 0) { const ssize_t n = read(c, b, sizeof b); if (n <= 0) break; silent = false; ex.feed(b, static_cast<size_t>(n), nowMs()); }
            else { if (silent && nowMs() - t0 > 100 && ::poll(&lp, 1, 0) > 0) break; ex.poll(nowMs()); }
        }
        if (ex.ready()) {
            std::string r(ex.response(), ex.responseLen()); r.append(ex.tail(), ex.tailLen());
            for (size_t i = 0; i < r.size();) { const ssize_t n = write(c, r.data() + i, r.size() - i); if (n <= 0) break; i += static_cast<size_t>(n); }
        }
        close(c);
    }
}
