#pragma once
// ESP32 adapters for the portable crypto policy in Crypto.h. mbedTLS and ESP-IDF supply every primitive; nothing is hand-rolled.
// Compiled only for the Arduino/ESP32 target.
#ifdef ARDUINO
#include <mbedtls/ctr_drbg.h>
#include "Crypto.h"
#include "Gateway.h"
namespace garden {

class MbedPbkdf2Backend : public Pbkdf2Backend {
public:
    bool derive(const uint8_t* pw, size_t pwLen, const uint8_t* salt, size_t saltLen, uint32_t iterations, uint8_t* out, size_t outLen) override;
};

// Hardware RNG. Per Espressif, esp_random() is only a true RNG while an entropy source is active: the RF subsystem (Wi-Fi/BT)
// or bootloader_random. Wi-Fi is not running yet, so begin() enables bootloader_random (ADC noise). Call rfStarting() right
// before Wi-Fi/BT/ADC start (bootloader_random must be off then; RF noise takes over) and rfStopped() after they stop.
class EspRawEntropy : public RawEntropy {
public:
    bool begin();
    void rfStarting();
    void rfStopped();
    bool ready() override { return noiseOn_.load() || rfActive_.load(); }
    bool read(uint8_t* out, size_t n) override;       // paced reads: the noise source needs time between 32-bit words
private:
    std::atomic<bool> noiseOn_{false}, rfActive_{false};
};

class MbedCtrDrbg : public DrbgBackend {
public:
    MbedCtrDrbg() { mbedtls_ctr_drbg_init(&ctx_); }
    ~MbedCtrDrbg() { mbedtls_ctr_drbg_free(&ctx_); }
    bool seed(const uint8_t* entropy, size_t n) override;
    bool generate(uint8_t* out, size_t n) override;
private:
    mbedtls_ctr_drbg_context ctx_; bool initDone_ = false;
    const uint8_t* pending_ = nullptr; size_t pendingLen_ = 0;
    static int entropyCb(void* self, unsigned char* out, size_t len);
};

// One low-priority worker pinned to core 0 (the Arduino loop runs on core 1). One job at a time, no queue.
class FreeRtosJobRunner : public JobRunner {
public:
    bool begin();
    bool start(HashJob& job, PasswordHasher& inner) override;
    bool waitDone(HashJob& job, uint32_t timeoutMs) override;   // polls with vTaskDelay: only for non-loop tasks
    // Generic async job (self-test / benchmark). fn runs on the worker; poll your own completion flag from the loop.
    bool startFn(void (*fn)(void*), void* ctx);
private:
    static void taskMain(void* self);
    void* task_ = nullptr;
    WorkerSlot slot_;             // callers run on different tasks and cores
    bool wakeIf(bool accepted);
};

class LoopTaskGuard : public ContextGuard {
public:
    void begin();                 // call from setup(): that is the Arduino loop task
    bool allowed() override;      // false when called from the loop task
private:
    void* loop_ = nullptr;
};

// Result of the asynchronous self-check (never contains random bytes or key material).
struct CryptoCheck {
    std::atomic<bool> done{false}; bool selfTest = false; bool rngReady = false; bool rngOk = false; bool rngHealthy = false; uint32_t selfTestUs = 0;
    void reset() { selfTest = rngReady = rngOk = rngHealthy = false; selfTestUs = 0; done.store(false, std::memory_order_relaxed); }
};
struct CryptoBench {
    std::atomic<bool> done{false}; CryptoResult result = CryptoResult::Failed; uint32_t iterations = 0; uint32_t us = 0;
    void reset(uint32_t it = 0) { result = CryptoResult::Failed; iterations = it; us = 0; done.store(false, std::memory_order_relaxed); }
};

class EspCryptoStack {
public:
    bool begin();                         // false = crypto unavailable (worker/noise source missing): auth must stay disabled
    RandomSource& random() { return rng_; }
    PasswordHasher& hasher() { return isolated_; }   // safe for non-loop tasks only; refuses on the loop task
    PasswordHasher& directHasher() { return direct_; } // blocking: ONLY inside a worker job (the isolated hasher would deadlock on its own worker)
    bool startWorker(void (*fn)(void*), void* ctx) { return ok_ && runner_.startFn(fn, ctx); }
    void setLock(Lockable* l) { lock_ = l; }           // shared firmware lock; guards the RNG use in the self-check
    bool startCheck(CryptoCheck& out);    // async; false if the worker is busy
    bool startBench(CryptoBench& out, uint32_t iterations);
    bool beginOk() const { return ok_; }
    EspRawEntropy& entropy() { return raw_; }
private:
    MbedPbkdf2Backend backend_; Pbkdf2Hasher direct_{backend_};
    EspRawEntropy raw_; MbedCtrDrbg drbg_; ConditionedRandom rng_{raw_, drbg_};
    FreeRtosJobRunner runner_; LoopTaskGuard guard_; IsolatedHasher isolated_{direct_, runner_, guard_};
    bool ok_ = false;
    Lockable* lock_ = nullptr;
    CryptoCheck* check_ = nullptr; CryptoBench* bench_ = nullptr;
    static void checkJob(void* self); static void benchJob(void* self);
};
}
#endif
