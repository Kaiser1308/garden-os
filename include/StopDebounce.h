#pragma once
// Fail-closed debounce for the physical STOP input. Pure logic: the pin read is injected (StopSampler) and so is the clock.
// Assert is immediate on any single unhealthy (LOW) sample; release needs kStopReleaseMs of continuous healthy (HIGH).
// The FIRST sample decides the initial state (LOW -> asserted, HIGH -> not asserted) so a normal boot is not latched,
// while a broken wire (reads LOW) is asserted from the start. No allocation, no blocking; wrap-safe unsigned time math.
#include "Safety.h"
#include <cstdint>
namespace garden {

constexpr uint32_t kStopReleaseMs = 50;

class StopSampler {
public:
    virtual ~StopSampler() = default;
    virtual void released() {} // only after stable HIGH
    virtual bool healthy() = 0; // true = STOP circuit healthy (pin HIGH)
};

class DebouncedStop : public StopInput {
public:
    DebouncedStop(StopSampler& s, uint32_t (*nowMs)()) : s_(s), now_(nowMs) {}
    // Call every loop pass; never blocks.
    bool asserted() override {
        const bool ok = s_.healthy();
        const uint32_t t = now_();
        if (!started_) { started_ = true; asserted_ = !ok; return asserted_; }
        if (!ok) {
            if (asserted_ && counting_) ++chatter_; // edge inside the release window
            asserted_ = true; counting_ = false;
        } else if (asserted_) {
            if (!counting_) { counting_ = true; highSince_ = t; }
            else if (static_cast<uint32_t>(t - highSince_) >= kStopReleaseMs) { asserted_ = false; counting_ = false; s_.released(); }
        }
        return asserted_;
    }
    // Number of edges (HIGH->LOW) seen while a release window was open.
    uint32_t chatter() const { return chatter_; }
private:
    StopSampler& s_; uint32_t (*now_)();
    bool started_ = false, asserted_ = true, counting_ = false;
    uint32_t highSince_ = 0, chatter_ = 0;
};
}
