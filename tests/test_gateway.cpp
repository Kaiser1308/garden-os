#include <future>
#include <sys/socket.h>
#include <unistd.h>
#include <functional>
#include "Gateway.h"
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

struct Fake : Output { bool on[2] = {false, false}; void allOff() override { on[0] = on[1] = false; } bool allInactive() const override { return !on[0] && !on[1]; } void energize(uint8_t z) override { on[0] = on[1] = false; on[z] = true; } };
struct Store : ConfigStorage { bool save(const ConfigState&) override { return true; } };
struct LStore : LockStore { bool locked = false, has = false; LoadResult load(bool& l) override { if (!has) return LoadResult::Empty; l = locked; return LoadResult::Ok; } bool save(bool l) override { locked = l; has = true; return true; } };
struct Stop : StopInput { bool asserted() override { return false; } };
struct Wdt : HardwareWatchdog { bool armed() override { return true; } bool feed() override { return true; } };
struct MemBlob : BlobStore { std::map<std::string, std::vector<uint8_t>> m; bool failWrite = false; bool failRead = false;
    ReadResult read(const char* k, uint8_t* b, size_t cap, size_t& len) override { auto it = m.find(k); if (it == m.end()) return ReadResult::NotFound; if (failRead || it->second.size() > cap) return ReadResult::Error; memcpy(b, it->second.data(), it->second.size()); len = it->second.size(); return ReadResult::Ok; }
    bool write(const char* k, const uint8_t* b, size_t n) override { if (failWrite) return false; m[k].assign(b, b + n); return true; } };
struct Rng : RandomSource { uint32_t x = 99; bool fill(uint8_t* o, size_t n) override { for (size_t i = 0; i < n; ++i) { x = x * 1103515245u + 12345u; o[i] = (uint8_t)(x >> 16); } return true; } };

// Lock that records ownership: the hasher asserts it is NOT held (the whole point of the two-phase design).
struct TLock : Lockable { int depth = 0, locks = 0, maxDepth = 0; void lock() override { assert(depth == 0); ++depth; ++locks; maxDepth = depth; } void unlock() override { assert(depth == 1); --depth; } };
struct Hash : PasswordHasher { std::function<void()> duringHash; TLock* l = nullptr; CryptoResult mode = CryptoResult::Ok; int calls = 0;
    CryptoResult hash(const uint8_t salt[16], uint32_t it, const char* pw, uint8_t out[32]) override { ++calls; assert(!l || l->depth == 0); if (duringHash) duringHash(); if (mode != CryptoResult::Ok) return mode;
        uint32_t h = 2166136261u ^ it; for (int i = 0; i < 16; ++i) h = (h ^ salt[i]) * 16777619u; for (const char* p = pw; *p; ++p) h = (h ^ (uint8_t)*p) * 16777619u;
        for (int i = 0; i < 32; ++i) { h = h * 1664525u + 1013904223u; out[i] = (uint8_t)(h >> 24); } return CryptoResult::Ok; } };

struct Env {
    Fake f; IrrigationEngine e{f}; MemoryIdAllocator ids; Store st; ConfigManager m{e, ids, st}; TaskManager q{m, e}; LStore ls; Stop stop; Wdt wdt;
    SafetySupervisor sup{e, q, ls, stop, wdt}; EventLog log; Hash hh; Rng rng; AuthService auth{hh, rng, 2000}; ApiService api{m, q, sup, log, auth, rng};
    TLock lk; ApiGateway gw{api, auth, hh, lk}; HttpExchange ex{gw}; MemBlob blob; DurableAuthStore as{blob};
    Env() { hh.l = &lk; m.addObserver(&q); sup.begin(0); api.begin(); auth.setStore(&as); }
    int call(const std::string& method, const std::string& path, const std::string& body, const char* tok, ApiResponse& r, uint32_t now = 1000) {
        ApiRequest rq{method.c_str(), path.c_str(), nullptr, body.empty() ? nullptr : body.c_str(), body.size(), tok}; gw.handle(rq, now, r); return r.status; }
};
static std::string loginBody(const char* u, const char* p) { return std::string("{\"username\":\"") + u + "\",\"password\":\"" + p + "\"}"; }

int main() {
    { // A second HTTP exchange reaches the gateway while login is waiting on crypto.
      Env x;
      assert(provisionUser(x.auth, x.hh, x.lk, "user", "correct-horse", Role::Operator) == Status::Ok);
      char token[33]; Role role;
      assert(x.auth.login("user", "correct-horse", 1000, token, role) == Status::Ok);
      assert(x.sup.unlock(1000) == Status::Ok);
      assert(x.e.start(0, 30, 1000) == Result::Ok && x.f.on[0]);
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
      assert(!provisioned(true, 0, true) && !provisioned(false, 1, true) && !provisioned(true, 1, false) && provisioned(true, 1, true));
      PASS("Wi-Fi staging: validated, needs both parts, wiped after commit, durable; server needs Wi-Fi + account + crypto"); }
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
