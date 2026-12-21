#include "Storage.h"
namespace garden {

uint32_t crc32(const uint8_t* d, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) { c ^= d[i]; for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); }
    return ~c;
}

namespace {
constexpr uint16_t kCommittedVersion = 2;
constexpr size_t kHdr = 4 + 2 + 2 + 4 + 4; // magic, version, len, generation, crc
// Storage calls across all records are serialized by the firmware lock (or run during boot).
using RecordImage = uint8_t[kHdr + kMaxRecordPayload];
RecordImage imageA, imageB;
void put32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
uint32_t get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
}

RedundantRecord::Slot RedundantRecord::inspect(const char* key, uint8_t* buf) {
    Slot s{false, false, false, 0, 0};
    size_t n = 0;
    const ReadResult r = store_.read(key, buf, sizeof(RecordImage), n);
    if (r == ReadResult::NotFound) return s;
    s.exists = true;
    if (r != ReadResult::Ok) { s.unreadable = true; return s; }
    if (n < kHdr || get32(buf) != magic_) return s;
    const uint16_t ver = buf[4] | (buf[5] << 8), len = buf[6] | (buf[7] << 8);
    if ((ver != kRecordVersion && !(head_ && ver == kCommittedVersion)) || len > kMaxRecordPayload || kHdr + len != n) return s;
    if (crc32(buf + kHdr, len) != get32(buf + 12)) return s;
    s.valid = true; s.gen = get32(buf + 8); s.len = len;
    return s;
}

LoadResult RedundantRecord::load(uint8_t* out, size_t cap, size_t& len) {
    return scan(out, cap, len);
}

LoadResult RedundantRecord::scan(uint8_t* out, size_t cap, size_t& len) {
    const Slot a = inspect(keyA_, imageA);
    const Slot b = inspect(keyB_, imageB);
    scanned_ = true; newest_ = -1; gen_ = 0;
    bad_[0] = a.exists && !a.valid; bad_[1] = b.exists && !b.valid;
    uint8_t proof[8];
    size_t proofLen = 0;
    const auto status = head_ ? store_.read(head_, proof, sizeof proof, proofLen) : ReadResult::NotFound;
    if (!a.exists && !b.exists)
        return status == ReadResult::NotFound ? LoadResult::Empty : LoadResult::Corrupt;
    if (!a.valid && !b.valid) return LoadResult::Corrupt;
    const bool useA = a.valid && (!b.valid || a.gen >= b.gen);
    const uint8_t* src = useA ? imageA : imageB; const Slot& s = useA ? a : b;
    if (s.len > cap) return LoadResult::Corrupt;
    newest_ = useA ? 0 : 1; gen_ = s.gen;              // known even when refused below: the next save replaces the bad copy
    if (a.unreadable || b.unreadable) return LoadResult::Corrupt; // the unreadable copy may be the newer one
    if (head_) {
        if (status == ReadResult::NotFound) {
            // Legacy only. A damaged peer could hide a later committed edit.
            if (damaged() || src[4] != kRecordVersion ||
                (a.valid && imageA[4] != kRecordVersion) ||
                (b.valid && imageB[4] != kRecordVersion)) return LoadResult::Corrupt;
        } else if (status != ReadResult::Ok || proofLen != sizeof proof ||
                   src[4] != kCommittedVersion || get32(proof) != s.gen ||
                   get32(proof + 4) != crc32(src, kHdr + s.len)) {
            return LoadResult::Corrupt;
        }
    }
    if (out) memcpy(out, src + kHdr, s.len);
    len = s.len;
    return LoadResult::Ok;
}

bool RedundantRecord::save(const uint8_t* data, size_t len) {
    if (len > kMaxRecordPayload) return false;
    if (head_ || !scanned_) { // learn the newest slot first so we never overwrite it
        size_t n;
        if (scan(nullptr, kMaxRecordPayload, n) == LoadResult::Corrupt && head_) return false;
    }
    if (gen_ == UINT32_MAX) return false;
    auto& buf = imageA;
    const uint16_t version = head_ ? kCommittedVersion : kRecordVersion;
    put32(buf, magic_); buf[4] = version; buf[5] = version >> 8; buf[6] = len; buf[7] = len >> 8;
    put32(buf + 8, gen_ + 1); put32(buf + 12, crc32(data, len));
    memcpy(buf + kHdr, data, len);
    const int target = newest_ == 0 ? 1 : 0;           // the older (or empty) slot
    // Both copies bad: replace both, or an old one that becomes readable again could outrank this save.
    if (!store_.write(target == 0 ? keyA_ : keyB_, buf, kHdr + len) ||
        (bad_[1 - target] && !store_.write(target == 0 ? keyB_ : keyA_, buf, kHdr + len))) {
        scanned_ = false;                              // slot state unknown: rescan before next save
        return false;
    }
    if (head_) {
        // Publish last. A torn inactive slot leaves the previous proof usable.
        // A complete new image with an absent/torn/old proof requires recovery.
        uint8_t proof[8];
        put32(proof, gen_ + 1);
        put32(proof + 4, crc32(buf, kHdr + len));
        if (!store_.write(head_, proof, sizeof proof)) {
            scanned_ = false;
            return false;
        }
    }
    newest_ = target; ++gen_; bad_[0] = bad_[1] = false;
    return true;
}

void DurableIdAllocator::begin() {
    Counters primary{}, floor{};
    const LoadResult a = obj_.load(primary), b = floor_.load(floor);
    history_ = a == LoadResult::Ok || b == LoadResult::Ok;
    ok_ = a != LoadResult::Corrupt && b != LoadResult::Corrupt;
    for (int i = 0; i < 2; ++i)
        c_.v[i] = primary.v[i] > floor.v[i] ? primary.v[i] : floor.v[i];
}

bool DurableIdAllocator::next(IdKind kind, uint32_t& out) {
    if (!ok_) return false;
    const int i = kind == IdKind::Device ? 0 : 1;
    if (c_.v[i] >= 999999u) return false;
    Counters n = c_; ++n.v[i];
    // A cut between writes can skip a number. Neither record alone can lose a published ID.
    if (!obj_.save(n) || !floor_.save(n)) return false;
    history_ = true;
    c_ = n; out = n.v[i];
    return true;
}
}
