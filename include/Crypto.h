#pragma once
// M6b-2: portable cryptographic plumbing. No cryptographic primitive is implemented here: PBKDF2/HMAC/SHA-256 and the
// DRBG come from mbedTLS (ESP32 adapters in Esp32Crypto.cpp). This file holds the policy: parameter bounds, health checks,
// fail-closed error propagation and isolation from the realtime (safety) task. Host tests use OpenSSL as an independent backend.
#include <stddef.h>
#include <stdint.h>
#include <atomic>
#include "Api.h"
namespace garden {

// ---- password hashing parameters (versioned; stored per account so they can be raised later)
constexpr uint8_t  kPasswordHashVersion = 1;            // PBKDF2-HMAC-SHA256, 16-byte salt, 32-byte output
constexpr uint32_t kPbkdf2IterationsV1 = 10000;         // PROVISIONAL: must be benchmarked on real ESP32 hardware (Issue #5)
constexpr uint32_t kPbkdf2MinIterations = 1000;
constexpr uint32_t kPbkdf2MaxIterations = 200000;       // caps work, not elapsed time. The TWDT watches IDLE0 and loopTask.

// ---- PBKDF2 backend (mbedTLS on ESP32, OpenSSL in host tests)
class Pbkdf2Backend {
public:
    virtual ~Pbkdf2Backend() = default;
    virtual bool derive(const uint8_t* pw, size_t pwLen, const uint8_t* salt, size_t saltLen, uint32_t iterations, uint8_t* out, size_t outLen) = 0;
};

// Direct hasher: validates parameters and propagates backend failure. Blocking: never call from the safety loop (see IsolatedHasher).
class Pbkdf2Hasher : public PasswordHasher {
public:
    explicit Pbkdf2Hasher(Pbkdf2Backend& b) : backend_(b) {}
    CryptoResult hash(const uint8_t salt[16], uint32_t iterations, const char* password, uint8_t out[32]) override;
private:
    Pbkdf2Backend& backend_;
};

// Known-answer self-test (PBKDF2-HMAC-SHA256, published vectors). False = backend broken: crypto must stay disabled.
bool pbkdf2SelfTest(Pbkdf2Backend& b);

// ---- isolation of the expensive work from the realtime loop
struct HashJob {
    uint8_t salt[16]; uint32_t iterations; char password[kPasswordMax + 1];
    uint8_t out[32]; CryptoResult result; std::atomic<bool> done{false};
    // Completion and timeout each signal once. The second owns the discarded output.
    std::atomic<bool> finishedOrExpired{false};
    void finishOrExpire();
    void reset() {
        finishedOrExpired.store(false, std::memory_order_relaxed);
        memset(salt, 0, sizeof salt); iterations = 0;
        memset(password, 0, sizeof password); memset(out, 0, sizeof out);
        result = CryptoResult::Failed; done.store(false, std::memory_order_relaxed);
    }
};
class JobRunner {   // runs job on a separate low-priority worker; one job at a time
public:
    virtual ~JobRunner() = default;
    virtual bool start(HashJob& job, PasswordHasher& inner) = 0;   // false = worker could not accept it
    virtual bool waitDone(HashJob& job, uint32_t timeoutMs) = 0;   // true = job finished within the timeout
};
// Hand-off of one job at a time from any number of submitting tasks to one worker task. No queue: false = occupied.
class WorkerSlot {
public:
    bool submit(HashJob& job, PasswordHasher& inner) { if (!claim()) return false; job_ = &job; inner_ = &inner; fn_ = nullptr; publish(); return true; }
    bool submit(void (*fn)(void*), void* ctx) { if (!claim()) return false; job_ = nullptr; fn_ = fn; ctx_ = ctx; publish(); return true; }
    void run(); // worker only: runs the published job, if any, then frees the slot
private:
    enum { Idle, Filling, Ready };
    std::atomic<int> state_{Idle};
    bool claim() { int idle = Idle; return state_.compare_exchange_strong(idle, Filling); } // exactly one submitter wins
    void publish() { state_ = Ready; }
    void (*fn_)(void*) = nullptr; void* ctx_ = nullptr;
    HashJob* job_ = nullptr; PasswordHasher* inner_ = nullptr;
};
class ContextGuard { public: virtual ~ContextGuard() = default; virtual bool allowed() = 0; }; // false on the safety loop task

// A password hash that can never run on the safety loop and never queues: a second request while one is in flight is Busy.
class IsolatedHasher : public PasswordHasher {
public:
    IsolatedHasher(PasswordHasher& inner, JobRunner& runner, ContextGuard& guard, uint32_t timeoutMs = 3000)
        : inner_(inner), runner_(runner), guard_(guard), timeoutMs_(timeoutMs) {}
    CryptoResult hash(const uint8_t salt[16], uint32_t iterations, const char* password, uint8_t out[32]) override;
private:
    PasswordHasher& inner_; JobRunner& runner_; ContextGuard& guard_; uint32_t timeoutMs_;
    HashJob job_; bool inFlight_ = false;
};

// ---- entropy
// Raw noise source (ESP32: hardware RNG with the RF/bootloader_random noise source active).
class RawEntropy {
public:
    virtual ~RawEntropy() = default;
    virtual bool ready() = 0;                         // false when no true-entropy source is active (e.g. RF off, no bootloader_random)
    virtual bool read(uint8_t* out, size_t n) = 0;
};
// Stuck-source detector in the spirit of NIST SP 800-90B (repetition count + adaptive proportion). NOT an entropy certification.
class EntropyHealth {
public:
    static constexpr uint16_t kRepetitionCutoff = 6;    // identical consecutive bytes (assumes >= 4 bits/byte)
    static constexpr uint16_t kWindow = 512;
    static constexpr uint16_t kProportionCutoff = 64;   // any single byte value appearing this often in one window (histogram, not only the first sample)
    void reset();
    bool feed(const uint8_t* d, size_t n);              // false (and sticky) on failure
    bool failed() const { return failed_; }
private:
    bool failed_ = false; uint8_t last_ = 0; uint16_t run_ = 0; uint16_t win_ = 0; uint16_t hist_[256] = {};
};
class DrbgBackend {   // mbedTLS CTR_DRBG on ESP32
public:
    virtual ~DrbgBackend() = default;
    virtual bool seed(const uint8_t* entropy, size_t n) = 0;       // (re)seed from health-checked material
    virtual bool generate(uint8_t* out, size_t n) = 0;             // n <= 1024
};
// RandomSource: fails closed (returns false) when no true-entropy source is ready, health tests fail, or the DRBG errors.
class ConditionedRandom : public RandomSource {
public:
    static constexpr size_t kStartupBytes = 512, kSeedBytes = 64;
    static constexpr uint32_t kReseedEvery = 32;
    ConditionedRandom(RawEntropy& raw, DrbgBackend& drbg) : raw_(raw), drbg_(drbg) {}
    bool fill(uint8_t* out, size_t n) override;
    bool healthy() const { return !broken_; }
private:
    RawEntropy& raw_; DrbgBackend& drbg_; EntropyHealth health_;
    bool seeded_ = false, broken_ = false; uint32_t sinceReseed_ = 0;
    bool reseed();
};
}
