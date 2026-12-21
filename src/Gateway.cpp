#include "Gateway.h"
#include "Json.h"
#include <string.h>
namespace garden {
namespace {
struct Guard { Lockable& l; explicit Guard(Lockable& x) : l(x) { l.lock(); } ~Guard() { l.unlock(); } };
}

void ApiGateway::handle(const ApiRequest& req, uint32_t now, ApiResponse& out) {
    const bool isLogin = req.method && req.path && !strcmp(req.method, "POST") && !strcmp(req.path, "/api/v1/auth/login");
    JsonObject body;
    if (isLogin && req.body && req.bodyLen <= kApiBodyMax && body.parse(req.body, req.bodyLen)) {
        const JsonField* u = body.get("username"); const JsonField* p = body.get("password");
        if (u && p && u->type == JsonType::String && p->type == JsonType::String) {
            char name[sizeof u->str]; char pw[sizeof p->str];
            memcpy(name, u->str, sizeof name); memcpy(pw, p->str, sizeof pw);
            name[sizeof name - 1] = 0; pw[sizeof pw - 1] = 0;
            LoginPre pre; memset(&pre, 0, sizeof pre);
            uint8_t salt[16]; uint32_t it = 0;
            const size_t pwLen = strlen(pw);
            { Guard g(lock_); pre.st = auth_.loginPrepare(name, loginClock_ ? loginClock_() : now, salt, it); }
            if (pre.st == Status::Ok) {                       // hash with the lock RELEASED
                if (pwLen == 0 || pwLen > kPasswordMax) {
                    pre.st = Status::InvalidPayload;          // invalid password length: 401 + rate-limited, never 503
                } else {
                    const CryptoResult cr = hasher_.hash(salt, it, pw, pre.hash);
                    if (cr != CryptoResult::Ok) { memset(pre.hash, 0, sizeof pre.hash); pre.st = cr == CryptoResult::Busy ? Status::Busy : Status::StorageError; }
                }
            }
            memset(pw, 0, sizeof pw);
            { Guard g(lock_); api_.handleLogin(req, pre, loginClock_ ? loginClock_() : now, out); }
            memset(&pre, 0, sizeof pre);
            return;
        }
    }
    // Validate the exact global route and JSON before touching the pins.
    // Session access is separately serialized, never held while taking lock_.
    const bool stop = cutoff_ && req.method && !strcmp(req.method, "POST") &&
        req.path && !strcmp(req.path, "/api/v1/system/stop") &&
        (!req.bodyLen || (req.body && req.bodyLen <= kApiBodyMax && body.parse(req.body, req.bodyLen))) &&
        auth_.check(req.token, clock_ ? clock_() : now) != Role::None;
    if (stop) cutoff_->hold();
    Guard g(lock_);
    api_.handle(req, clock_ ? clock_() : now, out);
    if (stop) cutoff_->release();
}

Status provisionUser(AuthService& auth, PasswordHasher& hasher, Lockable& lock, const char* name, const char* password, Role role, const IrrigationEngine* engine) {
    uint8_t salt[16]; uint32_t it = 0; uint8_t h[32];
    Status s;
    { Guard g(lock); s = auth.addUserPrepare(name, password, role, salt, it); }
    if (s != Status::Ok) return s;
    const CryptoResult cr = hasher.hash(salt, it, password, h);
    if (cr != CryptoResult::Ok) { memset(h, 0, sizeof h); return cr == CryptoResult::Busy ? Status::Busy : Status::StorageError; }
    { Guard g(lock); s = engine && engine->state() != State::Locked ? Status::Busy : auth.addUserFinish(name, role, salt, it, h); }
    memset(h, 0, sizeof h);
    return s;
}
}
