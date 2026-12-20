#pragma once
// M6c: provisioning data + durable stores for Wi-Fi settings and application accounts. Host-testable.
// Wi-Fi credentials live in a DEDICATED NVS namespace (see NvsBlobStore ctor). Accounts are stored only as salted PBKDF2 hashes.
// Neither store is encrypted at rest (flash encryption is not enabled; owner approval required): physical flash access exposes them.
#include "Api.h"
#include "Storage.h"
namespace garden {

struct WifiConfig { uint8_t version; char ssid[33]; char pass[64]; };   // WPA2/3 passphrase 8..63 chars; open networks are refused
bool validSsid(const char* s);        // 1..32 printable ASCII
bool validWifiPass(const char* s);    // 8..63 printable ASCII

class DurableWifiStore {
public:
    explicit DurableWifiStore(BlobStore& s) : obj_(s, "wifi", 0x47574946u) {}
    LoadResult load(WifiConfig& out);          // Ok only for a fully valid record; anything else => not provisioned
    bool save(const WifiConfig& c) { return obj_.save(c); }
private:
    DurableObject<WifiConfig> obj_;
};

class DurableAuthStore : public AuthStore {
public:
    explicit DurableAuthStore(BlobStore& s) : obj_(s, "auth", 0x47415554u) {}
    bool save(const AuthState& s) override { return !blocked_ && obj_.save(s); }
    // Corrupt => refuse saves until a load succeeds: RAM has 0 users and would overwrite existing accounts.
    LoadResult load(AuthState& out) { const LoadResult r = obj_.load(out); blocked_ = r == LoadResult::Corrupt; return r; }
private:
    bool blocked_ = false;
    DurableObject<AuthState> obj_;
};

// Console staging: SSID and passphrase arrive on separate commands, are never echoed or logged, and are wiped after commit.
class WifiStaging {
public:
    ~WifiStaging() { wipe(); }
    Status setSsid(const char* s);
    Status setPass(const char* p);
    Status commit(DurableWifiStore& store);    // needs both; InvalidPayload otherwise; StorageError if not durable
    void wipe();
private:
    WifiConfig c_ = {}; bool haveSsid_ = false, havePass_ = false;
};

// The network server may start only when Wi-Fi settings AND an administrator exist AND crypto works.
inline bool provisioned(bool wifiOk, const AuthService& auth, bool cryptoOk) { return wifiOk && auth.hasAdmin() && cryptoOk; }
}
