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

static uint32_t nowMs() { static const auto t0 = std::chrono::steady_clock::now(); return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count()); }
struct Valves : Output {
    int on = -1;
    void allOff() override { if (on >= 0) std::cout << "valve " << on << " OFF" << std::endl; on = -1; }
    bool allInactive() const override { return on < 0; }
    void energize(uint8_t z) override { allOff(); on = z; std::cout << "valve " << on << " ON (simulated)" << std::endl; }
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

Valves valves; IrrigationEngine engine(valves); MemoryIdAllocator ids; CfgStore cfgStore; ConfigManager cfg(engine, ids, cfgStore);
TaskManager tasks(cfg, engine); Bud budStore; DailyBudget budget(budStore); Rtc rtc; RtcClock wall(rtc, nowMs); Scheduler sched(cfg, tasks, wall);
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
// Optional Linux host observer. The simulator never waits for disk or socket capacity.
static int journalFd = -1;
static uint32_t dropped = 0;
static bool emit(unsigned kind, unsigned ms, unsigned value, unsigned status = 0, unsigned reason = 0) {
    char packet[80];
    const int n = snprintf(packet, sizeof packet, "%u %u %u %u %u", kind, ms, value, status, reason);
    if (send(journalFd, packet, n, MSG_DONTWAIT | MSG_NOSIGNAL) == n) return true;
    if (dropped != UINT32_MAX) ++dropped;
    return false;
}

static void observe() {
    static uint32_t seen = 0, revision = 0, active = 0;
    static int valid = -1;
    if (dropped) {
        const auto lost = dropped;
        if (emit(10, nowMs(), lost)) dropped = 0;
        else dropped = lost; // failed retries are not new events
    }
    if (seen != events.total()) {
        for (size_t i = 0; i < events.size(); ++i) {
            const Event& e = *events.at(i);
            if (e.seq <= seen) continue;
            unsigned id = 0;
            if (e.type == EventType::TaskFinished) sscanf(e.subject, "task_%u", &id);
            emit(static_cast<unsigned>(e.type), e.tsMs, id, e.status, e.reason);
            seen = e.seq;
        }
    }
    const auto* task = tasks.running();
    if (task && active != task->id) emit(5, task->startedMs, task->id);
    active = task ? task->id : 0;
    if (revision != cfg.revision()) emit(6, nowMs(), revision = cfg.revision());
    if (valid != wall.valid()) emit(7, nowMs(), valid = wall.valid());
}

static void pass() { // same order as loop() in src/main.cpp
    safety.poll(nowMs()); wall.poll(engine.state() == State::Running); tasks.tick(nowMs());
    if (!safety.stopActive()) sched.poll(nowMs());
    if (journalFd >= 0) observe();
}

int main(int argc, char** argv) {
    const int portNo = argc > 1 ? atoi(argv[1]) : 8090;
    const char* page = argc > 2 ? argv[2] : "web/index.html";
    signal(SIGPIPE, SIG_IGN);
    engine.begin(); cfg.addObserver(&tasks); cfg.addObserver(&sched); tasks.setLog(&events); safety.setLog(&events);
    budget.begin(); tasks.setBudget(&budget, &wall); safety.begin(nowMs()); api.attach(sched, port); api.begin();
    char d[2][kIdLen], z[kIdLen];
    must(cfg.createDevice(DeviceInput{"Van 1", 0, true}, d[0]) == Status::Ok && cfg.createDevice(DeviceInput{"Van 2", 1, true}, d[1]) == Status::Ok, "devices");
    must(cfg.createZone(ZoneInput{"Sầu riêng", "Cây quanh nhà", "", d[0], true, 30, 60, 600, 1}, z) == Status::Ok, "zone 1");
    must(cfg.createZone(ZoneInput{"Vườn rau", "", "", d[1], true, 20, 60, 600, 2}, z) == Status::Ok, "zone 2");
    must(auth.addUser("admin", "vuon-demo", Role::Admin) == Status::Ok && auth.addUser("bame", "vuon-demo", Role::Operator) == Status::Ok, "users");

    const int ls = socket(AF_INET, SOCK_STREAM, 0); const int one = 1; setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(static_cast<uint16_t>(portNo)); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    must(bind(ls, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 && listen(ls, 16) == 0, "listen (port in use?)");
    if (argc == 4) {
        journalFd = atoi(argv[3]);
        must(journalFd >= 3 && emit(8, nowMs(), 0), "journal socket");
    }
    std::cout << "http://127.0.0.1:" << portNo << "  (admin / vuon-demo, bame / vuon-demo)  simulated valves, configuration is volatile" << std::endl;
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
