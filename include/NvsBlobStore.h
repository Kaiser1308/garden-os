#pragma once
// ESP32 BlobStore over NVS (Preferences). Firmware-only: not built on the host. Not yet wired into main.cpp's boot path.
// write() returns true only if putBytes stored the full length (NVS commits on put). Never formats on mount failure.
#ifdef ARDUINO
#include <Preferences.h>
#include "Storage.h"
namespace garden {
class NvsBlobStore : public BlobStore {
public:
    explicit NvsBlobStore(const char* ns = "garden") : ns_(ns) {}
    bool begin() { return ok_ = prefs_.begin(ns_, false); }
    bool read(const char* key, uint8_t* buf, size_t cap, size_t& len) override {
        if (!ok_ || !prefs_.isKey(key)) return false;
        const size_t n = prefs_.getBytesLength(key);
        if (n == 0 || n > cap) return false;
        if (prefs_.getBytes(key, buf, n) != n) return false;
        len = n; return true;
    }
    bool write(const char* key, const uint8_t* buf, size_t len) override {
        return ok_ && len > 0 && prefs_.putBytes(key, buf, len) == len;
    }
private:
    const char* ns_; Preferences prefs_; bool ok_ = false;
};
}
#endif
