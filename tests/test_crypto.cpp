#include "Crypto.h"
#include <openssl/evp.h>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
using namespace garden;
static int count = 0;
#define PASS(name) do { ++count; printf("PASS %s\n", name); } while (0)

// Independent reference backend (OpenSSL). The firmware uses mbedTLS behind the same interface.
struct SslBackend : Pbkdf2Backend {
    bool fail = false, zeros = false, flip = false; int calls = 0;
    bool derive(const uint8_t* pw, size_t pl, const uint8_t* s, size_t sl, uint32_t it, uint8_t* out, size_t ol) override {
        ++calls; if (fail) return false; if (zeros) { memset(out, 0, ol); return true; }
        if (PKCS5_PBKDF2_HMAC(reinterpret_cast<const char*>(pw), (int)pl, s, (int)sl, (int)it, EVP_sha256(), (int)ol, out) != 1) return false;
        if (flip) { out[5] ^= 1; }
        return true; }
};
static std::string hex(const uint8_t* d, size_t n) { static const char* H = "0123456789abcdef"; std::string s; for (size_t i = 0; i < n; ++i) { s += H[d[i] >> 4]; s += H[d[i] & 15]; } return s; }

struct RecHasher : PasswordHasher {                     // records parameters; deterministic, TEST ONLY
    CryptoResult mode = CryptoResult::Ok; std::vector<uint32_t> iters; std::vector<std::string> salts;
    CryptoResult hash(const uint8_t salt[16], uint32_t it, const char* pw, uint8_t out[32]) override {
        iters.push_back(it); salts.push_back(hex(salt, 16)); if (mode != CryptoResult::Ok) return mode;
        uint32_t h = 2166136261u ^ it; for (int i = 0; i < 16; ++i) h = (h ^ salt[i]) * 16777619u; for (const char* p = pw; *p; ++p) h = (h ^ (uint8_t)*p) * 16777619u;
        for (int i = 0; i < 32; ++i) { h = h * 1664525u + 1013904223u; out[i] = (uint8_t)(h >> 24); } return CryptoResult::Ok; } };
struct SeqRng : RandomSource { uint8_t c = 1; bool ok = true; bool fill(uint8_t* o, size_t n) override { if (!ok) return false; for (size_t i = 0; i < n; ++i) o[i] = c++ * 37u + 11; return true; } };

struct FakeRunner : JobRunner {
    enum Mode { Inline, Refuse, Never, Late } mode = Inline; HashJob* last = nullptr; PasswordHasher* inner = nullptr; int starts = 0;
    bool start(HashJob& j, PasswordHasher& in) override { if (mode == Refuse) return false; ++starts; last = &j; inner = &in;
        if (mode == Inline || mode == Late) { finish(); }
        return true; }
    void finish() { WorkerSlot slot; assert(slot.submit(*last, *inner)); slot.run(); }
    bool waitDone(HashJob& j, uint32_t) override { return mode != Late && j.done.load(std::memory_order_acquire); } };
struct Guard : ContextGuard { bool ok = true; int asked = 0; bool allowed() override { ++asked; return ok; } };

struct Raw : RawEntropy {
    bool isReady = true, readOk = true; uint32_t s = 0x2545F491u; size_t total = 0; std::vector<size_t> reads; int mode = 0; // 0 good, 1 constant, 2 biased
    bool ready() override { return isReady; }
    bool read(uint8_t* o, size_t n) override { if (!readOk) return false; reads.push_back(n); total += n;
        for (size_t i = 0; i < n; ++i) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; o[i] = (uint8_t)(s >> 8);
            if (mode == 1) { o[i] = 0x42; }
            if (mode == 2 && (total + i) % 6 == 0) { o[i] = 0x55; } }
        return true; } };
struct Drbg : DrbgBackend { bool seedOk = true, genOk = true; std::vector<size_t> seeds; uint8_t ctr = 0; size_t seedBytes[1] = {0};
    bool seed(const uint8_t*, size_t n) override { if (!seedOk) return false; seeds.push_back(n); return true; }
    bool generate(uint8_t* o, size_t n) override { if (!genOk) return false; for (size_t i = 0; i < n; ++i) o[i] = ++ctr; return true; } };

