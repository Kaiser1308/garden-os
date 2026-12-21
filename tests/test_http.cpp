#include "Http.h"
#include <cassert>
#include <cstdio>
#include <string>
using namespace garden;
struct Fake : Output { bool on[2] = {false, false};
    void allOff() override { on[0] = on[1] = false; } bool allInactive() const override { return !on[0] && !on[1]; }
    void energize(uint8_t z) override { on[0] = on[1] = false; on[z] = true; } };
struct Store : ConfigStorage { bool save(const ConfigState&) override { return true; } };
struct LStore : LockStore { bool locked = false, has = false;
    LoadResult load(bool& l) override { if (!has) return LoadResult::Empty; l = locked; return LoadResult::Ok; }
    bool save(bool l) override { locked = l; has = true; return true; } };
struct Stop : StopInput { bool asserted() override { return false; } };
struct Wdt : HardwareWatchdog { bool armed() override { return true; } bool feed() override { return true; } };
struct FakeHash : PasswordHasher { CryptoResult mode = CryptoResult::Ok; CryptoResult hash(const uint8_t salt[16], uint32_t, const char* pw, uint8_t out[32]) override { if (mode != CryptoResult::Ok) return mode; // TEST ONLY
    uint32_t h = 2166136261u; for (int i = 0; i < 16; ++i) h = (h ^ salt[i]) * 16777619u; for (const char* p = pw; *p; ++p) h = (h ^ (uint8_t)*p) * 16777619u;
    for (int i = 0; i < 32; ++i) { h = h * 1664525u + 1013904223u; out[i] = (uint8_t)(h >> 24); } return CryptoResult::Ok; } };
struct Rng : RandomSource { uint32_t x = 99; bool fill(uint8_t* o, size_t n) override { for (size_t i = 0; i < n; ++i) { x = x * 1103515245u + 12345u; o[i] = (uint8_t)(x >> 16); } return true; } };
struct Env {
    Fake f; IrrigationEngine e{f}; MemoryIdAllocator ids; Store st; ConfigManager m{e, ids, st};
    TaskManager q{m, e}; LStore ls; Stop stop; Wdt wdt; SafetySupervisor sup{e, q, ls, stop, wdt};
    EventLog log; FakeHash hh; Rng rng; AuthService auth{hh, rng}; ApiService api{m, q, sup, log, auth, rng};
    HttpExchange ex{api};
    Env() { m.addObserver(&q); sup.begin(0); assert(sup.rearm(0) == Status::Ok); api.begin(); assert(auth.addUser("admin", "correct-horse", Role::Admin) == Status::Ok); }
    std::string run(const std::string& raw, uint32_t now = 2000) { // whole request in one chunk
        ex.begin(now); ex.feed(reinterpret_cast<const uint8_t*>(raw.data()), raw.size(), now); assert(ex.ready()); return std::string(ex.response(), ex.responseLen()); }
};
static int count = 0;
#define PASS(name) do { ++count; printf("PASS %s\n", name); } while (0)
static HttpRequestParser P;
static HttpState parse(const std::string& raw, uint32_t now = 0, size_t chunk = 0) {
    P.reset(now);
    if (!chunk) chunk = raw.size() ? raw.size() : 1;
    for (size_t i = 0; i < raw.size(); i += chunk) P.feed(reinterpret_cast<const uint8_t*>(raw.data()) + i, std::min(chunk, raw.size() - i), now);
    return P.state();
}
static int status(const std::string& resp) { return atoi(resp.c_str() + 9); }

