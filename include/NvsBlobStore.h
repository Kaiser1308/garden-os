#pragma once
// ESP32 BlobStore over NVS. Firmware-only: not built on the host.
// Uses the nvs API directly: Preferences::isKey() returns false for every error, so it cannot tell "never written" from
// "cannot be read". write() returns true only after nvs_commit. Never formats on failure.
#ifdef ARDUINO
#include <nvs.h>
#include "Storage.h"
namespace garden {
bool nvsReady();
class NvsBlobStore : public BlobStore {
public:
    explicit NvsBlobStore(const char* ns = "garden") : ns_(ns) {}
    bool begin() { return ok_ = nvsReady() && (ok_ || nvs_open(ns_, NVS_READWRITE, &h_) == ESP_OK); }
    ReadResult read(const char* key, uint8_t* buf, size_t cap, size_t& len) override {
        if (!ok_) return ReadResult::Error;
        size_t n = 0;
        const esp_err_t e = nvs_get_blob(h_, key, nullptr, &n);
        if (e == ESP_ERR_NVS_NOT_FOUND) return ReadResult::NotFound;
        if (e != ESP_OK || n == 0 || n > cap || nvs_get_blob(h_, key, buf, &n) != ESP_OK) return ReadResult::Error;
        len = n; return ReadResult::Ok;
    }
    bool write(const char* key, const uint8_t* buf, size_t len) override {
        return ok_ && len > 0 && nvs_set_blob(h_, key, buf, len) == ESP_OK && nvs_commit(h_) == ESP_OK;
    }
private:
    const char* ns_; nvs_handle_t h_ = 0; bool ok_ = false;
};
}
#endif
