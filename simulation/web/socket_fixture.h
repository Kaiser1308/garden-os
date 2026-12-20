// Compiled only for the socket suite. Files live in the test's private temporary directory.
#include "Storage.h"
struct ScheduleFiles : garden::BlobStore {
    ReadResult read(const char* key, uint8_t* data, size_t cap, size_t& size) override {
        std::ifstream in(key, std::ios::binary);
        if (!in) return errno == ENOENT ? ReadResult::NotFound : ReadResult::Error;
        in.read(reinterpret_cast<char*>(data), cap);
        size = in.gcount();
        return !in.bad() && in.peek() == EOF ? ReadResult::Ok : ReadResult::Error;
    }
    bool write(const char* key, const uint8_t* data, size_t size) override {
        const bool torn = access("tear", F_OK) == 0;
        std::ofstream out(key, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data), torn ? size / 2 : size);
        out.close();
        return !torn && out.good();
    }
};
