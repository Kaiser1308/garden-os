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

namespace {
// Keep the clearing call even when the buffer will be overwritten on reuse.
void wipe(void* data, size_t size) {
    static void* (*const volatile clear)(void*, int, size_t) = memset;
    clear(data, 0, size);
}
}

void HashJob::finishOrExpire() {
    if (finishedOrExpired.exchange(true, std::memory_order_acq_rel)) {
        wipe(out, sizeof out);
        result = CryptoResult::Failed;
    }
}

void WorkerSlot::run() {
    if (state_ != Ready) return;
    HashJob* j = job_;
    if (j) {
        j->result = inner_->hash(j->salt, j->iterations, j->password, j->out);
        wipe(j->password, sizeof j->password);
        j->finishOrExpire();
    } else fn_(ctx_);
    state_ = Idle;                 // free before done: whoever waits for done can submit again at once
    if (j) j->done.store(true, std::memory_order_release);
}

CryptoResult IsolatedHasher::hash(const uint8_t salt[16], uint32_t iterations, const char* password, uint8_t out[32]) {
    memset(out, 0, 32);
    if (!guard_.allowed()) return CryptoResult::Failed;        // never on the safety loop task
    if (inFlight_) { if (!job_.done.load(std::memory_order_acquire)) return CryptoResult::Busy; inFlight_ = false; job_.reset(); } // previous job timed out; reap only once it truly finished
    const size_t n = password ? strlen(password) : 0;
    if (!salt || n == 0 || n > kPasswordMax) return CryptoResult::Failed;
    job_.reset();
    memcpy(job_.salt, salt, 16); job_.iterations = iterations; memcpy(job_.password, password, n);
    inFlight_ = true;
    if (!runner_.start(job_, inner_)) { inFlight_ = false; job_.reset(); return CryptoResult::Busy; }
    if (!runner_.waitDone(job_, timeoutMs_)) {
        job_.finishOrExpire(); // retain ownership until done, even if completion raced the timeout
        return CryptoResult::Failed;
    }
    const CryptoResult r = job_.result;
    if (r == CryptoResult::Ok) memcpy(out, job_.out, 32);
    job_.reset(); inFlight_ = false;           // wipe the password copy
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
