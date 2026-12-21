#include "Provision.h"
#include <string.h>
namespace garden {
namespace {
bool printable(const char* s, size_t minLen, size_t maxLen) {
    if (!s) return false;
    const size_t n = strnlen(s, maxLen + 1);
    if (n < minLen || n > maxLen) return false;
    for (size_t i = 0; i < n; ++i) if (static_cast<unsigned char>(s[i]) < 32 || static_cast<unsigned char>(s[i]) > 126) return false;
    return true;
}
}
// Keep the original A/B payload for ordinary stores. Only an explicit USB
// addition of the first admin to four operators appends a fifth AuthUser.
constexpr size_t kOriginalBytes = offsetof(AuthState, users) + kMaxUsers * sizeof(AuthUser);
bool DurableAuthStore::save(const AuthState& s) {
    if (blocked_ || !AuthService::validSnapshot(s)) return false;
    return obj_.save(reinterpret_cast<const uint8_t*>(&s), s.count <= kMaxUsers ? kOriginalBytes : sizeof s);
}

LoadResult DurableAuthStore::load(AuthState& out) {
    AuthState candidate = {};
    size_t len = 0;
    LoadResult r = obj_.load(reinterpret_cast<uint8_t*>(&candidate), sizeof candidate, len);
    if (r == LoadResult::Ok) {
        const size_t expected = candidate.count <= kMaxUsers ? kOriginalBytes : sizeof candidate;
        if (len != expected || !AuthService::validSnapshot(candidate)) r = LoadResult::Corrupt;
        else out = candidate;
    }
    blocked_ = r == LoadResult::Corrupt;
    return r;
}

bool validSsid(const char* s) { return printable(s, 1, 32); }
bool validWifiPass(const char* s) { return printable(s, 8, 63); }

LoadResult DurableWifiStore::load(WifiConfig& out) {
    WifiConfig c; const LoadResult r = obj_.load(c);
    if (r != LoadResult::Ok) { memset(&c, 0, sizeof c); return r; }
    if (c.version != 1 || !memchr(c.ssid, 0, sizeof c.ssid) || !memchr(c.pass, 0, sizeof c.pass) || !validSsid(c.ssid) || !validWifiPass(c.pass)) { memset(&c, 0, sizeof c); return LoadResult::Corrupt; }
    out = c; memset(&c, 0, sizeof c);
    return LoadResult::Ok;
}

Status WifiStaging::setSsid(const char* s) {
    if (!validSsid(s)) return Status::InvalidPayload;
    memset(c_.ssid, 0, sizeof c_.ssid); strcpy(c_.ssid, s); haveSsid_ = true; return Status::Ok;
}
Status WifiStaging::setPass(const char* p) {
    if (!validWifiPass(p)) return Status::InvalidPayload;
    memset(c_.pass, 0, sizeof c_.pass); strcpy(c_.pass, p); havePass_ = true; return Status::Ok;
}
Status WifiStaging::commit(DurableWifiStore& store) {
    if (!haveSsid_ || !havePass_) return Status::InvalidPayload;
    c_.version = 1;
    const bool ok = store.save(c_);
    wipe();
    return ok ? Status::Ok : Status::StorageError;
}
void WifiStaging::wipe() { memset(&c_, 0, sizeof c_); haveSsid_ = havePass_ = false; }
}
