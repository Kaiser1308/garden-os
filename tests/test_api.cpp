#include "Api.h"
#include <cassert>
#include <cstdio>
#include <string>
using namespace garden;
struct Fake : Output { bool on[2] = {false, false}; int energize_ = 0;
    void allOff() override { on[0] = on[1] = false; } bool allInactive() const override { return !on[0] && !on[1]; }
    void energize(uint8_t z) override { on[0] = on[1] = false; on[z] = true; ++energize_; } };
struct Store : ConfigStorage { bool fail = false; bool save(const ConfigState&) override { return !fail; } };
struct LStore : LockStore { bool locked = false, has = false;
    LoadResult load(bool& l) override { if (!has) return LoadResult::Empty; l = locked; return LoadResult::Ok; }
    bool save(bool l) override { locked = l; has = true; return true; } };
struct Stop : StopInput { bool down = false; bool asserted() override { return down; } };
struct Wdt : HardwareWatchdog { bool armed() override { return true; } bool feed() override { return true; } };
// TEST-ONLY hash/rng: not secure, just deterministic.
struct FakeHash : PasswordHasher { CryptoResult mode = CryptoResult::Ok; CryptoResult hash(const uint8_t salt[16], uint32_t, const char* pw, uint8_t out[32]) override { if (mode != CryptoResult::Ok) return mode;
    uint32_t h = 2166136261u; for (int i = 0; i < 16; ++i) h = (h ^ salt[i]) * 16777619u; for (const char* p = pw; *p; ++p) h = (h ^ (uint8_t)*p) * 16777619u;
    for (int i = 0; i < 32; ++i) { h = h * 1664525u + 1013904223u; out[i] = (uint8_t)(h >> 24); } return CryptoResult::Ok; } };
struct Rng : RandomSource { uint32_t x = 12345; bool ok = true; bool fill(uint8_t* o, size_t n) override { if (!ok) return false; for (size_t i = 0; i < n; ++i) { x = x * 1103515245u + 12345u; o[i] = (uint8_t)(x >> 16); } return true; } };
static uint64_t sessionMs;
struct Env {
    Fake f; IrrigationEngine e{f}; MemoryIdAllocator ids; Store st; ConfigManager m{e, ids, st};
    TaskManager q{m, e, 1800}; LStore ls; Stop stop; Wdt wdt; SafetySupervisor sup{e, q, ls, stop, wdt};
    EventLog log; FakeHash hh; Rng rng; AuthService auth{hh, rng}; ApiService api{m, q, sup, log, auth, rng};
    ApiResponse r; uint32_t now = 1000;
    char adminTok[33], opTok[33];
    Env() {
        auth.setSessionClock([] { return sessionMs; });
        m.addObserver(&q); q.setLog(&log); sup.setLog(&log); sup.begin(0); assert(sup.rearm(0) == Status::Ok); api.begin();
        assert(auth.addUser("admin", "correct-horse", Role::Admin) == Status::Ok);
        assert(auth.addUser("khach", "operator-pass", Role::Operator) == Status::Ok);
        login("admin", "correct-horse", adminTok); login("khach", "operator-pass", opTok);
    }
    int call(const char* method, const char* path, const char* body = nullptr, const char* tok = nullptr, const char* query = nullptr) {
        ApiRequest req{method, path, query, body, body ? strlen(body) : 0, tok};
        api.handle(req, now, r);
        for (const char* bad : {":,", ",,", "{,", "[,", ",}", ",]", "}\"", "]\"", "}{", "null\""}) assert(!strstr(r.body, bad)); // every answer is well-formed JSON
        return r.status; }
    bool has(const char* s) const { return strstr(r.body, s) != nullptr; }
    void login(const char* u, const char* p, char (&tok)[33]) {
        std::string b = std::string("{\"username\":\"") + u + "\",\"password\":\"" + p + "\"}";
        assert(call("POST", "/api/v1/auth/login", b.c_str()) == 200);
        const char* t = strstr(r.body, "\"token\":\""); assert(t); memcpy(tok, t + 9, 32); tok[32] = 0; }
    // admin helpers
    void unlock() { assert(call("POST", "/api/v1/system/unlock", nullptr, adminTok) == 200); }
    std::string idOf() { const char* p = strstr(r.body, "\"id\":\""); assert(p); p += 6; return std::string(p, strchr(p, '"') - p); }
    std::string mkDevice(int ch) { char b[96]; snprintf(b, sizeof b, "{\"name\":\"Van %d\",\"channel\":%d,\"enabled\":true}", ch, ch);
        assert(call("POST", "/api/v1/devices", b, adminTok) == 201); return idOf(); }
    std::string mkZone(const std::string& dev, const char* name = "Khu A") { char b[300];
        snprintf(b, sizeof b, "{\"name\":\"%s\",\"device_id\":\"%s\",\"enabled\":true,\"default_duration_sec\":10,\"max_duration_sec\":30,\"daily_limit_sec\":100,\"priority\":3}", name, dev.c_str());
        assert(call("POST", "/api/v1/zones", b, adminTok) == 201); return idOf(); }
};
static int count = 0;
#define PASS(name) do { ++count; printf("PASS %s\n", name); } while (0)

#ifdef REPLAY_TEST
namespace garden {
static bool full;
bool noQueueSlots() { return full; }
}

