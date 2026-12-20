#pragma once
#include "StopDebounce.h"
#include <mutex>

namespace garden {
// The monitor may only turn outputs OFF. Serialize the sample and GPIO writes
// together so a concurrent start cannot overwrite a trip. Only the firmware
// lock owner consumes pending samples, via DebouncedStop and SafetySupervisor.
template<class Mutex>
class StopCutoff final : public Output, public StopSampler {
public:
    StopCutoff(Output& pins, StopSampler& input) : pins_(pins), input_(input) {}

    void monitor() {
        std::lock_guard<Mutex> guard(mutex_);
        sample();
    }
    bool healthy() override {
        std::lock_guard<Mutex> guard(mutex_);
        sample();
        const bool ok = !pending_;
        pending_ = false;
        return ok;
    }
    void energize(uint8_t zone) override {
        std::lock_guard<Mutex> guard(mutex_);
        sample();
        if (!pending_) pins_.energize(zone);
    }
    void allOff() override {
        std::lock_guard<Mutex> guard(mutex_);
        pins_.allOff();
    }
    bool allInactive() const override {
        std::lock_guard<Mutex> guard(mutex_);
        return pins_.allInactive();
    }
private:
    void sample() {
        if (!input_.healthy()) {
            pending_ = true;
            pins_.allOff();
        }
    }
    mutable Mutex mutex_;
    Output& pins_;
    StopSampler& input_;
    bool pending_ = false;
};
}