int main() {
    { const std::string payload(kApiBodyMax, 'z');
      const std::string post = "POST /api/v1/test?q=1 HTTP/1.1\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(payload.size()) + "\r\n\r\n" + payload;
      for (size_t chunk : {size_t(1), size_t(256), post.size()}) {
          assert(parse(post, 0, chunk) == HttpState::Done && P.bodyLen() == payload.size());
          assert(payload == P.body() && !strcmp(P.path(), "/api/v1/test") && !strcmp(P.query(), "q=1"));
      }
      assert(parse("GET / HTTP/1.1\r\n\r\n") == HttpState::Done && P.body()[0] == 0);
      PASS("maximum body survives header reuse and the next empty request clears it"); }
    { Env x; static const char page[] = "<p>vườn</p>"; const std::string get = "GET / HTTP/1.1\r\n\r\n";
      assert(status(x.run(get)) == 404 && x.ex.tailLen() == 0); // no page built in
      x.ex.setPage(page, sizeof page - 1);
      const std::string r = x.run(get);
      assert(status(r) == 200 && r.find("text/html") != std::string::npos && r.find("Content-Length: " + std::to_string(sizeof page - 1) + "\r\n") != std::string::npos && r.find("Content-Security-Policy") != std::string::npos);
      assert(r.compare(r.size() - 4, 4, "\r\n\r\n") == 0 && std::string(x.ex.tail(), x.ex.tailLen()) == page);
      assert(status(x.run("GET /api/v1/zones HTTP/1.1\r\n\r\n")) == 401 && x.ex.tailLen() == 0);
      assert(status(x.run("DELETE / HTTP/1.1\r\n\r\n")) == 404 && x.ex.tailLen() == 0);
      PASS("the web page answers only GET /; the API still needs a login"); }
    { const std::string g = "GET /api/v1/logs?offset=1&limit=5 HTTP/1.1\r\nHost: garden.local\r\nAuthorization: Bearer 0123456789abcdef0123456789ABCDEF\r\nX-Other: a b \r\n\r\n";
      for (size_t chunk : {size_t(0), size_t(1), size_t(3), size_t(7)}) {
          assert(parse(g, 0, chunk) == HttpState::Done);
          assert(!strcmp(P.method(), "GET") && !strcmp(P.path(), "/api/v1/logs") && !strcmp(P.query(), "offset=1&limit=5") && P.bodyLen() == 0);
          assert(P.token() && !strcmp(P.token(), "0123456789abcdef0123456789ABCDEF"));
      }
      const std::string p = "POST /api/v1/irrigation/start HTTP/1.1\r\ncontent-length: 16\r\nContent-Type: application/json; charset=utf-8\r\n\r\n{\"zone_id\":\"z1\"}EXTRA-IGNORED";
      for (size_t chunk : {size_t(0), size_t(1), size_t(5)}) { assert(parse(p, 0, chunk) == HttpState::Done); assert(P.bodyLen() == 16 && !strncmp(P.body(), "{\"zone_id\":\"z1\"}", 16) && P.body()[16] == 0 && !P.query() && !P.token()); }
      assert(parse("GET /x HTTP/1.0\r\n\r\n") == HttpState::Done);
      for (const char* t : {"Bearer short", "Bearer 0123456789abcdef0123456789abcdeg", "Basic 0123456789abcdef0123456789abcdef", "Bearer  0123456789abcdef0123456789abcdef"}) {
          assert(parse(std::string("GET /x HTTP/1.1\r\nAuthorization: ") + t + "\r\n\r\n") == HttpState::Done && !P.token()); }
      PASS("parses requests at any chunking; query, body, bearer token (exact 32-hex shape only)"); }
    { struct C { std::string raw; int want; const char* why; };
      const std::string longPath(96, 'a'), longQuery(128, 'q');
      const C cases[] = {
        {"GET /x HTTP/1.1\nHost: a\n\n", 400, "bare LF"}, {"GET /x HTTP/1.1\r\nHost: a\rX\r\n\r\n", 400, "bare CR"},
        {"GET /x HTTP/2.0\r\n\r\n", 505, "version"}, {"GET /x FOO/1.1\r\n\r\n", 400, "not HTTP"}, {"GET /x\r\n\r\n", 400, "no version"},
        {"get /x HTTP/1.1\r\n\r\n", 400, "lowercase method"}, {"G3T /x HTTP/1.1\r\n\r\n", 400, "bad method token"},
        {"PATCH /x HTTP/1.1\r\n\r\n", 405, "PATCH"}, {"HEAD /x HTTP/1.1\r\n\r\n", 405, "HEAD"}, {"OPTIONS /x HTTP/1.1\r\n\r\n", 405, "OPTIONS"},
        {"GET x HTTP/1.1\r\n\r\n", 400, "target w/o slash"}, {"GET * HTTP/1.1\r\n\r\n", 400, "asterisk"}, {"GET /x#f HTTP/1.1\r\n\r\n", 400, "fragment"},
        {"GET /" + longPath + " HTTP/1.1\r\n\r\n", 414, "long path"}, {"GET /x?" + longQuery + " HTTP/1.1\r\n\r\n", 414, "long query"},
        {"GET /x HTTP/1.1\r\nA: b\r\n folded\r\n\r\n", 400, "folding"}, {"GET /x HTTP/1.1\r\nName : v\r\n\r\n", 400, "space before colon"},
        {"GET /x HTTP/1.1\r\nnocolon\r\n\r\n", 400, "no colon"}, {"GET /x HTTP/1.1\r\n: v\r\n\r\n", 400, "empty name"},
        {std::string("GET /x HTTP/1.1\r\nA: b") + '\0' + "c\r\n\r\n", 400, "NUL"},
        {"POST /x HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 1\r\nContent-Type: application/json\r\n\r\nx", 400, "duplicate CL"},
        {"POST /x HTTP/1.1\r\nContent-Length: 1x\r\n\r\n", 400, "non digit CL"}, {"POST /x HTTP/1.1\r\nContent-Length: -1\r\n\r\n", 400, "negative CL"},
        {"POST /x HTTP/1.1\r\nContent-Length: 99999999999\r\n\r\n", 400, "11-digit CL"}, {"POST /x HTTP/1.1\r\nContent-Length: 8193\r\nContent-Type: application/json\r\n\r\n", 413, "too large"},
        {"POST /x HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n", 501, "chunked"}, {"POST /x HTTP/1.1\r\nContent-Length: 0\r\nTransfer-Encoding: chunked\r\n\r\n", 501, "CL+TE"},
        {"POST /x HTTP/1.1\r\nExpect: 100-continue\r\nContent-Length: 1\r\nContent-Type: application/json\r\n\r\n", 417, "expect"},
        {"POST /x HTTP/1.1\r\nContent-Length: 2\r\n\r\n{}", 415, "no content-type"}, {"POST /x HTTP/1.1\r\nContent-Length: 2\r\nContent-Type: text/plain\r\n\r\n{}", 415, "text/plain"},
        {"POST /x HTTP/1.1\r\nContent-Length: 2\r\nContent-Type: application/jsonx\r\n\r\n{}", 415, "json prefix spoof"},
        {"POST /x HTTP/1.1\r\nContent-Length: 2\r\nContent-Type: application/json foo\r\n\r\n{}", 415, "json trailing token"},
        {"GET /x HTTP/1.1\r\nAuthorization: Bearer a\r\nAuthorization: Bearer b\r\n\r\n", 400, "duplicate auth"},
        {"GET /x HTTP/1.1\r\nX: " + std::string(kHttpHeadMax, 'a') + "\r\n\r\n", 431, "huge header"},
        {std::string(kHttpHeadMax + 10, 'A'), 414, "endless request line"},
      };
      for (const C& c : cases) { const HttpState s = parse(c.raw); if (s != HttpState::Error || P.errorStatus() != c.want) { printf("FAIL %s: state=%d err=%d want %d\n", c.why, (int)s, P.errorStatus(), c.want); assert(false); } }
      PASS("malformed / smuggling / oversized requests rejected with the right status"); }
    { P.reset(0); P.feed(reinterpret_cast<const uint8_t*>("GET /x HT"), 9, 0);
      assert(P.poll(1999) == HttpState::Head && P.poll(2000) == HttpState::Error && P.errorStatus() == 408);   // idle
      P.reset(0); for (uint32_t t = 0; t < 5000; t += 1500) P.feed(reinterpret_cast<const uint8_t*>("A"), 1, t);     // trickle (slowloris)
      assert(P.poll(5000) == HttpState::Error && P.errorStatus() == 408);
      P.reset(0); { const char* hb = "POST /x HTTP/1.1\r\nContent-Length: 10\r\nContent-Type: application/json\r\n\r\n12345"; P.feed(reinterpret_cast<const uint8_t*>(hb), strlen(hb), 10); }
      assert(P.state() == HttpState::Body && P.poll(2010) == HttpState::Error && P.errorStatus() == 408);          // half a body
      P.reset(4294966000u); P.feed(reinterpret_cast<const uint8_t*>("GET"), 3, 4294966000u);                       // millis() wrap
      assert(P.poll(4294966000u + 1000) == HttpState::Head && P.poll(4294966000u + 2000) == HttpState::Error);
      P.reset(0); P.feed(reinterpret_cast<const uint8_t*>("GET /x HTTP/1.1\r\n\r\n"), 20, 0); assert(P.state() == HttpState::Done && P.poll(999999) == HttpState::Done); // done stays done
      PASS("slow, trickling, half-body and wrapped-clock clients time out (408)"); }
    { Env x;
      const std::string body = "{\"username\":\"admin\",\"password\":\"correct-horse\"}";
      const std::string login = "POST /api/v1/auth/login HTTP/1.1\r\nHost: garden.local\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
      x.ex.begin(1000);
      for (size_t i = 0; i + 1 < login.size(); ++i) { assert(!x.ex.feed(reinterpret_cast<const uint8_t*>(login.data()) + i, 1, 1000)); } // not ready until complete
      assert(x.ex.feed(reinterpret_cast<const uint8_t*>(login.data()) + login.size() - 1, 1, 1000));
      std::string r(x.ex.response(), x.ex.responseLen());
      assert(r.rfind("HTTP/1.1 200 OK\r\n", 0) == 0 && r.find("Connection: close") != std::string::npos && r.find("Cache-Control: no-store") != std::string::npos);
      assert(r.find("Access-Control") == std::string::npos);                                   // no CORS: same-origin only
      const size_t hb = r.find("\r\n\r\n") + 4; const size_t cl = atoi(r.c_str() + r.find("Content-Length: ") + 16);
      assert(cl == r.size() - hb && r.find("\"success\":true", hb) != std::string::npos);      // exact Content-Length
      const size_t tp = r.find("\"token\":\"") + 9; const std::string token = r.substr(tp, 32);
      const std::string get = "GET /api/v1/system/status HTTP/1.1\r\nAuthorization: Bearer " + token + "\r\n\r\n";
      r = x.run(get, 2000); assert(status(r) == 200 && r.find("\"mode\":\"locked\"") != std::string::npos);
      assert(status(x.run("GET /api/v1/system/status HTTP/1.1\r\n\r\n")) == 401);
      { const std::string sr = x.run("POST /api/v1/system/stop HTTP/1.1\r\nAuthorization: Bearer " + token + "\r\n\r\n"); if (status(sr) != 200) printf("STOP RESP: %s\n", sr.c_str()); assert(status(sr) == 200); }           // empty POST body is fine
      assert(status(x.run("POST /api/v1/irrigation/start HTTP/1.1\r\nAuthorization: Bearer " + token + "\r\nContent-Type: application/json\r\nContent-Length: 3\r\n\r\n{x}")) == 400); // malformed JSON from the API layer
      r = x.run("PUT /api/v1/system/status HTTP/1.1\r\nAuthorization: Bearer " + token + "\r\n\r\n"); assert(status(r) == 405 || status(r) == 404);
      r = x.run("PATCH /api/v1/zones HTTP/1.1\r\n\r\n"); assert(status(r) == 405 && r.find("Allow: GET, POST, PUT, DELETE") != std::string::npos && r.find("METHOD_NOT_ALLOWED") != std::string::npos);
      r = x.run("GET /x HTTP/1.1\r\nX: " + std::string(2000, 'a') + "\r\n\r\n"); assert(status(r) == 431 && r.find("\"success\":false") != std::string::npos && r.find("Tiêu đề quá lớn") != std::string::npos);
      x.ex.begin(0); assert(!x.ex.poll(1999) && x.ex.poll(2000)); r.assign(x.ex.response(), x.ex.responseLen()); assert(status(r) == 408);
      x.ex.begin(0); const char* g = "GET /api/v1/system/status HTTP/1.1\r\n\r\n"; assert(x.ex.feed(reinterpret_cast<const uint8_t*>(g), strlen(g), 0));
      const size_t len = x.ex.responseLen(); assert(x.ex.feed(reinterpret_cast<const uint8_t*>("GARBAGE"), 7, 1) && x.ex.responseLen() == len); // one response per connection
      PASS("end to end: login, bearer auth, 401/405/408/431 envelopes, exact Content-Length, no CORS"); }
    { char tiny[40]; assert(httpFormat(200, "{}", 2, tiny, sizeof tiny) == 0);
      char big[512]; const size_t n = httpFormat(202, "{\"a\":1}", 7, big, sizeof big); assert(n > 0 && strstr(big, "202 Accepted") && !strcmp(big + n - 7, "{\"a\":1}"));
      assert(!strcmp(httpReason(409), "Conflict") && !strcmp(httpReason(999), "Error"));
      PASS("response formatter is bounded and reports overflow"); }
    { uint32_t s = 12345; auto rnd = [&]() { s = s * 1664525u + 1013904223u; return s >> 16; };
      const char* seeds[] = {"GET /api/v1/zones HTTP/1.1\r\nHost: a\r\n\r\n", "POST /api/v1/auth/login HTTP/1.1\r\nContent-Length: 5\r\nContent-Type: application/json\r\n\r\nhello"};
      Env x; int done = 0, err = 0, pending = 0;
      for (int it = 0; it < 3000; ++it) {
          std::string raw;
          if (it % 3 == 0) { const int n = rnd() % 300; for (int i = 0; i < n; ++i) raw += static_cast<char>(rnd()); }                // pure noise
          else { raw = seeds[rnd() % 2]; const int muts = 1 + rnd() % 4; for (int k = 0; k < muts && !raw.empty(); ++k) { const size_t at = rnd() % raw.size(); if (rnd() % 2) raw[at] = static_cast<char>(rnd()); else raw.erase(at, 1 + rnd() % 3); } }
          x.ex.begin(0); size_t pos = 0; while (pos < raw.size()) { const size_t c = 1 + rnd() % 17; const size_t k = std::min(c, raw.size() - pos); x.ex.feed(reinterpret_cast<const uint8_t*>(raw.data()) + pos, k, 0); pos += k; }
          if (x.ex.ready()) { const int st = status(std::string(x.ex.response(), x.ex.responseLen())); assert(st >= 200 && st < 600); ++(st < 400 ? done : err); } else { ++pending; assert(x.ex.poll(5000)); }
      }
      assert(done + err + pending == 3000 && !x.f.on[0] && !x.f.on[1]);
      PASS("3000 fuzzed requests: no crash, always a bounded answer or a timeout, outputs untouched"); }
    printf("%d passed\n", count);
}