int main() {
    { // known-answer tests, full 32 bytes (published PBKDF2-HMAC-SHA256 vectors; cross-checked with python hashlib)
      struct K { const char* pw; const char* salt; uint32_t c; const char* want; };
      const K ks[] = {
        {"password", "salt", 1, "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b"},
        {"password", "salt", 2, "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43"},
        {"password", "salt", 4096, "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a"},
        {"passwordPASSWORDpassword", "saltSALTsaltSALTsaltSALTsaltSALTsalt", 4096, "348c89dbcbd32b2f32d814b8116e84cf2b17347ebc1800181c4e2a1fb8dd53e1"}};
      SslBackend b; for (const K& k : ks) { uint8_t o[32]; assert(b.derive((const uint8_t*)k.pw, strlen(k.pw), (const uint8_t*)k.salt, strlen(k.salt), k.c, o, 32)); assert(hex(o, 32) == k.want); }
      assert(pbkdf2SelfTest(b));
      SslBackend bad; bad.flip = true; assert(!pbkdf2SelfTest(bad)); bad.flip = false; bad.zeros = true; assert(!pbkdf2SelfTest(bad)); bad.zeros = false; bad.fail = true; assert(!pbkdf2SelfTest(bad));
      PASS("PBKDF2-HMAC-SHA256 known answers; self-test passes on a good backend and fails on corrupt/zero/failing ones"); }
    { SslBackend b; Pbkdf2Hasher h(b); uint8_t salt[16]; for (int i = 0; i < 16; ++i) salt[i] = (uint8_t)(i * 7 + 1);
      uint8_t o[32], ref[32];
      assert(h.hash(salt, kPbkdf2MinIterations, "correct horse", o) == CryptoResult::Ok);
      assert(PKCS5_PBKDF2_HMAC("correct horse", 13, salt, 16, (int)kPbkdf2MinIterations, EVP_sha256(), 32, ref) == 1 && !memcmp(o, ref, 32));
      uint8_t o2[32]; assert(h.hash(salt, kPbkdf2MinIterations + 1, "correct horse", o2) == CryptoResult::Ok && memcmp(o, o2, 32));  // iteration count is part of the hash
      salt[0] ^= 1; assert(h.hash(salt, kPbkdf2MinIterations, "correct horse", o2) == CryptoResult::Ok && memcmp(o, o2, 32));          // salt is part of the hash
      int calls = b.calls;
      assert(h.hash(salt, kPbkdf2MinIterations - 1, "correct horse", o) == CryptoResult::Failed);
      assert(h.hash(salt, kPbkdf2MaxIterations + 1, "correct horse", o) == CryptoResult::Failed);
      assert(h.hash(salt, 0, "correct horse", o) == CryptoResult::Failed);
      assert(h.hash(salt, kPbkdf2MinIterations, "", o) == CryptoResult::Failed && h.hash(salt, kPbkdf2MinIterations, nullptr, o) == CryptoResult::Failed);
      assert(h.hash(nullptr, kPbkdf2MinIterations, "x", o) == CryptoResult::Failed);
      assert(h.hash(salt, kPbkdf2MinIterations, std::string(kPasswordMax + 1, 'a').c_str(), o) == CryptoResult::Failed && b.calls == calls);  // rejected before reaching the backend
      b.fail = true; memset(o, 0xAA, 32); assert(h.hash(salt, kPbkdf2MinIterations, "x", o) == CryptoResult::Failed); for (int i = 0; i < 32; ++i) assert(o[i] == 0); // failure leaves no partial hash
      b.fail = false; b.zeros = true; assert(h.hash(salt, kPbkdf2MinIterations, "x", o) == CryptoResult::Failed);
      PASS("hasher enforces iteration/length bounds, rejects before the backend, never returns partial or all-zero hashes"); }
    { RecHasher h; SeqRng r; AuthService a(h, r, 12345);
      assert(a.addUser("alice", "passw0rd-one", Role::Admin) == Status::Ok && a.addUser("bob", "passw0rd-one", Role::Operator) == Status::Ok);
      assert(h.salts.size() == 2 && h.salts[0] != h.salts[1]);                               // unique salt per account, same password
      assert(h.iters[0] == 12345 && h.iters[1] == 12345);                                    // configured, versioned iteration count
      char tok[33]; Role role; assert(a.login("alice", "passw0rd-one", 100, tok, role) == Status::Ok && role == Role::Admin);
      assert(h.iters.back() == 12345 && h.salts.back() == h.salts[0]);                       // login re-derives with the stored salt and iterations
      assert(strlen(tok) == 32); for (int i = 0; i < 32; ++i) assert(isxdigit((unsigned char)tok[i]));
      assert(a.login("alice", "wrong-password", 200, tok, role) == Status::InvalidPayload);
      PASS("unique 16-byte salt per account, stored iteration count, 128-bit hex session tokens"); }
    { RecHasher h; SeqRng r; AuthService a(h, r);
      h.mode = CryptoResult::Failed; assert(a.addUser("alice", "passw0rd-one", Role::Admin) == Status::StorageError && a.userCount() == 0);
      h.mode = CryptoResult::Busy; assert(a.addUser("alice", "passw0rd-one", Role::Admin) == Status::Busy && a.userCount() == 0);
      h.mode = CryptoResult::Ok; assert(a.addUser("alice", "passw0rd-one", Role::Admin) == Status::Ok);
      char tok[33]; Role role;
      for (int i = 0; i < 12; ++i) { h.mode = i % 2 ? CryptoResult::Busy : CryptoResult::Failed;
          const Status s = a.login("alice", "passw0rd-one", 1000 + i, tok, role); assert(s == (i % 2 ? Status::Busy : Status::StorageError)); assert(a.check(tok, 1000) == Role::None); }
      h.mode = CryptoResult::Ok; assert(a.login("alice", "passw0rd-one", 2000, tok, role) == Status::Ok);   // crypto failures never counted as bad passwords: no lockout
      h.mode = CryptoResult::Failed; assert(a.login("nobody", "whatever-pw", 2001, tok, role) == Status::StorageError);   // unknown user: same failure path
      r.ok = false; h.mode = CryptoResult::Ok; assert(a.login("alice", "passw0rd-one", 2002, tok, role) == Status::StorageError);   // no entropy: no session
      assert(a.addUser("carol", "passw0rd-two", Role::Operator) == Status::StorageError && a.userCount() == 1);
      PASS("hash failure / busy / no entropy propagate explicitly: nothing created, no session, no false lockout"); }
    { RecHasher inner; FakeRunner run; Guard g; IsolatedHasher h(inner, run, g, 100); uint8_t salt[16] = {1}, o[32];
      g.ok = false; assert(h.hash(salt, 5000, "passw0rd", o) == CryptoResult::Failed && run.starts == 0 && inner.iters.empty()); g.ok = true;  // refused on the safety loop task
      assert(h.hash(salt, 5000, "passw0rd", o) == CryptoResult::Ok && run.starts == 1 && inner.iters.size() == 1);
      for (size_t i = 0; i < sizeof run.last->password; ++i) assert(run.last->password[i] == 0);                // password copy wiped
      for (int i = 0; i < 32; ++i) assert(run.last->out[i] == 0);
      inner.mode = CryptoResult::Failed; assert(h.hash(salt, 5000, "passw0rd", o) == CryptoResult::Failed); inner.mode = CryptoResult::Ok;
      run.mode = FakeRunner::Refuse; assert(h.hash(salt, 5000, "passw0rd", o) == CryptoResult::Busy);
      auto discarded = [&] {
          assert(run.last->done && run.last->result == CryptoResult::Failed);
          for (char c : run.last->password) assert(!c);
          for (uint8_t b : run.last->out) assert(!b);
          for (uint8_t b : o) assert(!b);
      };
      run.mode = FakeRunner::Late; // worker finished just before timeout was reported
      assert(h.hash(salt, 5000, "passw0rd", o) == CryptoResult::Failed);
      discarded();
      run.mode = FakeRunner::Never; assert(h.hash(salt, 5000, "passw0rd", o) == CryptoResult::Failed);           // timeout
      assert(h.hash(salt, 5000, "other-pw-1", o) == CryptoResult::Busy);                                         // worker still occupied: no queueing
      run.mode = FakeRunner::Inline; run.finish(); discarded();                                                                 // the stuck job finally completes; its result is discarded
      assert(h.hash(salt, 5000, "passw0rd", o) == CryptoResult::Ok);
      assert(h.hash(salt, 5000, "", o) == CryptoResult::Failed);
      PASS("isolated hasher: refused on the loop task, one job at a time (Busy, never queued), timeouts fail closed, wipes secrets"); }
    { EntropyHealth e; uint8_t z[8] = {1,2,3,4,5,6,7,8}; assert(e.feed(z, 8));
      EntropyHealth c; std::vector<uint8_t> k(100, 0x42); assert(!c.feed(k.data(), k.size()) && c.failed() && !c.feed(z, 8));          // stuck source, sticky
      EntropyHealth r; uint8_t five[5] = {9,9,9,9,9}; assert(r.feed(five, 5)); uint8_t one = 9; assert(!r.feed(&one, 1));              // 6th identical byte
      EntropyHealth p; std::vector<uint8_t> b; for (int i = 0; i < 512; ++i) b.push_back(i % 5 == 0 ? 0x55 : (uint8_t)(i * 31 + 7 + (i & 1))); // ~20% one value, no long runs
      assert(!p.feed(b.data(), b.size()));
      EntropyHealth g; uint32_t s = 7; std::vector<uint8_t> good(200000); for (auto& x : good) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; x = (uint8_t)(s >> 9); }
      assert(g.feed(good.data(), good.size()));                                                                                        // no false alarm on a healthy stream
      PASS("health tests: stuck, repeating and heavily biased sources are rejected; a healthy stream is not"); }
    { Raw raw; Drbg d; ConditionedRandom rnd(raw, d); uint8_t o[16];
      raw.isReady = false; memset(o, 0xAA, 16); assert(!rnd.fill(o, 16)); for (int i = 0; i < 16; ++i) assert(o[i] == 0); assert(raw.total == 0 && rnd.healthy());   // no true-entropy source: fail closed, nothing read
      raw.isReady = true; assert(rnd.fill(o, 16) && raw.reads.size() == 1 && raw.reads[0] == ConditionedRandom::kStartupBytes && d.seeds.size() == 1 && d.seeds[0] == ConditionedRandom::kSeedBytes);
      for (uint32_t i = 1; i < ConditionedRandom::kReseedEvery; ++i) assert(rnd.fill(o, 16));
      assert(d.seeds.size() == 1); assert(rnd.fill(o, 16) && d.seeds.size() == 2 && raw.reads.back() == ConditionedRandom::kSeedBytes);   // periodic reseed with fresh raw samples
      assert(!rnd.fill(o, 0) && !rnd.fill(o, 1025) && !rnd.fill(nullptr, 4));
      PASS("random source: fail closed without entropy source, startup window, periodic reseed, argument bounds"); }
    { Raw raw; Drbg d; ConditionedRandom rnd(raw, d); uint8_t o[16];
      raw.mode = 1; assert(!rnd.fill(o, 16) && !rnd.healthy()); raw.mode = 0; assert(!rnd.fill(o, 16));                                   // stuck source: sticky failure
      Raw r2; Drbg d2; ConditionedRandom q(r2, d2); r2.mode = 2; assert(!q.fill(o, 16));                                               // biased source
      Raw r3; Drbg d3; ConditionedRandom s(r3, d3); r3.readOk = false; assert(!s.fill(o, 16)); r3.readOk = true; assert(s.fill(o, 16));  // read error is transient
      Raw r4; Drbg d4; ConditionedRandom t(r4, d4); d4.seedOk = false; assert(!t.fill(o, 16)); d4.seedOk = true; assert(t.fill(o, 16)); d4.genOk = false; memset(o, 0xAA, 16); assert(!t.fill(o, 16)); assert(o[0] == 0);
      Raw r5; Drbg d5; ConditionedRandom u(r5, d5); assert(u.fill(o, 16)); r5.isReady = false; assert(!u.fill(o, 16)); r5.isReady = true; assert(u.fill(o, 16));   // RF/noise source switched off and on again
      PASS("entropy failure injection: stuck/biased/read/seed/generate/not-ready all fail closed with zeroed output"); }
    { struct Echo : PasswordHasher { CryptoResult hash(const uint8_t salt[16], uint32_t, const char*, uint8_t out[32]) override { memcpy(out, salt, 16); return CryptoResult::Ok; } } echo;
      // issue #20: several tasks submit hash jobs and function jobs at once; every accepted job runs exactly once, for its own submitter
      WorkerSlot slot; std::atomic<bool> stop(false); std::atomic<int> accepted(0), lost(0), wrong(0);
      std::thread worker([&] { while (!stop) { slot.run(); std::this_thread::yield(); } });
      std::vector<std::thread> ts;
      for (int t = 0; t < 4; ++t) ts.emplace_back([&, t] {
          for (int i = 0; i < 20000 && !lost; ++i) {
              const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
              if (t % 2) { // static: a lost job may still be touched after this thread gave up on it
                  static std::atomic<int> ran[4]; ran[t] = 0;
                  if (!slot.submit([](void* p) { ++*static_cast<std::atomic<int>*>(p); }, &ran[t])) continue;
                  ++accepted; while (!ran[t]) { if (std::chrono::steady_clock::now() > end) { ++lost; break; } std::this_thread::yield(); }
                  if (ran[t] > 1) ++wrong;
              } else {
                  static HashJob jobs[4]; HashJob& j = jobs[t]; j.reset(); memcpy(j.salt, &i, sizeof i); j.salt[15] = (uint8_t)(t + 1);
                  if (!slot.submit(j, echo)) continue;
                  ++accepted; while (!j.done.load(std::memory_order_acquire)) { if (std::chrono::steady_clock::now() > end) { ++lost; break; } std::this_thread::yield(); }
                  if (j.done.load(std::memory_order_acquire) && (j.result != CryptoResult::Ok || memcmp(j.out, j.salt, 16))) ++wrong;
              } } });
      for (auto& x : ts) x.join();
      stop = true; worker.join();
      if (lost || wrong) printf("accepted=%d lost=%d wrong=%d\n", (int)accepted, (int)lost, (int)wrong);
      assert(accepted > 0 && !lost && !wrong);
      PASS("concurrent submissions: one job owns the worker, none lost, duplicated or overwritten"); }
    printf("%d passed\n", count);
}
