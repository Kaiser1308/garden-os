#pragma once
// M6c: thread-safe entry point for the network task. ApiService, ConfigManager, TaskManager and the supervisor are NOT thread
// safe; the whole firmware shares ONE lock (taken by the loop for each pass and by the gateway for each request). A request holds
// the lock only for ApiService::handle (bounded, milliseconds). The expensive password hash of a login runs between two short
// locked phases, with the lock released, on the network task (never the safety loop).
#include "Api.h"
namespace garden {
class Lockable { public: virtual ~Lockable() = default; virtual void lock() = 0; virtual void unlock() = 0; };

class ApiGateway : public ApiHandler {
public:
    ApiGateway(ApiService& api, AuthService& auth, PasswordHasher& hasher, Lockable& lock, SoftwareCutoff* cutoff = nullptr, uint32_t (*clock)() = nullptr) : cutoff_(cutoff), clock_(clock),  api_(api), auth_(auth), hasher_(hasher), lock_(lock) { if (clock) auth_.setSessionClock(clock); }
    void setLoginClock(uint32_t (*clock)()) { loginClock_ = clock; }
    void handle(const ApiRequest& req, uint32_t now, ApiResponse& out) override;
private:
    SoftwareCutoff* cutoff_;
    uint32_t (*loginClock_)() = nullptr;
    uint32_t (*clock_)();
    ApiService& api_; AuthService& auth_; PasswordHasher& hasher_; Lockable& lock_;
};

// Provisioning from the serial console: salt + hash phases outside the lock, durable account creation under it.
// Runs on a worker (never the loop). Returns Ok, Busy (hasher/rate), InvalidPayload, LimitReached or StorageError.
Status provisionUser(AuthService& auth, PasswordHasher& hasher, Lockable& lock, const char* name, const char* password, Role role, const IrrigationEngine* engine = nullptr);
}
