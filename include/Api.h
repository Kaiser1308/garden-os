#pragma once
#include <mutex>
// M6a: transport-independent REST service (docs/API_SPEC.md). No HTTP server, no heap, no blocking, no GPIO.
// A transport (M7/M8: ESP32 HTTP server on the trusted LAN only) fills ApiRequest, calls ApiService::handle() from the
// single main-loop context, and writes the response. Handlers only call the services that already enforce the safety
// invariants (ConfigManager, TaskManager, SafetySupervisor); the API never touches the driver or GPIO.
//
// Proposed request schemas are FLAT JSON (no nested "settings"); they are not final until tested end to end.
// Physical STOP stays independent of the API (SafetySupervisor); API STOP uses the same emergencyStop path.
#include "EventLog.h"
#include "Json.h"
#include "Safety.h"
#include "Scheduler.h"
#include "TaskQueue.h"
namespace garden {

constexpr const char* kFirmwareVersion = "0.1.0-alpha";
constexpr size_t kApiBodyMax = 8192;     // request body cap (413 above)
constexpr size_t kApiRespMax = 4096;
constexpr size_t kMaxUsers = 4;
constexpr size_t kAuthCapacity = kMaxUsers + 1; // extra slot only for a legacy store with four operators
constexpr size_t kMaxSessions = 4;
constexpr size_t kUserNameMax = 15;
constexpr size_t kPasswordMin = 8, kPasswordMax = 64;
constexpr uint32_t kSessionIdleMs = 30u * 60u * 1000u;
constexpr uint8_t kLoginFailLimit = 5;
constexpr uint32_t kLoginLockMs = 30000;
constexpr size_t kLogPageMax = 20;
constexpr size_t kDedupeSlots = 8;

enum class Role : uint8_t { None = 0, Operator = 1, Admin = 2 };

// Password hashing and randomness are injected: the ESP32 build uses mbedtls PBKDF2-HMAC-SHA256 and the hardware RNG.
// No default users and no built-in secrets exist anywhere in the firmware.
// A failed or refused hash is never an "accepted" or "rejected" password: callers must propagate it (fail closed).
enum class CryptoResult : uint8_t { Ok, Busy, Failed };
class PasswordHasher {
public:
    virtual ~PasswordHasher() = default;
    virtual CryptoResult hash(const uint8_t salt[16], uint32_t iterations, const char* password, uint8_t out[32]) = 0;
};
class RandomSource {
public:
    virtual ~RandomSource() = default;
    virtual bool fill(uint8_t* out, size_t n) = 0; // false = no entropy: callers fail closed
};

struct AuthUser { char name[kUserNameMax + 1]; uint8_t role; uint8_t version; uint32_t iterations; uint8_t salt[16]; uint8_t hash[32]; };
struct AuthState { uint32_t count; AuthUser users[kAuthCapacity]; };
class AuthStore { public: virtual ~AuthStore() = default; virtual bool save(const AuthState& s) = 0; }; // durable before success is reported
// Result of the password-hash phase of a login, computed OUTSIDE any lock (see Gateway.h).
struct LoginPre { Status st; uint8_t hash[32]; };

class AuthService {
public:
    AuthService(PasswordHasher& h, RandomSource& r, uint32_t iterations = 10000) : hasher_(h), rng_(r), iterations_(iterations) {}
    // Configure once before serving requests. Clock must never acquire the firmware lock.
    void setSessionClock(uint64_t (*clock)()) { if (clock) sessionClock_ = clock; }
    // Provisioning (not exposed through the API in M6a). Name 1..15 of [A-Za-z0-9_.-], password 8..64 printable.
    Status addUser(const char* name, const char* password, Role role);
    // Two-phase variants: the expensive hash happens between the phases, outside any lock / off the loop task.
    Status addUserPrepare(const char* name, const char* password, Role role, uint8_t (&salt)[16], uint32_t& iterations);
    Status addUserFinish(const char* name, Role role, const uint8_t (&salt)[16], uint32_t iterations, const uint8_t (&hash)[32]);
    Status loginPrepare(const char* name, uint32_t now, uint8_t (&salt)[16], uint32_t& iterations); // Busy = rate limited (no hashing needed)
    Status loginComplete(const char* name, const uint8_t (&hash)[32], uint32_t now, char (&token)[33], Role& role);
    Status loginReject(uint32_t now); // counts an invalid-length password as a failed login (401, not 503)
    void setStore(AuthStore* s) { store_ = s; }
    static bool validSnapshot(const AuthState& s);
    Status restore(const AuthState& s);   // validates untrusted snapshot; leaves current users untouched on failure
    // Ok: token (33 bytes incl NUL), role. InvalidPayload bad credentials; Busy = rate limited; StorageError = no entropy / full.
    Status login(const char* name, const char* password, uint32_t now, char (&token)[33], Role& role);
    void logout(const char* token);
    // Role::None when unknown/expired. Refreshes the idle timer.
    Role check(const char* token);
    bool hasAdmin() const;
    size_t userCount() const { return userCount_; }
private:
    typedef AuthUser User;
    AuthStore* store_ = nullptr;
    bool persist();
    bool canAppend(Role role) const;
    struct Session { bool used; char token[33]; Role role; uint64_t lastMs; };
    PasswordHasher& hasher_; RandomSource& rng_; uint32_t iterations_;
    User users_[kAuthCapacity]; size_t userCount_ = 0;
    static uint64_t monotonicMs();
    uint64_t (*sessionClock_)() = monotonicMs;
    std::mutex sessionMutex_;
    Session sessions_[kMaxSessions] = {};
    uint8_t fails_ = 0; uint32_t lockedAt_ = 0; bool locked_ = false;
};

struct ApiRequest {
    const char* method;   // "GET", "POST", "PUT", "DELETE"
    const char* path;     // e.g. "/api/v1/zones/zone_001" (no query)
    const char* query;    // "a=1&b=2" or nullptr
    const char* body;     // may be nullptr
    size_t bodyLen;
    const char* token;    // bearer token from the transport, or nullptr
};
struct ApiResponse { int status = 500; char body[kApiRespMax]; };

// What the API needs from the board (clock and diagnostics). Called with the firmware lock held, like everything else here.
class SystemPort {
public:
    virtual ~SystemPort() = default;
    virtual bool clockValid() = 0;
    virtual void localTime(char (&out)[20]) = 0;          // "YYYY-MM-DD HH:MM:SS"
    virtual Status setLocalTime(const char* s) = 0;       // InvalidPayload | ClockInvalid (chip not written) | StorageError | Ok
    virtual uint32_t freeHeap() = 0;
};

class ApiHandler { public: virtual ~ApiHandler() = default; virtual void handle(const ApiRequest& req, uint32_t now, ApiResponse& out) = 0; };
class ApiService : public ApiHandler {
public:
    ApiService(ConfigManager& cfg, TaskManager& tasks, SafetySupervisor& safety, EventLog& log, AuthService& auth, RandomSource& rng)
        : cfg_(cfg), tasks_(tasks), safety_(safety), log_(log), auth_(auth), rng_(rng) {}
    void attach(Scheduler& sched, SystemPort& port) { sched_ = &sched; port_ = &port; } // without it those routes answer 404
    // Draws the boot ID (clients must never replay a start across a boot). Call once after boot.
    void begin();
    uint32_t bootId() const { return bootId_; }
    void handle(const ApiRequest& req, uint32_t now, ApiResponse& out) override;
    // Login whose password hash was computed by the caller outside the lock.
    void handleLogin(const ApiRequest& req, const LoginPre& pre, uint32_t now, ApiResponse& out) { pre_ = &pre; handle(req, now, out); pre_ = nullptr; }
private:
    ConfigManager& cfg_; TaskManager& tasks_; SafetySupervisor& safety_; EventLog& log_; AuthService& auth_; RandomSource& rng_;
    Scheduler* sched_ = nullptr; SystemPort* port_ = nullptr;
    uint32_t bootId_ = 0; const LoginPre* pre_ = nullptr;
    struct Dedupe { bool used; char reqId[24]; uint32_t hash; uint32_t taskId; };
    Dedupe dedupe_[kDedupeSlots] = {}; size_t dedupeNext_ = 0;
    struct Ctx;
    void route(Ctx& c);
};
}
