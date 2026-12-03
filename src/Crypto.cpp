#include "Crypto.h"
#include <string.h>
namespace garden {

CryptoResult Pbkdf2Hasher::hash(const uint8_t salt[16], uint32_t iterations, const char* password, uint8_t out[32]) {
    memset(out, 0, 32);
    if (!salt || !password || iterations < kPbkdf2MinIterations || iterations > kPbkdf2MaxIterations) return CryptoResult::Failed;
    const size_t n = strlen(password);
    if (n == 0 || n > kPasswordMax) return CryptoResult::Failed;
    if (!backend_.derive(reinterpret_cast<const uint8_t*>(password), n, salt, 16, iterations, out, 32)) { memset(out, 0, 32); return CryptoResult::Failed; }
    uint8_t any = 0; for (size_t i = 0; i < 32; ++i) any |= out[i];
    if (any == 0) return CryptoResult::Failed;                      // an all-zero "hash" means a backend that did nothing
    return CryptoResult::Ok;
}

bool pbkdf2SelfTest(Pbkdf2Backend& b) {
    struct V { const char* pw; const char* salt; uint32_t c; uint8_t first[8]; uint8_t last[4]; };
    static const V v[] = {
        {"password", "salt", 1, {0x12,0x0f,0xb6,0xcf,0xfc,0xf8,0xb3,0x2c}, {0xb7,0x0b,0xe1,0x7b}},
        {"password", "salt", 2, {0xae,0x4d,0x0c,0x95,0xaf,0x6b,0x46,0xd3}, {0x95,0x47,0x4c,0x43}},
        {"password", "salt", 4096, {0xc5,0xe4,0x78,0xd5,0x92,0x88,0xc8,0x41}, {0xaa,0x98,0x13,0x4a}},
    };
    for (size_t i = 0; i < sizeof v / sizeof v[0]; ++i) {
        uint8_t out[32] = {0};
        if (!b.derive(reinterpret_cast<const uint8_t*>(v[i].pw), strlen(v[i].pw), reinterpret_cast<const uint8_t*>(v[i].salt), strlen(v[i].salt), v[i].c, out, 32)) return false;
        if (memcmp(out, v[i].first, 8) != 0 || memcmp(out + 28, v[i].last, 4) != 0) return false;
    }
    return true;
}

void WorkerSlot::run() {
    if (state_ != Ready) return;
    HashJob* j = job_;
    if (j) j->result = inner_->hash(j->salt, j->iterations, j->password, j->out); else fn_(ctx_);
    state_ = Idle;                 // free before done: whoever waits for done can submit again at once
    if (j) { std::atomic_thread_fence(std::memory_order_release); j->done = true; }
}

CryptoResult IsolatedHasher::hash(const uint8_t salt[16], uint32_t iterations, const char* password, uint8_t out[32]) {
    memset(out, 0, 32);
    if (!guard_.allowed()) return CryptoResult::Failed;        // never on the safety loop task
    if (inFlight_) { if (!job_.done) return CryptoResult::Busy; inFlight_ = false; memset(&job_, 0, sizeof job_); } // previous job timed out; reap only once it truly finished
    const size_t n = password ? strlen(password) : 0;
    if (!salt || n == 0 || n > kPasswordMax) return CryptoResult::Failed;
    memset(&job_, 0, sizeof job_);
    memcpy(job_.salt, salt, 16); job_.iterations = iterations; memcpy(job_.password, password, n);
    job_.result = CryptoResult::Failed; job_.done = false;
    inFlight_ = true;
    if (!runner_.start(job_, inner_)) { inFlight_ = false; memset(&job_, 0, sizeof job_); return CryptoResult::Busy; }
    if (!runner_.waitDone(job_, timeoutMs_)) return CryptoResult::Failed;   // stays inFlight_; result (if it ever arrives) is discarded
    const CryptoResult r = job_.result;
    if (r == CryptoResult::Ok) memcpy(out, job_.out, 32);
    memset(&job_, 0, sizeof job_); inFlight_ = false;           // wipe the password copy
    return r;
}

void EntropyHealth::reset() { failed_ = false; run_ = 0; win_ = 0; memset(hist_, 0, sizeof hist_); }

bool EntropyHealth::feed(const uint8_t* d, size_t n) {
    if (failed_) return false;
    for (size_t i = 0; i < n; ++i) {
        const uint8_t b = d[i];
        if (run_ > 0 && b == last_) { if (++run_ >= kRepetitionCutoff) { failed_ = true; return false; } } else { last_ = b; run_ = 1; }
        if (++hist_[b] >= kProportionCutoff) { failed_ = true; return false; }
        if (++win_ >= kWindow) { win_ = 0; memset(hist_, 0, sizeof hist_); }
    }
    return true;
}

bool ConditionedRandom::reseed() {
    uint8_t buf[kStartupBytes];
    const size_t want = seeded_ ? kSeedBytes : kStartupBytes;  // full window at startup, fresh seed block afterwards
    if (!raw_.ready() || !raw_.read(buf, want) || !health_.feed(buf, want)) { memset(buf, 0, sizeof buf); return false; }
    const bool ok = drbg_.seed(buf, kSeedBytes);
    memset(buf, 0, sizeof buf);
    if (!ok) return false;
    seeded_ = true; sinceReseed_ = 0;
    return true;
}

bool ConditionedRandom::fill(uint8_t* out, size_t n) {
    if (!out || n == 0 || n > 1024) return false;
    if (broken_ || health_.failed()) { broken_ = true; memset(out, 0, n); return false; }   // sticky until reboot
    if (!raw_.ready()) { memset(out, 0, n); return false; }                                  // transient: no true-entropy source right now
    if (!seeded_ || sinceReseed_ >= kReseedEvery) {
        if (!reseed()) { if (health_.failed()) broken_ = true; memset(out, 0, n); return false; }
    }
    if (!drbg_.generate(out, n)) { memset(out, 0, n); return false; }
    ++sinceReseed_;
    return true;
}
}
