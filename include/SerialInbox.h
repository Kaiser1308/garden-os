#pragma once
#include "IrrigationEngine.h"
#include <cstring>
#include <mutex>

namespace garden {
// One USB reader, one firmware consumer. Never wait for firmware or print
// from the reader. STOP discards older buffered commands (including unlock).
class SerialInbox {
public:
    explicit SerialInbox(SoftwareCutoff& cutoff) : cutoff_(cutoff) {}
    struct Message {
        uint64_t generation = 0;
        char text[160] = {};
        bool stale = false, stop = false, emergency = false, discarded = false;
    };
    // Capture before Serial.read(): a preempted reader must not relabel a
    // byte as new after STOP. Keep the first byte's stamp until the delimiter.
    void feed(char c) { feed(c, cutoff_.commandGeneration()); }
    void feed(char c, uint64_t generation) {
        if (!used_ && !overflow_) lineGeneration_ = generation;
        if (c == '!') {
            trip(true);
            overflow_ = true;
            used_ = 0;
        } else if (c == '\r' || c == '\n') {
            line_[used_] = 0;
            if (!overflow_ && !strcmp(line_, "stop")) trip(false);
            else if (used_ || overflow_) {
                std::lock_guard<std::mutex> guard(mutex_);
                if (count_ == capacity) dropped_ = true;
                else {
                    Message& m = queue_[(head_ + count_++) % capacity];
                    m.generation = lineGeneration_;
                    m.discarded = overflow_;
                    if (!overflow_) memcpy(m.text, line_, used_ + 1);
                }
            }
            memset(line_, 0, sizeof line_);
            used_ = 0;
            overflow_ = false;
        } else if (!overflow_) {
            if (c < 32 || c > 126 || used_ >= sizeof(line_) - 1) overflow_ = true;
            else line_[used_++] = c;
        }
    }
    bool current(const Message& m) const {
        return !strcmp(m.text, "status") || !strcmp(m.text, "lock") ||
            (m.generation && m.generation == cutoff_.commandGeneration());
    }
    bool take(Message& m) {
        std::lock_guard<std::mutex> guard(mutex_);
        m = Message{};
        if (pending_) {
            m.stop = true;
            m.emergency = emergency_;
            pending_ = emergency_ = false;
        } else if (count_) {
            m = queue_[head_];
            queue_[head_] = Message{};
            head_ = (head_ + 1) % capacity;
            --count_;
            if (!m.discarded && !current(m)) {
                memset(m.text, 0, sizeof m.text);
                m.stale = true;
            }
        } else if (dropped_) {
            m.discarded = true;
            dropped_ = false;
        } else return false;
        return true;
    }
private:
    void trip(bool emergency) {
        std::lock_guard<std::mutex> guard(mutex_);
        if (!pending_) cutoff_.hold();
        pending_ = true;
        emergency_ |= emergency;
        for (auto& m : queue_) m = Message{};
        count_ = 0;
    }
    SoftwareCutoff& cutoff_;
    std::mutex mutex_;
    static constexpr size_t capacity = 4;
    Message queue_[capacity];
    size_t count_ = 0, head_ = 0, used_ = 0;
    uint64_t lineGeneration_ = 0;
    char line_[160] = {};
    bool pending_ = false, emergency_ = false, overflow_ = false, dropped_ = false;
};
}
