#pragma once
#include "SerialInbox.h"

namespace garden {
// A release and the reader serialize RX and parsing, never GPIO monitoring
// or STOP assertion. Lock order: RX -> inbox -> pins. No TX or firmware
// lock acquisition here. A reader must return immediately when RX is empty.
class SerialRx {
public:
    SerialRx(SoftwareCutoff& cutoff, SerialInbox& inbox) : cutoff_(cutoff), inbox_(inbox) {}
    virtual ~SerialRx() = default;
    bool pump() {
        std::lock_guard<std::mutex> guard(mutex_);
        return receive(cutoff_.commandGeneration()) > 0;
    }
    template<class Release>
    void fence(Release release) {
        std::lock_guard<std::mutex> guard(mutex_);
        release();
        // Arduino ESP32 RX ring (256) plus one ESP-IDF ISR stash (128).
        // Reading frees space and exposes that stash. available() alone
        // misses it. A continuous sender cannot extend this loop.
        for (unsigned i = 0; i < (256 + 128) / chunk; ++i)
            if (receive(0) < chunk) break;
    }
protected:
    // Return a short count only at empty, negative on driver error.
    virtual int readBytes(char* bytes, int capacity) = 0;
private:
    static constexpr int chunk = 32;
    int receive(uint64_t generation) {
        char bytes[chunk];
        int n = readBytes(bytes, chunk);
        if (n < 0) failed_ = true;
        if (failed_) {
            generation = 0;
            if (n >= 0 && n < chunk) failed_ = false;
        }
        for (int i = 0; i < n; ++i) inbox_.feed(bytes[i], generation);
        return n;
    }
    SoftwareCutoff& cutoff_;
    SerialInbox& inbox_;
    std::mutex mutex_;
    bool failed_ = false;
};
}
