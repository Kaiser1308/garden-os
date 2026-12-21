#include "IrrigationEngine.h"
namespace garden {
void IrrigationEngine::clear(State next) {
    output_.allOff();
    active_ = -1; started_ = 0; duration_ = 0; state_ = next;
}
void IrrigationEngine::begin() { ++lockEpoch_; clear(State::Locked); }
Result IrrigationEngine::start(uint8_t zone, uint32_t seconds, uint32_t now) {
    if (state_ == State::Locked) return Result::Locked;
    if (zone >= kChannelCount) return Result::InvalidZone;
    if (seconds == 0 || seconds > kMaxSeconds) return Result::InvalidDuration;
    if (state_ == State::Running) return Result::Busy;
    output_.allOff();
    started_ = now; duration_ = seconds * 1000u; active_ = zone;
    state_ = State::Running;
    if (!output_.startTimed(zone, started_, duration_)) {
        clear(State::Idle);
        return Result::Locked;
    }
    return Result::Ok;
}
uint32_t IrrigationEngine::remainingMs(uint32_t now) const {
    if (state_ != State::Running) return 0;
    const uint32_t elapsed = now - started_; // wrap-safe for short sessions
    return elapsed >= duration_ ? 0 : duration_ - elapsed;
}
void IrrigationEngine::tick(uint32_t now) {
    if (state_ == State::Running && remainingMs(now) == 0) clear(State::Idle);
}
void IrrigationEngine::stop() { clear(state_ == State::Locked ? State::Locked : State::Idle); }
void IrrigationEngine::lock() { ++lockEpoch_; clear(State::Locked); }
void IrrigationEngine::unlock() { if (state_ == State::Locked) clear(State::Idle); }
}
