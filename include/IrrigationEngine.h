#pragma once
#include <stdint.h>
namespace garden {
enum class State { Idle, Running, Locked };
enum class Result { Ok, InvalidZone, InvalidDuration, Busy, Locked };
class SoftwareCutoff {
public:
    virtual uint64_t commandGeneration() const = 0; // zero inhibits USB controls
    virtual void hold() = 0;
    virtual void release() = 0;
};
class Output {
public:
    virtual ~Output() = default;
    virtual void allOff() = 0;
    virtual void energize(uint8_t zone) = 0;
    virtual bool startTimed(uint8_t zone, uint32_t, uint32_t) { energize(zone); return true; }
    // Reads back the driven pad level of every output. NOT proof the valve is closed or water stopped: it only
    // shows the controller is no longer commanding any output on.
    virtual bool allInactive() const = 0;
};
// Bench-only runtime: all calls must come from the same execution context.
class IrrigationEngine {
public:
    static constexpr uint32_t kMaxSeconds = 60;
    static constexpr uint8_t kChannelCount = 2; // installed LED/valve channels (see ChannelCatalog)
    explicit IrrigationEngine(Output& output) : output_(output) {}
    void begin();
    Result start(uint8_t zone, uint32_t seconds, uint32_t now);
    void tick(uint32_t now);
    void stop();
    void lock();
    void unlock();
    bool outputsInactive() const { return output_.allInactive(); }
    State state() const { return state_; }
    int activeZone() const { return active_; }
    uint32_t remainingMs(uint32_t now) const;
    // Incremented on every lock()/begin(): queued work older than the epoch must never run (unlock never resumes).
    uint32_t lockEpoch() const { return lockEpoch_; }
private:
    Output& output_;
    State state_ = State::Locked;
    int active_ = -1;
    uint32_t lockEpoch_ = 0;
    uint32_t started_ = 0, duration_ = 0;
    void clear(State next);
};
}
