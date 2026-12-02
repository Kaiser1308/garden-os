#pragma once
// M5b: bounded in-RAM event ring. Logging is optional and best effort: it never blocks, never allocates, and a log
// failure can never affect a safety decision. Durable log (LittleFS) is a later, separate step.
#include <stdint.h>
#include <string.h>
#include "Config.h"
namespace garden {

constexpr size_t kLogCap = 128; // proposed 500 in docs/ARCHITECTURE.md once flash-backed; RAM ring is smaller on purpose
enum class EventType : uint8_t { TaskFinished, FaultRaised, Unlocked, FaultCleared, Rearmed };
struct Event {
    uint32_t seq; uint32_t tsMs; EventType type;
    uint8_t status, reason;      // type-specific enums (TaskStatus/StopReason for TaskFinished, FaultReason for FaultRaised)
    char subject[kIdLen];        // zone/task id or empty
};
class EventLog {
public:
    void add(EventType type, const char* subject, uint8_t status, uint8_t reason, uint32_t nowMs) {
        Event& e = ring_[head_]; memset(&e, 0, sizeof e);
        e.seq = ++seq_; e.tsMs = nowMs; e.type = type; e.status = status; e.reason = reason;
        if (subject) strncpy(e.subject, subject, kIdLen - 1);
        head_ = (head_ + 1) % kLogCap;
        if (count_ < kLogCap) ++count_;
    }
    size_t size() const { return count_; }
    uint32_t total() const { return seq_; }
    uint32_t overwritten() const { return seq_ > count_ ? seq_ - static_cast<uint32_t>(count_) : 0; }
    // i = 0 is the oldest retained event.
    const Event* at(size_t i) const { return i < count_ ? &ring_[(head_ + kLogCap - count_ + i) % kLogCap] : nullptr; }
    // Page of up to `limit` events starting at offset (oldest first); returns the number copied.
    size_t page(size_t offset, size_t limit, const Event** out) const {
        size_t n = 0; for (; n < limit && offset + n < count_; ++n) out[n] = at(offset + n); return n;
    }
private:
    Event ring_[kLogCap]; size_t head_ = 0, count_ = 0; uint32_t seq_ = 0;
};
}
