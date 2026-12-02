#ifdef ARDUINO
#include "Esp32Crypto.h"
#include <Arduino.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include <bootloader_random.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/md.h>
#include <string.h>
namespace garden {

bool MbedPbkdf2Backend::derive(const uint8_t* pw, size_t pwLen, const uint8_t* salt, size_t saltLen, uint32_t iterations, uint8_t* out, size_t outLen) {
    return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, pw, pwLen, salt, saltLen, iterations, static_cast<uint32_t>(outLen), out) == 0;
}

bool EspRawEntropy::begin() { bootloader_random_enable(); noiseOn_ = true; return true; }
void EspRawEntropy::rfStarting() { if (noiseOn_) { bootloader_random_disable(); noiseOn_ = false; } rfActive_ = true; }
void EspRawEntropy::rfStopped() { rfActive_ = false; }
bool EspRawEntropy::read(uint8_t* out, size_t n) {
    if (!ready()) return false;
    size_t i = 0;
    while (i < n) {
        uint32_t w = esp_random();
        for (int k = 0; k < 4 && i < n; ++k, ++i) out[i] = static_cast<uint8_t>(w >> (8 * k));
        delayMicroseconds(100);                      // pace the noise source; the RNG is only a TRNG when sampled slowly enough
    }
    return true;
}

int MbedCtrDrbg::entropyCb(void* self, unsigned char* out, size_t len) {
    MbedCtrDrbg* d = static_cast<MbedCtrDrbg*>(self);
    if (!d->pending_ || len > d->pendingLen_) return -1;        // never invent entropy
    memcpy(out, d->pending_, len);
    return 0;
}
bool MbedCtrDrbg::seed(const uint8_t* entropy, size_t n) {
    pending_ = entropy; pendingLen_ = n;
    int rc;
    if (!initDone_) { rc = mbedtls_ctr_drbg_seed(&ctx_, entropyCb, this, nullptr, 0); initDone_ = (rc == 0); }
    else rc = mbedtls_ctr_drbg_reseed(&ctx_, nullptr, 0);
    pending_ = nullptr; pendingLen_ = 0;
    return rc == 0;
}
bool MbedCtrDrbg::generate(uint8_t* out, size_t n) { return initDone_ && n <= MBEDTLS_CTR_DRBG_MAX_REQUEST && mbedtls_ctr_drbg_random(&ctx_, out, n) == 0; }

bool FreeRtosJobRunner::begin() {
    if (task_) return true;
    TaskHandle_t t = nullptr;
    // priority 1, core 0: never above the safety loop (core 1); the 5 s task watchdog bounds any single job via kPbkdf2MaxIterations
    if (xTaskCreatePinnedToCore(taskMain, "crypto", 8192, this, 1, &t, 0) != pdPASS) return false;
    task_ = t; return true;
}
void FreeRtosJobRunner::taskMain(void* p) {
    FreeRtosJobRunner* r = static_cast<FreeRtosJobRunner*>(p);
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (r->job_) {
            HashJob* j = r->job_;
            j->result = r->inner_->hash(j->salt, j->iterations, j->password, j->out);
            r->job_ = nullptr; j->done = true;
        } else if (r->fn_) { void (*f)(void*) = r->fn_; void* c = r->ctx_; r->fn_ = nullptr; f(c); }
        r->busy_ = false;
    }
}
bool FreeRtosJobRunner::start(HashJob& job, PasswordHasher& inner) {
    if (!task_ || busy_) return false;
    busy_ = true; job_ = &job; inner_ = &inner; fn_ = nullptr;
    xTaskNotifyGive(static_cast<TaskHandle_t>(task_));
    return true;
}
bool FreeRtosJobRunner::startFn(void (*fn)(void*), void* ctx) {
    if (!task_ || busy_) return false;
    busy_ = true; job_ = nullptr; fn_ = fn; ctx_ = ctx;
    xTaskNotifyGive(static_cast<TaskHandle_t>(task_));
    return true;
}
bool FreeRtosJobRunner::waitDone(HashJob& job, uint32_t timeoutMs) {
    const uint32_t t0 = millis();
    while (!job.done) { if (millis() - t0 >= timeoutMs) return false; vTaskDelay(1); }
    return true;
}

void LoopTaskGuard::begin() { loop_ = xTaskGetCurrentTaskHandle(); }
bool LoopTaskGuard::allowed() { return loop_ != nullptr && xTaskGetCurrentTaskHandle() != static_cast<TaskHandle_t>(loop_); }

bool EspCryptoStack::begin() {
    guard_.begin();
    ok_ = raw_.begin() && runner_.begin();
    return ok_;
}
void EspCryptoStack::checkJob(void* p) {
    EspCryptoStack* s = static_cast<EspCryptoStack*>(p); CryptoCheck* c = s->check_;
    const uint32_t t0 = micros();
    c->selfTest = pbkdf2SelfTest(s->backend_);
    c->selfTestUs = micros() - t0;
    c->rngReady = s->raw_.ready();
    uint8_t buf[16];
    if (s->lock_) s->lock_->lock();                         // ConditionedRandom is not thread-safe
    c->rngOk = s->rng_.fill(buf, sizeof buf); c->rngHealthy = s->rng_.healthy();
    if (s->lock_) s->lock_->unlock();
    memset(buf, 0, sizeof buf);                              // bytes are discarded, never printed
    c->done = true;
}
bool EspCryptoStack::startCheck(CryptoCheck& out) {
    if (!ok_) return false;
    out = CryptoCheck(); check_ = &out;
    if (!runner_.startFn(checkJob, this)) return false;
    return true;
}
void EspCryptoStack::benchJob(void* p) {
    EspCryptoStack* s = static_cast<EspCryptoStack*>(p); CryptoBench* b = s->bench_;
    uint8_t salt[16] = {0x42}, out[32];
    const uint32_t t0 = micros();
    b->result = s->direct_.hash(salt, b->iterations, "bench-only-pw", out);
    b->us = micros() - t0; memset(out, 0, sizeof out);
    b->done = true;
}
bool EspCryptoStack::startBench(CryptoBench& out, uint32_t iterations) {
    if (!ok_) return false;
    out = CryptoBench(); out.iterations = iterations; bench_ = &out;
    return runner_.startFn(benchJob, this);
}
}
#endif
