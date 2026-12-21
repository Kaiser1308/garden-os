#pragma once
#include "StopDebounce.h"
#include "SerialRx.h"

namespace garden {
// The monitor may only turn outputs OFF. Serialize the sample and GPIO writes
// together so a concurrent start cannot overwrite a trip. Only the firmware
// lock owner consumes pending samples, via DebouncedStop and SafetySupervisor.
template<class Mutex>
class StopCutoff final : public Output, public StopSampler, public SoftwareCutoff {
public:
    StopCutoff(Output& pins, StopSampler& input, uint32_t (*now)() = nullptr)
        : pins_(pins), input_(input), now_(now) {}

    // Bind once before starting any tasks.
    void attachRx(SerialRx& rx) { rx_ = &rx; }

    uint64_t commandGeneration() const override {
        std::lock_guard<Mutex> guard(mutex_);
        return holds_ || physicalBlocked_ ? 0 : generation_;
    }
    void released() override {
        auto finish = [this] {
            std::lock_guard<Mutex> guard(mutex_);
            // The monitor may have caught another LOW since the HIGH sample.
            if (!pending_) physicalBlocked_ = false;
        };
        if (rx_) rx_->fence(finish);
        else finish();
    }

    // One hold per in-flight STOP. Neither engine cleanup nor physical
    // debounce may clear another producer's inhibit.
    void hold() override {
        std::lock_guard<Mutex> guard(mutex_);
        ++holds_;
        ++generation_;
        off();
    }
    void release() override {
        auto finish = [this] {
            std::lock_guard<Mutex> guard(mutex_);
            if (holds_) --holds_;
        };
        if (rx_) rx_->fence(finish);
        else finish();
    }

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
        if (!pending_ && !holds_ && !now_) pins_.energize(zone);
    }
    bool startTimed(uint8_t zone, uint32_t start, uint32_t duration) override {
        std::lock_guard<Mutex> guard(mutex_);
        sample();
        if (pending_ || holds_ || (now_ && now_() - start >= duration)) return false;
        start_ = start;
        duration_ = duration;
        pins_.energize(zone);
        return true;
    }
    void allOff() override {
        std::lock_guard<Mutex> guard(mutex_);
        off();
    }
    bool allInactive() const override {
        std::lock_guard<Mutex> guard(mutex_);
        return pins_.allInactive();
    }
private:
    void off() {
        duration_ = 0;
        pins_.allOff();
    }
    void sample() {
        if (duration_ && now_ && now_() - start_ >= duration_) off();
        if (!input_.healthy()) {
            if (!physicalBlocked_) ++generation_;
            physicalBlocked_ = pending_ = true;
            off();
        }
    }
    mutable Mutex mutex_;
    Output& pins_;
    StopSampler& input_;
    uint32_t (*now_)();
    SerialRx* rx_ = nullptr;
    uint32_t start_ = 0, duration_ = 0, holds_ = 0;
    uint64_t generation_ = 1;
    bool pending_ = false, physicalBlocked_ = false;
};
}