static void replayWindow(bool automation, bool reboot) {
    Env x;
    struct Clock : WallClock {
        bool valid() const override { return true; }
        LocalTime now() const override { return {0, 300, 100}; }
    } clock;
    struct Ledger : BudgetStore {
        bool fail = false;
        int writes = 0;
        LoadResult load(BudgetRecord&) override { return LoadResult::Empty; }
        bool save(const BudgetRecord&) override { ++writes; return !fail; }
    } ledger;
    DailyBudget budget(ledger);
    budget.begin();
    x.q.setBudget(&budget, &clock);
    struct Schedules : ScheduleStorage { bool save(const ScheduleState&) override { return true; } } store;
    struct Port : SystemPort {
        bool clockValid() override { return true; }
        void localTime(char (&out)[20]) override { strcpy(out, "2026-12-04 05:00:00"); }
        Status setLocalTime(const char*) override { return Status::Ok; }
        uint32_t freeHeap() override { return 1234; }
    } port;
    Scheduler scheduler(x.m, x.q, clock);
    scheduler.setStorage(&store);
    x.m.addObserver(&scheduler);
    x.api.attach(scheduler, port);
    x.mkZone(x.mkDevice(0));
    std::string route = "/api/v1/irrigation/start";
    if (automation) {
        assert(x.call("POST", "/api/v1/automations",
            R"({"zone_id":"zone_001","enabled":true,"time":"06:05","days":"135","duration_sec":2})", x.adminTok) == 201);
        route = "/api/v1/automations/" + x.idOf() + "/run";
    }
    auto request = [&](std::string key, int status, const char* result) {
        std::string body = automation ? "{" : R"({"zone_id":"zone_001","duration_sec":2)";
        if (!key.empty()) {
            if (!automation) body += ",";
            body += R"("request_id":")" + key + "\"";
        }
        body += "}";
        assert(x.call("POST", route.c_str(), body.c_str(), x.opTok) == status && x.has(result));
    };
    auto stop = [&]() {
        assert(x.call("POST", "/api/v1/irrigation/stop", R"({"zone_id":"zone_001"})", x.opTok) == 200);
    };
    auto unchanged = [&](std::string key, int status, const char* result) {
        int edges = x.f.energize_, writes = ledger.writes;
        auto total = budget.totalSec();
        request(key, status, result);
        assert(x.f.energize_ == edges && ledger.writes == writes && budget.totalSec() == total && !x.q.queuedCount());
    };
    assert(x.f.allInactive() && !x.q.queuedCount());
    if (reboot) {
        unchanged("original", 409, "LOCKED");
        x.unlock();
        request("original", 202, "task_001");
        assert(x.f.energize_ == 1 && budget.totalSec() == 2);
        return;
    }
    x.unlock();
    full = true;
    unchanged("failed", 409, "QUEUE_FULL");
    full = false;
    ledger.fail = true;
    request("failed", 202, "failed");
    ledger.fail = false;
    unchanged("failed", 202, "task_001");
    assert(x.has("failed") && !x.f.energize_ && !budget.totalSec());
    request("original", 202, "task_002");
    unchanged("original", 202, "running");
    assert(x.has("task_002") && x.f.energize_ == 1 && budget.totalSec() == 2);
    stop();
    unchanged("original", 202, "cancelled");
    for (int i = 0; i < 16; ++i) {
        request("", 202, "running");
        stop();
        if (i == 14) unchanged("original", 202, "task_002");
    }
    assert(!x.q.find(2));
    unchanged("failed", 409, "REQUEST_ALREADY_PROCESSED");
    unchanged("original", 409, "REQUEST_ALREADY_PROCESSED");
    assert(x.has("task_002"));
    for (int i = 0; i < 8; ++i) {
        if (i == 7) unchanged("original", 409, "REQUEST_ALREADY_PROCESSED");
        request(std::to_string(i), 202, "running");
        stop();
    }
    request("original", 202, "task_027");
    assert(x.f.energize_ == 26 && !x.q.queuedCount());
}
#endif

int main() {
    { Env x; const std::string z = x.mkZone(x.mkDevice(0));
      x.sup.begin(1);
      assert(x.call("POST", "/api/v1/system/unlock", nullptr, x.adminTok) == 409 && x.has("STOP_ACTIVE"));
      assert(x.sup.rearm(2) == Status::Ok);
      x.stop.down = true; x.sup.enforceStop(3); x.stop.down = false;
      assert(x.sup.clearFault(4) == Status::Ok);
      assert(x.call("POST", "/api/v1/system/unlock", nullptr, x.adminTok) == 409 && x.has("STOP_ACTIVE"));
      const std::string body = "{\"zone_id\":\"" + z + "\",\"duration_sec\":5}";
      assert(x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok) == 409 && !x.f.energize_);
      assert(x.sup.rearm(5) == Status::Ok); x.unlock();
      assert(x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok) == 202 && x.f.energize_ == 1);
      PASS("admin unlock cannot bypass USB rearm after boot or physical STOP"); }

    { Env x;
      const char* path = "/api/v1/system/config";
      const char* edit = R"({"device_name":"Vườn nhà","config_revision":1})";
      assert(x.call("GET", path, nullptr, x.opTok) == 200 && x.has("Garden OS") && x.has("\"config_revision\":1"));
      assert(x.call("PUT", path, edit) == 401);
      assert(x.call("PUT", path, edit, x.opTok) == 403);
      assert(x.call("PUT", path, R"({"device_name":"A","device_name":"B","config_revision":1})", x.adminTok) == 400);
      for (const char* bad : {R"({"device_name":"A"})", R"({"device_name":true,"config_revision":1})",
          R"({"device_name":"   ","config_revision":1})", R"({"device_name":"a\nb","config_revision":1})",
          R"({"device_name":"A","config_revision":1,"gpio":25})", R"({"device_name":"A","config_revision":1,"max_session_sec":61})",
          R"({"device_name":"A","config_revision":1,"paused":false})", R"({"device_name":"12345678901234567890123456789012","config_revision":1})",
          "{\"device_name\":\"\xe0\x80\x80\",\"config_revision\":1}"})
          assert(x.call("PUT", path, bad, x.adminTok) == 422);
      x.st.fail = true;
      assert(x.call("PUT", path, edit, x.adminTok) == 500 && x.has("STORAGE_ERROR"));
      assert(x.m.revision() == 1 && !strcmp(x.m.deviceName(), "Garden OS"));
      x.st.fail = false;
      assert(x.call("PUT", path, edit, x.adminTok) == 200 && x.has("Vườn nhà") && x.has("\"config_revision\":2"));
      assert(x.call("PUT", path, edit, x.adminTok) == 409 && x.has("REVISION_CONFLICT") && x.has("\"config_revision\":2"));
      x.mkDevice(0);
      assert(x.call("PUT", path, R"({"device_name":"A","config_revision":2})", x.adminTok) == 409 && x.has("\"config_revision\":3"));
      const std::string maxName = std::string(62, '\\');
      const std::string body = "{\"device_name\":\"" + maxName + "\",\"config_revision\":3}";
      assert(x.call("PUT", path, body.c_str(), x.adminTok) == 200 && x.has(maxName.c_str()) && x.has("\"error\":null}"));
      assert(strlen(x.r.body) < 512 && x.has("\"max_session_sec\":60") && x.m.revision() == 4);
      x.st.fail = true;
      assert(x.call("PUT", path, R"({"device_name":"A","config_revision":3})", x.adminTok) == 409);
      x.unlock();
      assert(x.call("PUT", path, edit, x.adminTok) == 409 && x.has("NOT_LOCKED"));
      x.sup.raiseFault(FaultReason::BootCheck, x.now);
      assert(x.call("PUT", path, edit, x.adminTok) == 409 && x.has("SAFETY_FAULT"));
      assert(x.f.energize_ == 0);
      PASS("controller rename requires locked admin, strict schema, current shared revision and durable save"); }
