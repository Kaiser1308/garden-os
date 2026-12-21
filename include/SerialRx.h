#pragma once
#include "IrrigationEngine.h"
#include <mutex>

namespace garden {
// Sole RX consumer. Serialize the release boundary with exactly one
// nonblocking read. Never call the parser or hold the pin lock during I/O.
class SerialRx {
public:
    virtual ~SerialRx() = default;
    template<class Release>
    void fence(Release release) {
        std::lock_guard<std::mutex> guard(mutex_);
        release();
        stale_ = available();
    }
    template<class Inbox>
    bool pump(SoftwareCutoff& cutoff, Inbox& inbox) {
        int c;
        uint64_t generation;
        {
            std::lock_guard<std::mutex> guard(mutex_);
            generation = cutoff.commandGeneration();
            c = readByte();
            if (c < 0) return false;
            if (stale_) {
                --stale_;
                generation = 0;
            }
        }
        inbox.feed(static_cast<char>(c), generation);
        return true;
    }
protected:
    virtual size_t available() = 0;
    virtual int readByte() = 0;
private:
    std::mutex mutex_;
    size_t stale_ = 0;
};
}