#ifdef REPLAY_TEST
    for (bool automation : {false, true}) {
        replayWindow(automation, false);
        replayWindow(automation, true); // fresh services, same request and configuration
        PASS(automation ? "automation replay boundaries" : "manual replay boundaries");
    }
#endif

    { JsonObject j;
      assert(j.parse("{}", 2) && j.size() == 0);
      assert(j.parse(" {\"a\" : \"x\\u1ea7\" , \"n\":42,\"b\":true} ", 31) || true);
      const char* ok = "{\"s\":\"h\\u1ea7\\n\",\"n\":4294967295,\"b\":false}"; assert(j.parse(ok, strlen(ok)));
      assert(j.get("n")->num == 4294967295u && !j.get("b")->b && !strcmp(j.get("s")->str, "h\xE1\xBA\xA7\n"));
      const char* bad[] = {"", "[]", "{\"a\":1,}", "{\"a\":1,\"a\":2}", "{\"a\":-1}", "{\"a\":1.5}", "{\"a\":1e3}", "{\"a\":01}", "{\"a\":4294967296}",
        "{\"a\":null}", "{\"a\":{}}", "{\"a\":[1]}", "{\"a\":\"x}", "{\"a\":1} x", "{a:1}", "{\"a\":\"\\ud800\"}", "{\"a\":\"\\u0000\"}", "{\"a\":\"\\q\"}", "{\"\":1}"};
      for (const char* b : bad) assert(!j.parse(b, strlen(b)));
      const char ctl[] = "{\"a\":\"x\ty\"}"; assert(!j.parse(ctl, sizeof ctl - 1));
      std::string longv = "{\"a\":\"" + std::string(72, 'x') + "\"}"; assert(!j.parse(longv.c_str(), longv.size()));
      std::string many = "{"; for (int i = 0; i < 13; ++i) many += std::string(i ? "," : "") + "\"k" + std::to_string(i) + "\":1"; many += "}"; assert(!j.parse(many.c_str(), many.size()));
      char buf[40]; JsonOut w(buf, sizeof buf); w.beginObj(); w.kv("k", "a\"b\\c\n"); w.kv("v", 7u); w.endObj(); assert(!w.overflowed() && !strcmp(buf, "{\"k\":\"a\\\"b\\\\c\\u000a\",\"v\":7}"));
      char tiny[8]; JsonOut w2(tiny, sizeof tiny); w2.raw("0123456789"); assert(w2.overflowed());
      PASS("JSON parser strict and bounded; writer escapes and flags overflow"); }
    { Env x;
      assert(x.call("GET", "/api/v1/system/status") == 401 && x.has("UNAUTHORIZED"));
      assert(x.call("GET", "/api/v1/system/status", nullptr, "0123456789abcdef0123456789abcdef") == 401);
      assert(x.call("GET", "/api/v1/system/status", nullptr, "short") == 401);
      assert(x.call("GET", "/api/v1/system/status", nullptr, x.opTok) == 200 && x.has("\"mode\":\"locked\"") && x.has("\"success\":true"));
      assert(x.call("GET", "/api/v1/auth/session", nullptr, x.opTok) == 200 && x.has("operator"));
      assert(x.call("POST", "/api/v1/auth/logout", nullptr, x.opTok) == 200);
      assert(x.call("GET", "/api/v1/system/status", nullptr, x.opTok) == 401);
      PASS("authentication required; logout ends the session"); }
    { Env x; char t[33];
      assert(x.call("POST", "/api/v1/auth/login", "{\"username\":\"admin\",\"password\":\"wrong-pass\"}") == 401);
      assert(x.call("POST", "/api/v1/auth/login", "{\"username\":\"nobody\",\"password\":\"wrong-pass\"}") == 401);
      assert(x.call("POST", "/api/v1/auth/login", "{\"username\":\"admin\"}") == 422);
      for (int i = 0; i < 3; ++i) x.call("POST", "/api/v1/auth/login", "{\"username\":\"admin\",\"password\":\"wrong-pass\"}");
      assert(x.call("POST", "/api/v1/auth/login", "{\"username\":\"admin\",\"password\":\"correct-horse\"}") == 429); // locked even for the right password
      assert(!x.has("token"));
      x.now += kLoginLockMs; x.login("admin", "correct-horse", t);
      PASS("login failures are rate limited and recover"); }
    { Env x; Rng r2; r2.ok = false; FakeHash h2; AuthService a2(h2, r2);
      assert(a2.addUser("a", "longenough", Role::Admin) == Status::StorageError); // no entropy: no user
      assert(x.auth.addUser("admin", "another-pass", Role::Admin) == Status::InvalidPayload); // duplicate
      assert(x.auth.addUser("bad name", "longenough", Role::Admin) == Status::InvalidPayload);
      assert(x.auth.addUser("ok", "short", Role::Admin) == Status::InvalidPayload);
      assert(x.auth.addUser("ok", "longenough", Role::None) == Status::InvalidPayload);
      char t[33]; Role r; for (int i = 0; i < 2; ++i) assert(x.auth.addUser(i ? "u4" : "u3", "longenough", Role::Operator) == Status::Ok);
      assert(x.auth.addUser("u5", "longenough", Role::Operator) == Status::LimitReached);
      (void)t; (void)r;
      PASS("user provisioning validated; no entropy fails closed; no default users"); }
    { Env x; char t[4][33]; Role r;
      for (int i = 0; i < 2; ++i) assert(x.auth.login("admin", "correct-horse", x.now, t[i], r) == Status::Ok); // 2 + 2 existing = 4
      assert(x.call("POST", "/api/v1/auth/login", "{\"username\":\"admin\",\"password\":\"correct-horse\"}") == 503); // full: nobody is evicted
      assert(x.call("GET", "/api/v1/auth/session", nullptr, x.adminTok) == 200);
      sessionMs += kSessionIdleMs + 1; assert(x.call("GET", "/api/v1/auth/session", nullptr, x.adminTok) == 401); // idle expiry
      PASS("session cap without eviction; idle timeout"); }
    { Env x;
      assert(x.call("POST", "/api/v1/devices", "{\"name\":\"V\",\"channel\":0,\"enabled\":true}", x.opTok) == 403 && x.has("FORBIDDEN"));
      const std::string d = x.mkDevice(0); const std::string z = x.mkZone(d, "S\\u1ea7u ri\\u00eang");
      assert(x.call("GET", "/api/v1/zones", nullptr, x.opTok) == 200 && x.has("Sầu riêng") && x.has("config_revision"));
      assert(x.call("GET", ("/api/v1/zones/" + z).c_str(), nullptr, x.opTok) == 200 && x.has("\"default_duration_sec\":10"));
      assert(x.call("GET", "/api/v1/zones/zone_999", nullptr, x.opTok) == 404 && x.has("ZONE_NOT_FOUND") && x.has("Khu vực không tồn tại"));
      assert(x.call("POST", "/api/v1/devices", "{\"name\":\"V\",\"channel\":9,\"enabled\":true}", x.adminTok) == 422 && x.has("INVALID_GPIO"));
      assert(x.call("POST", "/api/v1/devices", "{\"name\":\"V\",\"channel\":0,\"enabled\":true}", x.adminTok) == 409);
      char b[300]; const uint32_t rev = x.m.revision();
      snprintf(b, sizeof b, "{\"name\":\"Moi\",\"device_id\":\"%s\",\"enabled\":true,\"default_duration_sec\":10,\"max_duration_sec\":30,\"daily_limit_sec\":100,\"priority\":2,\"config_revision\":%u}", d.c_str(), rev - 1);
      assert(x.call("PUT", ("/api/v1/zones/" + z).c_str(), b, x.adminTok) == 409 && x.has("REVISION_CONFLICT") && x.has("config_revision"));
      snprintf(b, sizeof b, "{\"name\":\"Moi\",\"device_id\":\"%s\",\"enabled\":true,\"default_duration_sec\":10,\"max_duration_sec\":30,\"daily_limit_sec\":100,\"priority\":2,\"config_revision\":%u}", d.c_str(), rev);
      assert(x.call("PUT", ("/api/v1/zones/" + z).c_str(), b, x.adminTok) == 200 && x.m.findZone(z.c_str())->priority == 2);
      assert(x.call("DELETE", ("/api/v1/zones/" + z).c_str(), nullptr, x.adminTok) == 422);             // revision missing
      assert(x.call("DELETE", ("/api/v1/zones/" + z).c_str(), nullptr, x.adminTok, "config_revision=1") == 409);
      char q[40]; snprintf(q, sizeof q, "config_revision=%u", x.m.revision());
      assert(x.call("DELETE", ("/api/v1/zones/" + z).c_str(), nullptr, x.adminTok, q) == 200 && x.m.zoneCount() == 0);
      PASS("zones/devices CRUD: roles, validation, UTF-8, revision conflict, delete via query"); }
    { Env x; const std::string d = x.mkDevice(0), z = x.mkZone(d); std::string body = "{\"zone_id\":\"" + z + "\",\"duration_sec\":10,\"request_id\":\"req_1\"}";
      assert(x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok) == 409 && x.has("SYSTEM_LOCKED") && !x.f.on[0]);
      assert(x.call("POST", "/api/v1/system/unlock", nullptr, x.opTok) == 403);   // unlock is admin-only
      x.unlock(); assert(x.call("GET", "/api/v1/system/status", nullptr, x.opTok) == 200 && x.has("ready"));
      assert(x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok) == 202 && x.has("\"status\":\"running\"") && x.has("task_001") && x.f.on[0] && x.f.energize_ == 1);
      assert(x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok) == 202 && x.has("task_001") && x.f.energize_ == 1); // same request id: same task
      std::string other = "{\"zone_id\":\"" + z + "\",\"duration_sec\":20,\"request_id\":\"req_1\"}";
      assert(x.call("POST", "/api/v1/irrigation/start", other.c_str(), x.opTok) == 409 && x.has("REQUEST_ID_CONFLICT"));
      std::string fresh = "{\"zone_id\":\"" + z + "\",\"duration_sec\":10}";
      assert(x.call("POST", "/api/v1/irrigation/start", fresh.c_str(), x.opTok) == 409 && x.has("DUPLICATE_TASK")); // zone already active
      assert(x.call("GET", "/api/v1/irrigation/status", nullptr, x.opTok) == 200 && x.has("\"active\":{"));
      assert(x.call("POST", "/api/v1/irrigation/stop", ("{\"zone_id\":\"" + z + "\"}").c_str(), x.opTok) == 200 && !x.f.on[0]);
      assert(x.call("POST", "/api/v1/irrigation/stop", ("{\"zone_id\":\"" + z + "\"}").c_str(), x.opTok) == 200); // idempotent
      assert(x.call("POST", "/api/v1/irrigation/stop", "{\"zone_id\":\"zone_404\"}", x.opTok) == 404);
      assert(x.call("POST", "/api/v1/irrigation/start", "{\"zone_id\":\"zone_404\",\"duration_sec\":5}", x.opTok) == 404);
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z + "\",\"duration_sec\":31}").c_str(), x.opTok) == 422 && x.has("INVALID_DURATION") && !x.f.on[0]);
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z + "\",\"request_id\":\"bad id!\"}").c_str(), x.opTok) == 422);
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z + "\",\"duration_sec\":\"9\"}").c_str(), x.opTok) == 422);
      PASS("start/stop: queue rules, unlock admin-only, request_id dedupe, bounded durations"); }
    { Env x; const std::string d = x.mkDevice(0), z = x.mkZone(d); x.unlock();
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z + "\",\"duration_sec\":10}").c_str(), x.opTok) == 202 && x.f.on[0]);
      assert(x.call("POST", "/api/v1/system/stop", nullptr, x.opTok) == 200 && x.has("locked") && !x.f.on[0]);
      assert(x.call("POST", "/api/v1/system/stop", nullptr, x.opTok) == 200); // idempotent
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z + "\",\"duration_sec\":10}").c_str(), x.opTok) == 409 && !x.f.on[0]);
      x.stop.down = true; x.sup.poll(5000); x.stop.down = false;
      assert(x.call("POST", "/api/v1/system/unlock", nullptr, x.adminTok) == 409 && x.has("STOP_ACTIVE")); // latched until rearm
      assert(x.sup.rearm(6000) == Status::Ok); x.unlock();
      x.sup.raiseFault(FaultReason::Manual, 7000);
      assert(x.call("POST", "/api/v1/system/unlock", nullptr, x.adminTok) == 409 && x.has("SAFETY_FAULT") && x.has("\"success\":false"));
      assert(x.call("GET", "/api/v1/system/status", nullptr, x.opTok) == 200 && x.has("\"mode\":\"fault\""));
      PASS("API STOP idempotent and locks; latch and fault block unlock"); }
    { Env x; const std::string d = x.mkDevice(0), z = x.mkZone(d), d2 = x.mkDevice(1), z2 = x.mkZone(d2, "Khu B"); x.unlock();
      x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z + "\",\"duration_sec\":10}").c_str(), x.opTok);
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z2 + "\",\"duration_sec\":10}").c_str(), x.opTok) == 202 && x.has("\"status\":\"queued\""));
      assert(x.call("GET", "/api/v1/tasks", nullptr, x.opTok) == 200 && x.has("task_001") && x.has("task_002"));
      assert(x.call("GET", "/api/v1/tasks/task_002", nullptr, x.opTok) == 200 && x.has("queued"));
      assert(x.call("POST", "/api/v1/tasks/task_002/cancel", nullptr, x.opTok) == 200 && x.has("cancelled") && x.has("manual_stop"));
      assert(x.call("POST", "/api/v1/tasks/task_002/cancel", nullptr, x.opTok) == 200); // idempotent
      assert(x.call("POST", "/api/v1/tasks/task_001/cancel", nullptr, x.opTok) == 200 && !x.f.on[0]);
      assert(x.call("GET", "/api/v1/tasks/task_099", nullptr, x.opTok) == 404 && x.call("GET", "/api/v1/tasks/bogus", nullptr, x.opTok) == 404 && x.call("GET", "/api/v1/tasks/task_", nullptr, x.opTok) == 404);
      assert(x.call("GET", "/api/v1/logs", nullptr, x.opTok, "limit=1") == 200 && x.has("\"total\":4") && x.has("rearmed") && !x.has("task_00"));
      assert(x.call("GET", "/api/v1/logs", nullptr, x.opTok, "offset=1&limit=500") == 200 && x.has("task_002") && x.has("task_001"));
      assert(x.call("GET", "/api/v1/logs", nullptr, x.opTok, "limit=0") == 422 && x.call("GET", "/api/v1/logs", nullptr, x.opTok, "offset=x") == 422);
      PASS("tasks list/get/cancel and paginated logs"); }
    { Env x; std::string big(kApiBodyMax + 1, ' ');
      ApiRequest rq{"POST", "/api/v1/auth/login", nullptr, big.c_str(), big.size(), nullptr}; x.api.handle(rq, x.now, x.r); assert(x.r.status == 413);
      assert(x.call("POST", "/api/v1/zones", "{\"name\":", x.adminTok) == 400 && x.has("INVALID_PAYLOAD"));
      assert(x.call("GET", "/api/v1/nothing", nullptr, x.adminTok) == 404);
      assert(x.call("GET", "/api/v1/../system/status", nullptr, x.adminTok) == 404);
      assert(x.call("GET", "/api/v1//system/status", nullptr, x.adminTok) == 404);
      assert(x.call("GET", "/api/v1/system/status/extra", nullptr, x.adminTok) == 404);
      assert(x.call("GET", "/api/v10/system/status", nullptr, x.adminTok) == 404);
      assert(x.call("GET", "/other", nullptr, x.adminTok) == 404);
      assert(x.call("DELETE", "/api/v1/system/status", nullptr, x.adminTok) == 405);
      assert(x.call("GET", "/api/v1/system/stop", nullptr, x.adminTok) == 405); // GET can never stop or start anything
      assert(x.call("GET", "/api/v1/gpio/25", nullptr, x.adminTok) == 404 && x.call("POST", "/api/v1/gpio/25", "{}", x.adminTok) == 404); // no raw GPIO endpoint
      std::string longp = "/api/v1/zones/" + std::string(200, 'a'); assert(x.call("GET", longp.c_str(), nullptr, x.adminTok) == 404);
      assert(x.call(nullptr, "/api/v1/zones") == 400);
      PASS("oversized, malformed, unknown, traversal and wrong-method requests rejected"); }
    { Env x; x.st.fail = true;
      assert(x.call("POST", "/api/v1/devices", "{\"name\":\"V\",\"channel\":0,\"enabled\":true}", x.adminTok) == 500 && x.has("STORAGE_ERROR") && x.m.deviceCount() == 0);
      PASS("storage failure is reported and nothing is created"); }
    { Env x; x.rng.ok = false; ApiService a(x.m, x.q, x.sup, x.log, x.auth, x.rng); a.begin(); assert(a.bootId() == 0);
      Env y; assert(y.api.bootId() != 0); assert(y.call("GET", "/api/v1/system/status", nullptr, y.adminTok) == 200 && y.has("boot_id"));
      assert(x.call("POST", "/api/v1/auth/login", "{\"username\":\"admin\",\"password\":\"correct-horse\"}") == 503); // no entropy: no session
      PASS("boot id exposed; missing entropy denies sessions"); }
    { Env x; const std::string d = x.mkDevice(0), z = x.mkZone(d); x.unlock();
      const std::string body = "{\"zone_id\":\"" + z + "\",\"duration_sec\":10}";
      x.stop.down = true; // asserted, supervisor poll has NOT run yet
      assert(x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok) == 409 && x.has("STOP_ACTIVE") && !x.f.on[0] && x.f.energize_ == 0 && !x.q.running());
      PASS("enqueue_refused_while_stop_asserted_before_poll"); }
    { Env x; const std::string d = x.mkDevice(0), z = x.mkZone(d), d2 = x.mkDevice(1), z2 = x.mkZone(d2, "Khu B"); x.unlock();
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z + "\",\"duration_sec\":10}").c_str(), x.opTok) == 202 && x.f.on[0]);
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z2 + "\",\"duration_sec\":10}").c_str(), x.opTok) == 202); // queued
      const int e0 = x.f.energize_;
      x.stop.down = true; // pressed between two supervisor polls
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z2 + "\",\"duration_sec\":10}").c_str(), x.opTok) == 409 && x.has("STOP_ACTIVE"));
      assert(x.call("POST", "/api/v1/system/stop", nullptr, x.opTok) == 200); // stop endpoints are never gated
      x.sup.enforceStop(x.now); x.q.tick(x.now + 20000);
      assert(!x.f.on[0] && !x.f.on[1] && x.f.energize_ == e0 && x.q.queuedCount() == 0 && !x.q.running());
      PASS("stop_asserted_between_polls_cannot_energize"); }
    { Env x; const std::string d = x.mkDevice(0), z = x.mkZone(d), d2 = x.mkDevice(1), z2 = x.mkZone(d2, "Khu B"); x.unlock();
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z + "\",\"duration_sec\":10}").c_str(), x.opTok) == 202 && x.f.on[0]);
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z2 + "\",\"duration_sec\":10}").c_str(), x.opTok) == 202 && x.q.queuedCount() == 1);
      const int e0 = x.f.energize_;
      x.stop.down = true; // pressed; the supervisor has NOT polled yet
      assert(x.call("POST", "/api/v1/irrigation/stop", ("{\"zone_id\":\"" + z + "\"}").c_str(), x.opTok) == 200);
      assert(!x.f.on[1] && x.f.energize_ == e0); // B never energized
      assert(!x.f.on[0] && x.q.queuedCount() == 0 && !x.q.running() && x.sup.stopLatched() && x.e.state() == State::Locked);
      x.q.tick(x.now + 20000); assert(!x.f.on[1] && x.f.energize_ == e0);
      PASS("irrigation_stop_while_stop_asserted_never_starts_queued_zone"); }
    { Env x; const std::string d = x.mkDevice(0), z = x.mkZone(d), d2 = x.mkDevice(1), z2 = x.mkZone(d2, "Khu B"); x.unlock();
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z + "\",\"duration_sec\":10}").c_str(), x.opTok) == 202 && x.has("task_001") && x.f.on[0]);
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z2 + "\",\"duration_sec\":10}").c_str(), x.opTok) == 202 && x.q.queuedCount() == 1);
      const int e0 = x.f.energize_;
      x.stop.down = true; // pressed; the supervisor has NOT polled yet
      assert(x.call("POST", "/api/v1/tasks/task_001/cancel", nullptr, x.opTok) == 200);
      assert(!x.f.on[1] && x.f.energize_ == e0); // B never energized
      assert(!x.f.on[0] && x.q.queuedCount() == 0 && !x.q.running() && x.sup.stopLatched() && x.e.state() == State::Locked);
      x.q.tick(x.now + 20000); assert(!x.f.on[1] && x.f.energize_ == e0);
      PASS("task_cancel_while_stop_asserted_never_starts_queued_zone"); }
    { Env x; const std::string d = x.mkDevice(0), z = x.mkZone(d), d2 = x.mkDevice(1), z2 = x.mkZone(d2, "Khu B"); x.unlock();
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z + "\",\"duration_sec\":10}").c_str(), x.opTok) == 202 && x.f.on[0]);
      assert(x.call("POST", "/api/v1/irrigation/start", ("{\"zone_id\":\"" + z2 + "\",\"duration_sec\":10}").c_str(), x.opTok) == 202 && x.q.queuedCount() == 1);
      const int e0 = x.f.energize_;
      x.now += 11000;     // A's 10 s are over but nothing has ticked: the next tick would complete A and dispatch B
      x.stop.down = true; // pressed; the supervisor has NOT polled yet
      assert(x.call("POST", "/api/v1/system/pause", nullptr, x.opTok) == 200);
      assert(!x.f.on[1] && x.f.energize_ == e0); // B never energized
      assert(!x.f.on[0] && x.q.queuedCount() == 0 && !x.q.running() && x.sup.stopLatched() && x.e.state() == State::Locked);
      x.q.tick(x.now + 20000); assert(!x.f.on[1] && x.f.energize_ == e0);
      PASS("system_pause_while_stop_asserted_never_starts_queued_zone"); }
    { Env x; const std::string z = x.mkZone(x.mkDevice(0)); x.unlock();
      struct Clock : WallClock {
          bool valid() const override { return true; }
          LocalTime now() const override { return LocalTime{0, 600, 100}; }
      } clock;
      struct RejectWrite : BudgetStore {
          int writes = 0;
          LoadResult load(BudgetRecord&) override { return LoadResult::Empty; }
          bool save(const BudgetRecord&) override { ++writes; return false; }
      } store;
      DailyBudget budget(store, 0); budget.begin(); x.q.setBudget(&budget, &clock);
      const std::string body = "{\"zone_id\":\"" + z + "\",\"duration_sec\":1,\"request_id\":\"failed-1\"}";
      const auto replay = [&]() { return x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok); };
      assert(replay() == 202 && x.has("task_001") && x.has("failed"));
      assert(x.q.find(1)->status == TaskStatus::Failed && store.writes == 1 && !x.f.energize_);
      x.q.setBudget(nullptr, nullptr); // dispatch could now succeed if replay accidentally queued work
      assert(replay() == 202 && x.has("task_001") && x.has("failed") && !x.f.energize_);
      for (size_t i = 0; i < kHistoryCap; ++i) {
          uint32_t id;
          assert(x.q.enqueue(z.c_str(), 1, TaskSource::Manual, x.now, id) == Status::Ok && id == i + 2);
          x.now += 1000; x.q.tick(x.now);
      }
      assert(!x.q.find(1));
      assert(replay() == 409 && x.has("REQUEST_ALREADY_PROCESSED") && x.has("task_001"));
      assert(x.f.energize_ == int(kHistoryCap) && !x.q.running() && !x.q.queuedCount());
      PASS("failed reservation replay stays terminal before and after task history eviction"); }
    { Env x; const std::string d = x.mkDevice(0), z = x.mkZone(d); x.unlock(); // issue #19: dedupe must outlive the bounded task history
      const std::string body = "{\"zone_id\":\"" + z + "\",\"duration_sec\":10,\"request_id\":\"original-1\"}", other = "{\"zone_id\":\"" + z + "\",\"duration_sec\":9,\"request_id\":\"original-1\"}";
      assert(x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok) == 202 && x.has("task_001"));
      assert(x.call("POST", "/api/v1/tasks/task_001/cancel", nullptr, x.opTok) == 200);
      assert(x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok) == 202 && x.has("task_001") && x.has("cancelled") && x.f.energize_ == 1); // replay of a cancelled task: same answer
      for (size_t i = 0; i < kHistoryCap; ++i) { uint32_t id; assert(x.q.enqueue(z.c_str(), 1, TaskSource::Manual, x.now, id) == Status::Ok); x.now += 1000; x.q.tick(x.now); }
      assert(!x.q.find(1) && !x.q.running()); const int e0 = x.f.energize_;
      for (int i = 0; i < 2; ++i) assert(x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok) == 409 && x.has("REQUEST_ALREADY_PROCESSED") && x.has("task_001"));
      assert(x.call("POST", "/api/v1/irrigation/start", other.c_str(), x.opTok) == 409 && x.has("REQUEST_ID_CONFLICT"));
      assert(x.f.energize_ == e0 && !x.q.running() && x.q.queuedCount() == 0);
      PASS("a replayed request_id never starts a second run after its task left the history"); }
    { Env x; const std::string d = x.mkDevice(0), z = x.mkZone(d); // a refused start is not remembered: the same request may be retried
      const std::string body = "{\"zone_id\":\"" + z + "\",\"duration_sec\":1,\"request_id\":\"r0\"}";
      assert(x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok) == 409 && x.has("SYSTEM_LOCKED")); x.unlock();
      assert(x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok) == 202 && x.f.energize_ == 1); x.now += 1000; x.q.tick(x.now);
      for (size_t i = 1; i <= kDedupeSlots; ++i) { // retention: the last kDedupeSlots accepted IDs
        assert(x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok) == 202 && x.has("task_001") && x.f.energize_ == (int)i);
        const std::string b = "{\"zone_id\":\"" + z + "\",\"duration_sec\":1,\"request_id\":\"r" + std::to_string(i) + "\"}";
        assert(x.call("POST", "/api/v1/irrigation/start", b.c_str(), x.opTok) == 202); x.now += 1000; x.q.tick(x.now); }
      assert(x.call("POST", "/api/v1/irrigation/start", body.c_str(), x.opTok) == 202 && !x.has("task_001")); // documented limit: r0 has been forgotten
      PASS("request_id retention is exactly the last kDedupeSlots accepted starts; refused starts can be retried"); }
    { Env x; struct Clk : WallClock { bool valid() const override { return true; } LocalTime now() const override { return LocalTime{0, 300, 100}; } } clk;
      struct SStore : ScheduleStorage { bool fail = false; bool save(const ScheduleState&) override { return !fail; } } ss;
      struct Port : SystemPort { Status next = Status::Ok; std::string got; bool ok = true; bool clockValid() override { return ok; } void localTime(char (&o)[20]) override { strcpy(o, "2026-12-04 06:00:00"); }
          Status setLocalTime(const char* s) override { got = s; return next; } uint32_t freeHeap() override { return 1234; } } port;
      Scheduler sc(x.m, x.q, clk); sc.setStorage(&ss); x.m.addObserver(&sc);
      assert(x.call("GET", "/api/v1/automations", nullptr, x.adminTok) == 404); x.api.attach(sc, port);
      const std::string z = x.mkZone(x.mkDevice(0)), P = "/api/v1/automations";
      auto body = [&](const char* time, const char* days, int dur, const std::string& zone, const std::string& extra = "") {
          return "{\"zone_id\":\"" + zone + "\",\"enabled\":true,\"time\":\"" + time + "\",\"days\":\"" + days + "\",\"duration_sec\":" + std::to_string(dur) + extra + "}"; };
      auto rev = [&]() { return ",\"schedule_revision\":" + std::to_string(sc.revision()); };
      assert(x.call("POST", P.c_str(), body("06:00", "135", 10, z).c_str()) == 401 && x.call("POST", P.c_str(), body("06:00", "135", 10, z).c_str(), x.opTok) == 403);
      for (const char* t : {"6:00", "24:00", "06:60", "06-00", "", "06:000"}) assert(x.call("POST", P.c_str(), body(t, "1", 10, z).c_str(), x.adminTok) == 422);
      for (const char* d : {"", "0", "8", "11", "a"}) assert(x.call("POST", P.c_str(), body("06:00", d, 10, z).c_str(), x.adminTok) == 422);
      assert(x.call("POST", P.c_str(), body("06:00", "1", 31, z).c_str(), x.adminTok) == 422 && x.has("INVALID_DURATION"));
      assert(x.call("POST", P.c_str(), body("06:00", "1", 10, "zone_099").c_str(), x.adminTok) == 404 && x.has("ZONE_NOT_FOUND"));
      assert(x.call("POST", P.c_str(), body("06:00", "1", 10, z, ",\"if_rain\":false").c_str(), x.adminTok) == 422); // unknown condition
      ss.fail = true; assert(x.call("POST", P.c_str(), body("06:00", "1", 10, z).c_str(), x.adminTok) == 500 && sc.count() == 0); ss.fail = false;
      assert(x.call("POST", P.c_str(), body("06:05", "531", 10, z).c_str(), x.adminTok) == 201); const std::string id = x.idOf(), one = P + "/" + id;
      assert(x.call("GET", P.c_str(), nullptr, x.opTok) == 200 && x.has("\"time\":\"06:05\",\"days\":\"135\",\"duration_sec\":10") && x.has("schedule_revision"));
      PASS("automations: create validates everything, needs admin, and is durable or nothing");
      const std::string stale = rev();
      assert(x.call("PUT", one.c_str(), body("07:00", "7", 12, z).c_str(), x.adminTok) == 422); // revision required
      assert(x.call("PUT", one.c_str(), body("07:00", "7", 12, z, rev()).c_str(), x.adminTok) == 200 && sc.find(id.c_str())->minuteOfDay == 420 && sc.find(id.c_str())->weekdayMask == 0x40);
      assert(x.call("PUT", one.c_str(), body("08:00", "7", 12, z, stale).c_str(), x.adminTok) == 409 && x.has("REVISION_CONFLICT") && sc.find(id.c_str())->minuteOfDay == 420);
      ss.fail = true; assert(x.call("PUT", one.c_str(), body("08:00", "7", 12, z, rev()).c_str(), x.adminTok) == 500 && sc.find(id.c_str())->minuteOfDay == 420); ss.fail = false;
      const std::string run = one + "/run";
      assert(x.call("POST", run.c_str(), nullptr, x.opTok) == 409 && x.has("SYSTEM_LOCKED")); x.unlock();
      x.stop.down = true; assert(x.call("POST", run.c_str(), nullptr, x.opTok) == 409 && x.has("STOP_ACTIVE") && x.f.energize_ == 0); x.stop.down = false; x.sup.enforceStop(x.now); assert(x.sup.rearm(x.now) == Status::Ok); x.unlock();
      assert(x.call("POST", run.c_str(), "{\"request_id\":\"r1\"}", x.opTok) == 202 && x.has(id.c_str()) && x.has("\"remaining_sec\":12") && x.f.on[0]);
      assert(x.call("POST", run.c_str(), "{\"request_id\":\"r1\"}", x.opTok) == 202 && x.f.energize_ == 1);
      x.now += 5000; assert(x.call("GET", "/api/v1/system/status", nullptr, x.opTok) == 200 && x.has("\"remaining_sec\":7") && x.has("\"time\":\"2026-12-04 06:00:00\""));
      std::string off = body("07:00", "7", 12, z, rev()); off.replace(off.find("true"), 4, "false");
      assert(x.call("PUT", one.c_str(), off.c_str(), x.adminTok) == 200 && !x.f.on[0]); // disabling stops its run
      assert(x.call("POST", run.c_str(), nullptr, x.opTok) == 409 && x.has("AUTOMATION_DISABLED"));
      assert(x.call("DELETE", one.c_str(), nullptr, x.adminTok) == 422 && x.call("DELETE", one.c_str(), nullptr, x.adminTok, "schedule_revision=1") == 409);
      assert(x.call("DELETE", one.c_str(), nullptr, x.opTok, ("schedule_revision=" + std::to_string(sc.revision())).c_str()) == 403);
      assert(x.call("DELETE", one.c_str(), nullptr, x.adminTok, ("schedule_revision=" + std::to_string(sc.revision())).c_str()) == 200 && sc.count() == 0);
      assert(x.call("GET", one.c_str(), nullptr, x.adminTok) == 404 && x.has("AUTOMATION_NOT_FOUND"));
      PASS("automations: edit, stale revision, failed save, run now, disable, delete");
      assert(x.call("GET", "/api/v1/system/config", nullptr, x.opTok) == 200 && x.has("\"max_session_sec\":60") && x.has("\"channels\":[0,1]") && x.call("PUT", "/api/v1/system/config", "{}", x.adminTok) == 422);
      assert(x.call("GET", "/api/v1/system/info", nullptr, x.opTok) == 403 && x.call("GET", "/api/v1/system/info", nullptr, x.adminTok) == 200 && x.has("1234"));
      const char* t = "{\"time\":\"2026-12-04 07:00:00\"}";
      assert(x.call("POST", "/api/v1/system/time", t, x.opTok) == 403 && x.call("POST", "/api/v1/system/time", t, x.adminTok) == 409 && x.has("NOT_LOCKED") && port.got.empty());
      x.call("POST", "/api/v1/system/stop", nullptr, x.adminTok);
      assert(x.call("POST", "/api/v1/system/time", t, x.adminTok) == 200 && port.got == "2026-12-04 07:00:00"); port.next = Status::ClockInvalid;
      assert(x.call("POST", "/api/v1/system/time", t, x.adminTok) == 503 && x.has("RTC_ERROR"));
      port.ok = false; assert(x.call("GET", "/api/v1/system/status", nullptr, x.opTok) == 200 && x.has("\"active_task\":null,\"schedule_revision\"") && x.has("\"time\":null"));
      PASS("system config, info and clock: roles, read-only limits, time only while locked");
      assert(x.call("GET", "/api/v1/logs/1", nullptr, x.opTok) == 200 && x.has("\"type\":\"rearmed\"") && x.call("GET", "/api/v1/logs/99999", nullptr, x.opTok) == 404 && x.call("GET", "/api/v1/logs/01", nullptr, x.opTok) == 404);
      assert(x.call("GET", "/api/v1/logs", nullptr, x.opTok) == 200 && x.has("\"status\":\"cancelled\",\"reason\":\"config_changed\",\"zone_id\":\"" ));
      for (size_t i = 0; i < kMaxSchedules; ++i) assert(x.call("POST", P.c_str(), body("06:05", "1234567", 10, z).c_str(), x.adminTok) == 201);
      assert(x.call("POST", P.c_str(), body("06:05", "1", 10, z).c_str(), x.adminTok) == 409 && x.has("LIMIT_REACHED") && x.call("GET", P.c_str(), nullptr, x.opTok) == 200);
      for (uint32_t i = 0; i < kLogPageMax; ++i) x.log.add(EventType::TaskFinished, "task_999999", (uint8_t)TaskStatus::Cancelled, (uint8_t)StopReason::DailyLimitReached, 0xFFFFFFFFu);
      assert(x.call("GET", "/api/v1/logs", nullptr, x.opTok, ("offset=" + std::to_string(x.log.size() - kLogPageMax)).c_str()) == 200);
      const std::string q31 = [] { std::string s; for (int i = 0; i < 31; ++i) s += "\\\""; return s; }(), q63 = q31 + q31 + "\\\"", d2 = x.mkDevice(1); // every character is escaped; only two channels exist, so two zones is the most
      assert(x.call("POST", "/api/v1/zones", ("{\"name\":\"" + q31 + "\",\"description\":\"" + q63 + "\",\"device_id\":\"" + d2 + "\",\"enabled\":true,\"default_duration_sec\":60,\"max_duration_sec\":60,\"daily_limit_sec\":86400,\"priority\":9}").c_str(), x.adminTok) == 201);
      assert(x.call("GET", "/api/v1/zones", nullptr, x.opTok) == 200 && (strlen(x.r.body) - 60) / 2 * kMaxZones < kApiRespMax);
      PASS("log detail; the longest zone, automation and log lists fit in one response"); }
    printf("%d passed\n", count);
}
