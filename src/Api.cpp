#include "Api.h"
#include "Crypto.h"
#include <stdio.h>
#ifdef ARDUINO_ARCH_ESP32
#include <esp_timer.h>
#else
#include <chrono>
#endif
namespace garden {

// Sessions may go untouched for multiple millis() wraps. Never derive age from request ticks.
uint64_t AuthService::monotonicMs() {
#ifdef ARDUINO_ARCH_ESP32
    return static_cast<uint64_t>(esp_timer_get_time()) / 1000;
#else
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
#endif
}
namespace {
bool validUserName(const char* s) {
    const size_t n = s ? strlen(s) : 0;
    if (n == 0 || n > kUserNameMax) return false;
    for (; *s; ++s) { const char c = *s; if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-')) return false; }
    return true;
}
bool validPassword(const char* s) {
    const size_t n = s ? strlen(s) : 0;
    if (n < kPasswordMin || n > kPasswordMax) return false;
    for (; *s; ++s) if (static_cast<unsigned char>(*s) < 32 || *s == 127) return false;
    return true;
}
bool ctEqual(const uint8_t* a, const uint8_t* b, size_t n) { uint8_t d = 0; for (size_t i = 0; i < n; ++i) d |= a[i] ^ b[i]; return d == 0; }
bool ctEqualStr(const char* a, const char* b, size_t n) { return ctEqual(reinterpret_cast<const uint8_t*>(a), reinterpret_cast<const uint8_t*>(b), n); }
}

bool AuthService::hasAdmin() const {
    for (size_t i = 0; i < userCount_; ++i)
        if (users_[i].role == static_cast<uint8_t>(Role::Admin)) return true;
    return false;
}

bool AuthService::canAppend(Role role) const {
    if (userCount_ < kMaxUsers - 1) return true;
    if (userCount_ == kMaxUsers - 1) return role == Role::Admin || hasAdmin();
    return userCount_ == kMaxUsers && role == Role::Admin && !hasAdmin();
}

bool AuthService::persist() {
    if (!store_) return true;
    static AuthState s; memset(&s, 0, sizeof s); s.count = static_cast<uint32_t>(userCount_);
    for (size_t i = 0; i < userCount_; ++i) s.users[i] = users_[i];
    return store_->save(s);
}

Status AuthService::addUserPrepare(const char* name, const char* password, Role role, uint8_t (&salt)[16], uint32_t& iterations) {
    if (!validUserName(name) || (role != Role::Operator && role != Role::Admin) || !validPassword(password)) return Status::InvalidPayload;
    for (size_t i = 0; i < userCount_; ++i) if (strcmp(users_[i].name, name) == 0) return Status::InvalidPayload;
    if (!canAppend(role)) return Status::LimitReached;
    if (!rng_.fill(salt, 16)) return Status::StorageError;
    iterations = iterations_;
    return Status::Ok;
}

Status AuthService::addUserFinish(const char* name, Role role, const uint8_t (&salt)[16], uint32_t iterations, const uint8_t (&hash)[32]) {
    if (!validUserName(name) || (role != Role::Operator && role != Role::Admin) || iterations < kPbkdf2MinIterations || iterations > kPbkdf2MaxIterations) return Status::InvalidPayload;
    for (size_t i = 0; i < userCount_; ++i) if (strcmp(users_[i].name, name) == 0) return Status::InvalidPayload;
    if (!canAppend(role)) return Status::LimitReached;
    User& u = users_[userCount_];
    memset(&u, 0, sizeof u);
    strcpy(u.name, name); u.role = static_cast<uint8_t>(role); u.version = 1; u.iterations = iterations;
    memcpy(u.salt, salt, 16); memcpy(u.hash, hash, 32);
    ++userCount_;
    if (!persist()) { --userCount_; memset(&users_[userCount_], 0, sizeof(User)); return Status::StorageError; } // not durable => not created
    return Status::Ok;
}

Status AuthService::addUser(const char* name, const char* password, Role role) {
    uint8_t salt[16]; uint32_t it = 0; uint8_t h[32];
    Status s = addUserPrepare(name, password, role, salt, it);
    if (s != Status::Ok) return s;
    const CryptoResult cr = hasher_.hash(salt, it, password, h);
    if (cr != CryptoResult::Ok) { memset(h, 0, sizeof h); return cr == CryptoResult::Busy ? Status::Busy : Status::StorageError; }
    s = addUserFinish(name, role, salt, it, h);
    memset(h, 0, sizeof h);
    return s;
}

bool AuthService::validSnapshot(const AuthState& s) {
    if (s.count > kAuthCapacity) return false;
    if (s.count == kAuthCapacity) {
        for (size_t i = 0; i < kMaxUsers; ++i)
            if (s.users[i].role != static_cast<uint8_t>(Role::Operator)) return false;
        if (s.users[kMaxUsers].role != static_cast<uint8_t>(Role::Admin)) return false;
    }
    for (uint32_t i = 0; i < s.count; ++i) {
        const AuthUser& u = s.users[i];
        if (memchr(u.name, 0, sizeof u.name) == nullptr || !validUserName(u.name)) return false;
        if (u.role != static_cast<uint8_t>(Role::Admin) && u.role != static_cast<uint8_t>(Role::Operator)) return false;
        if (u.version != 1 || u.iterations < kPbkdf2MinIterations || u.iterations > kPbkdf2MaxIterations) return false;
        for (uint32_t j = 0; j < i; ++j) if (!strcmp(s.users[j].name, u.name)) return false;
    }
    return true;
}

Status AuthService::restore(const AuthState& s) {
    if (!validSnapshot(s)) return Status::InvalidPayload;
    memset(users_, 0, sizeof users_);
    for (uint32_t i = 0; i < s.count; ++i) users_[i] = s.users[i];
    userCount_ = s.count;
    return Status::Ok;
}

Status AuthService::loginPrepare(const char* name, uint32_t now, uint8_t (&salt)[16], uint32_t& iterations) {
    if (locked_) {
        if (now - lockedAt_ < kLoginLockMs) return Status::Busy;
        locked_ = false; fails_ = 0;
    }
    // Unknown users get a dummy salt so the caller always hashes once and timing does not reveal which names exist.
    const User* u = nullptr;
    for (size_t i = 0; i < userCount_; ++i) if (name && strcmp(users_[i].name, name) == 0) u = &users_[i];
    if (u) { memcpy(salt, u->salt, 16); iterations = u->iterations; }
    else { memset(salt, 0, 16); iterations = iterations_; }
    return Status::Ok;
}

Status AuthService::loginComplete(const char* name, const uint8_t (&h)[32], uint32_t now, char (&token)[33], Role& role) {
    if (locked_) {
        if (now - lockedAt_ < kLoginLockMs) return Status::Busy;
        locked_ = false; fails_ = 0;
    }
    const User* u = nullptr;
    for (size_t i = 0; i < userCount_; ++i) if (name && strcmp(users_[i].name, name) == 0) u = &users_[i];
    const bool ok = u && ctEqual(h, u->hash, 32);
    if (!ok) {
        if (++fails_ >= kLoginFailLimit) { locked_ = true; lockedAt_ = now; }
        return Status::InvalidPayload;
    }
    fails_ = 0;
    std::lock_guard<std::mutex> guard(sessionMutex_);
    // STOP can refresh lastMs outside the firmware lock. Sample under the same mutex.
    const uint64_t sessionNow = sessionClock_();
    Session* slot = nullptr;
    for (size_t i = 0; i < kMaxSessions; ++i) {
        Session& s = sessions_[i];
        if (s.used && sessionNow - s.lastMs >= kSessionIdleMs) s.used = false; // expired
        if (!s.used && !slot) slot = &s;
    }
    if (!slot) return Status::LimitReached;                    // no eviction: an attacker must not kick a real operator out
    uint8_t rnd[16];
    if (!rng_.fill(rnd, sizeof rnd)) return Status::StorageError;
    static const char* H = "0123456789abcdef";
    for (size_t i = 0; i < 16; ++i) { slot->token[2 * i] = H[rnd[i] >> 4]; slot->token[2 * i + 1] = H[rnd[i] & 15]; }
    slot->token[32] = 0; slot->used = true; slot->role = static_cast<Role>(u->role); slot->lastMs = sessionNow;
    memcpy(token, slot->token, 33); role = slot->role;
    return Status::Ok;
}

Status AuthService::loginReject(uint32_t now) {
    if (locked_) {
        if (now - lockedAt_ < kLoginLockMs) return Status::Busy;
        locked_ = false; fails_ = 0;
    }
    if (++fails_ >= kLoginFailLimit) { locked_ = true; lockedAt_ = now; }
    return Status::InvalidPayload;
}

Status AuthService::login(const char* name, const char* password, uint32_t now, char (&token)[33], Role& role) {
    uint8_t salt[16]; uint32_t it = 0; uint8_t h[32];
    const Status p = loginPrepare(name, now, salt, it);
    if (p != Status::Ok) return p;
    const size_t pwLen = password ? strlen(password) : 0;
    if (pwLen == 0 || pwLen > kPasswordMax) return loginReject(now); // cannot match any account; 401, never 503
    const CryptoResult cr = hasher_.hash(salt, it, password, h);
    if (cr != CryptoResult::Ok) { memset(h, 0, sizeof h); return cr == CryptoResult::Busy ? Status::Busy : Status::StorageError; } // never counted as a wrong password
    const Status s = loginComplete(name, h, now, token, role);
    memset(h, 0, sizeof h);
    return s;
}

void AuthService::logout(const char* token) {
    if (!token || strlen(token) != 32) return;
    std::lock_guard<std::mutex> guard(sessionMutex_);
    for (size_t i = 0; i < kMaxSessions; ++i) if (sessions_[i].used && ctEqualStr(sessions_[i].token, token, 32)) sessions_[i].used = false;
}

Role AuthService::check(const char* token) {
    if (!token || strlen(token) != 32) return Role::None;
    std::lock_guard<std::mutex> guard(sessionMutex_);
    const uint64_t sessionNow = sessionClock_();
    Role found = Role::None;
    for (size_t i = 0; i < kMaxSessions; ++i) {
        Session& s = sessions_[i];
        if (!s.used) continue;
        if (sessionNow - s.lastMs >= kSessionIdleMs) { s.used = false; continue; }
        if (ctEqualStr(s.token, token, 32)) { s.lastMs = sessionNow; found = s.role; }
    }
    return found;
}

// ---------------------------------------------------------------- API
struct ApiService::Ctx {
    const ApiRequest& req; uint32_t now; ApiResponse& out;
    Role role; JsonObject body; bool haveBody;
    const char* seg[4]; size_t nseg;     // path segments after /api/v1
    char pathBuf[96];
};

namespace {
struct ErrInfo { int http; const char* code; const char* msg; };
ErrInfo mapStatus(Status s) {
    switch (s) {
        case Status::InvalidPayload: return {422, "INVALID_PAYLOAD", "Dữ liệu không hợp lệ"};
        case Status::InvalidChannel: return {422, "INVALID_GPIO", "Kênh phần cứng không được hỗ trợ"};
        case Status::InvalidDuration: return {422, "INVALID_DURATION", "Thời lượng không hợp lệ"};
        case Status::DeviceNotFound: return {404, "DEVICE_NOT_FOUND", "Thiết bị không tồn tại"};
        case Status::ZoneNotFound: return {404, "ZONE_NOT_FOUND", "Khu vực không tồn tại"};
        case Status::TaskNotFound: return {404, "TASK_NOT_FOUND", "Tác vụ không tồn tại"};
        case Status::ScheduleNotFound: return {404, "AUTOMATION_NOT_FOUND", "Lịch tưới không tồn tại"};
        case Status::DeviceInUse: return {409, "DEVICE_IN_USE", "Thiết bị đang được dùng"};
        case Status::ChannelInUse: return {409, "CHANNEL_IN_USE", "Kênh đã được dùng"};
        case Status::DeviceBound: return {409, "DEVICE_IN_USE", "Thiết bị đang gắn với khu vực"};
        case Status::DeviceDisabled: return {409, "DEVICE_DISABLED", "Thiết bị đang tắt"};
        case Status::ZoneDisabled: return {409, "ZONE_DISABLED", "Khu vực đang tắt"};
        case Status::LimitReached: return {409, "LIMIT_REACHED", "Đã đạt giới hạn"};
        case Status::RevisionConflict: return {409, "REVISION_CONFLICT", "Cấu hình đã thay đổi, hãy tải lại"};
        case Status::StorageError: return {500, "STORAGE_ERROR", "Lỗi lưu trữ"};
        case Status::IdExhausted: return {503, "STORAGE_ERROR", "Không thể cấp mã mới"};
        case Status::SystemLocked: return {409, "SYSTEM_LOCKED", "Hệ thống đang khóa"};
        case Status::Busy: return {409, "BUSY", "Hệ thống đang bận"};
        case Status::DuplicateTask: return {409, "DUPLICATE_TASK", "Khu vực đã có tác vụ đang chạy hoặc chờ"};
        case Status::QueueFull: return {409, "QUEUE_FULL", "Hàng đợi đầy"};
        case Status::ClockInvalid: return {409, "CLOCK_INVALID", "Đồng hồ chưa hợp lệ"};
        case Status::Paused: return {409, "PAUSED", "Lịch tự động đang tạm dừng"};
        case Status::DailyLimitExceeded: return {409, "DAILY_LIMIT_EXCEEDED", "Đã vượt giới hạn tưới trong ngày"};
        case Status::MidnightGuard: return {409, "CLOCK_INVALID", "Quá gần nửa đêm, không thể bắt đầu"};
        case Status::SafetyFault: return {409, "SAFETY_FAULT", "Hệ thống đang ở trạng thái lỗi an toàn"};
        case Status::StopActive: return {409, "STOP_ACTIVE", "Nút dừng khẩn đang được nhấn hoặc chưa nhả"};
        case Status::OutputActive: return {409, "OUTPUT_ACTIVE", "Đầu ra vẫn đang bật, không thể kích hoạt lại"};
        default: return {500, "INTERNAL", "Lỗi nội bộ"};
    }
}
void failRaw(ApiResponse& o, int http, const char* code, const char* msg) {
    o.status = http;
    JsonOut w(o.body, sizeof o.body);
    w.raw("{\"success\":false,\"data\":null,\"error\":"); w.beginObj(); w.kv("code", code); w.kv("message", msg); w.endObj(); w.raw("}");
}
template <class T> void failData(ApiResponse& o, const char* code, const char* msg, const char* key, T value) { // 409 with one value the client needs
    o.status = 409;
    JsonOut w(o.body, sizeof o.body);
    w.beginObj(); w.kvBool("success", false); w.key("data"); w.beginObj(); w.kv(key, value); w.endObj();
    w.key("error"); w.beginObj(); w.kv("code", code); w.kv("message", msg); w.endObj(); w.endObj();
}
void fail(ApiResponse& o, Status s) { const ErrInfo e = mapStatus(s); failRaw(o, e.http, e.code, e.msg); }
const char* taskStatusName(TaskStatus s) {
    switch (s) { case TaskStatus::Queued: return "queued"; case TaskStatus::Running: return "running"; case TaskStatus::Completed: return "completed";
    case TaskStatus::Cancelled: return "cancelled"; case TaskStatus::Expired: return "expired"; default: return "failed"; }
}
const char* reasonName(StopReason r) {
    switch (r) { case StopReason::DurationReached: return "duration_reached"; case StopReason::ManualStop: return "manual_stop";
    case StopReason::EmergencyStop: return "emergency_stop"; case StopReason::ZoneDisabled: return "zone_disabled";
    case StopReason::ConfigChanged: return "config_changed"; case StopReason::QueueTimeout: return "queue_timeout";
    case StopReason::Paused: return "paused"; case StopReason::ValidationFailed: return "validation_failed";
    case StopReason::DailyLimitReached: return "daily_limit_reached"; case StopReason::StorageFault: return "storage_fault";
    case StopReason::ClockInvalid: return "clock_invalid"; default: return "none"; }
}
const char* modeName(SafetyMode m) { return m == SafetyMode::Ready ? "ready" : m == SafetyMode::Fault ? "fault" : "locked"; }
const char* faultName(uint8_t r) {
    switch (static_cast<FaultReason>(r)) { case FaultReason::BootCheck: return "boot_check"; case FaultReason::LoopStall: return "loop_stall";
    case FaultReason::StopAsserted: return "stop_asserted"; case FaultReason::Manual: return "manual"; case FaultReason::Storage: return "storage";
    case FaultReason::Watchdog: return "watchdog"; default: return "none"; }
}
void taskJson(JsonOut& w, const Task& t, uint32_t now) {
    char id[kIdLen]; TaskManager::formatId(t.id, id);
    w.beginObj(); w.kv("task_id", id); w.kv("zone_id", t.zoneId); w.kv("source", t.source == TaskSource::Manual ? "manual" : "scheduled");
    w.kv("status", taskStatusName(t.status)); w.kv("duration_sec", t.durationSec);
    if (t.scheduleId[0]) w.kv("automation_id", t.scheduleId);
    if (t.status == TaskStatus::Running) { // the request may have read the time just before the start: never below zero elapsed
        const int32_t ms = static_cast<int32_t>(now - t.startedMs); const uint32_t el = ms > 0 ? static_cast<uint32_t>(ms) / 1000u : 0;
        w.kv("remaining_sec", el >= t.durationSec ? 0u : t.durationSec - el);
    }
    if (t.reason != StopReason::None) w.kv("stop_reason", reasonName(t.reason));
    w.endObj();
}
void zoneJson(JsonOut& w, const ZoneConfig& z) {
    w.beginObj(); w.kv("id", z.id); w.kv("name", z.name); w.kv("description", z.description); w.kv("icon", z.icon);
    w.kv("device_id", z.deviceId); w.kvBool("enabled", z.enabled); w.kv("default_duration_sec", z.defaultSec);
    w.kv("max_duration_sec", z.maxSec); w.kv("daily_limit_sec", z.dailyLimitSec); w.kv("priority", z.priority); w.endObj();
}
void deviceJson(JsonOut& w, const DeviceConfig& d) {
    w.beginObj(); w.kv("id", d.id); w.kv("name", d.name); w.kv("channel", d.channel); w.kvBool("enabled", d.enabled); w.endObj();
}
bool parseTaskId(const char* s, uint32_t& out) {
    if (strncmp(s, "task_", 5) != 0 || !s[5]) return false;
    uint32_t v = 0; for (const char* p = s + 5; *p; ++p) { if (*p < '0' || *p > '9' || v > 99999) return false; v = v * 10 + static_cast<uint32_t>(*p - '0'); }
    return v > 0 && (out = v, true);
}
// Automations are flat: one weekly trigger, one irrigate action. days = digits 1 (Monday) .. 7 (Sunday), e.g. "135".
void automationJson(JsonOut& w, const Schedule& s) {
    char t[8], d[8]; size_t n = 0;
    snprintf(t, sizeof t, "%02u:%02u", static_cast<unsigned>(s.minuteOfDay / 60 % 24), static_cast<unsigned>(s.minuteOfDay % 60));
    for (int i = 0; i < 7; ++i) if (s.weekdayMask & (1u << i)) d[n++] = static_cast<char>('1' + i);
    d[n] = 0;
    w.beginObj(); w.kv("id", s.id); w.kv("zone_id", s.zoneId); w.kvBool("enabled", s.enabled); w.kv("time", t); w.kv("days", d);
    w.kv("duration_sec", s.durationSec); w.endObj();
}
bool parseTime(const char* s, uint16_t& out) { // exactly HH:MM
    if (strlen(s) != 5 || s[2] != ':') return false;
    for (int i = 0; i < 5; ++i) if (i != 2 && (s[i] < '0' || s[i] > '9')) return false;
    const int h = (s[0] - '0') * 10 + s[1] - '0', m = (s[3] - '0') * 10 + s[4] - '0';
    out = static_cast<uint16_t>(h * 60 + m);
    return h < 24 && m < 60;
}
bool parseDays(const char* s, uint8_t& mask) {
    mask = 0;
    for (; *s; ++s) { if (*s < '1' || *s > '7' || (mask & (1u << (*s - '1')))) return false; mask = static_cast<uint8_t>(mask | (1u << (*s - '1'))); }
    return mask != 0;
}
bool queryUint(const char* q, const char* key, uint32_t& out) { // exact key match; digits only
    if (!q) return false;
    const size_t kl = strlen(key);
    for (const char* p = q; *p;) {
        if (strncmp(p, key, kl) == 0 && p[kl] == '=') {
            const char* v = p + kl + 1; uint64_t n = 0; if (!*v || *v == '&') return false;
            for (; *v && *v != '&'; ++v) { if (*v < '0' || *v > '9') return false; n = n * 10 + static_cast<uint64_t>(*v - '0'); if (n > 0xFFFFFFFFull) return false; }
            out = static_cast<uint32_t>(n); return true;
        }
        while (*p && *p != '&') ++p;
        if (*p == '&') ++p;
    }
    return false;
}
void eventJson(JsonOut& w, const Event& e, const TaskManager& tasks) {
    const char* type = "task_finished";
    switch (e.type) { case EventType::FaultRaised: type = "fault_raised"; break; case EventType::Unlocked: type = "unlocked"; break;
    case EventType::FaultCleared: type = "fault_cleared"; break; case EventType::Rearmed: type = "rearmed"; break; default: break; }
    w.beginObj(); w.kv("seq", e.seq); w.kv("uptime_ms", e.tsMs); w.kv("type", type); w.kv("subject", e.subject);
    if (e.type == EventType::FaultRaised) w.kv("reason", faultName(e.reason));
    if (e.type == EventType::TaskFinished) {
        w.kv("status", taskStatusName(static_cast<TaskStatus>(e.status))); w.kv("reason", reasonName(static_cast<StopReason>(e.reason)));
        uint32_t id; const Task* t = parseTaskId(e.subject, id) ? tasks.find(id) : nullptr; // only recent tasks are still known
        if (t) { w.kv("zone_id", t->zoneId); w.kv("duration_sec", t->durationSec); }
    }
    w.endObj();
}
const JsonField* fld(const JsonObject& o, const char* k, JsonType t) { const JsonField* f = o.get(k); return f && f->type == t ? f : nullptr; }
uint32_t fnv(uint32_t h, const char* s) { for (; *s; ++s) { h ^= static_cast<unsigned char>(*s); h *= 16777619u; } return h; }
}

void ApiService::begin() {
    uint8_t b[4] = {0, 0, 0, 0};
    if (!rng_.fill(b, sizeof b)) bootId_ = 0;   // 0 = unknown; clients must treat it as "do not replay"
    else bootId_ = b[0] | (b[1] << 8) | (b[2] << 16) | (static_cast<uint32_t>(b[3]) << 24);
}

void ApiService::handle(const ApiRequest& req, uint32_t now, ApiResponse& out) {
    // Physical STOP first, before parsing, auth or any route: a STOP pressed since the last loop pass is latched and the
    // engine locked here, so no route (stop/cancel/pause tick the queue) can dispatch the next queued zone. Callers hold fwLock.
    safety_.enforceStop(now);
    out.status = 500; out.body[0] = 0;
    if (!req.method || !req.path) { failRaw(out, 400, "INVALID_PAYLOAD", "Yêu cầu không hợp lệ"); return; }
    if (req.bodyLen > kApiBodyMax) { failRaw(out, 413, "PAYLOAD_TOO_LARGE", "Nội dung quá lớn"); return; }
    static const char kBase[] = "/api/v1";
    if (strncmp(req.path, kBase, sizeof kBase - 1) != 0 || (req.path[7] != '/' && req.path[7] != 0)) { failRaw(out, 404, "NOT_FOUND", "Không tìm thấy"); return; }
    Ctx c{req, now, out, Role::None, JsonObject(), false, {nullptr}, 0, {0}};
    const size_t pl = strlen(req.path + 7);
    if (pl >= sizeof c.pathBuf) { failRaw(out, 404, "NOT_FOUND", "Không tìm thấy"); return; }
    memcpy(c.pathBuf, req.path + 7, pl + 1);
    for (char* p = c.pathBuf; *p;) {   // split on '/', reject empty segments
        if (*p != '/') { failRaw(out, 404, "NOT_FOUND", "Không tìm thấy"); return; }
        *p++ = 0;
        if (!*p || *p == '/') { failRaw(out, 404, "NOT_FOUND", "Không tìm thấy"); return; }
        if (c.nseg >= 4) { failRaw(out, 404, "NOT_FOUND", "Không tìm thấy"); return; }
        c.seg[c.nseg++] = p;
        while (*p && *p != '/') ++p;
    }
    const bool isLogin = c.nseg == 2 && !strcmp(c.seg[0], "auth") && !strcmp(c.seg[1], "login") && !strcmp(req.method, "POST");
    if (!isLogin) {
        c.role = auth_.check(req.token);
        if (c.role == Role::None) { failRaw(out, 401, "UNAUTHORIZED", "Cần đăng nhập"); return; }
    }
    if (req.body && req.bodyLen) {
        if (!c.body.parse(req.body, req.bodyLen)) { failRaw(out, 400, "INVALID_PAYLOAD", "JSON không hợp lệ"); return; }
        c.haveBody = true;
    }
    route(c);
}

void ApiService::route(Ctx& c) {
    ApiResponse& o = c.out; const char* m = c.req.method; const size_t n = c.nseg; const char* const* s = c.seg;
    const bool GET = !strcmp(m, "GET"), POST = !strcmp(m, "POST"), PUT = !strcmp(m, "PUT"), DEL = !strcmp(m, "DELETE");
    auto needAdmin = [&]() { if (c.role != Role::Admin) { failRaw(o, 403, "FORBIDDEN", "Không đủ quyền"); return true; } return false; };
    auto done = [&](JsonOut& w, int http) { // closes the envelope; overflow => 500
        w.raw(",\"error\":null}");
        if (w.overflowed()) failRaw(o, 500, "INTERNAL", "Phản hồi quá lớn"); else o.status = http;
    };
    auto begin = [&](JsonOut& w) { w.raw("{\"success\":true,\"data\":"); };
    auto notFound = [&]() { failRaw(o, 404, "NOT_FOUND", "Không tìm thấy"); };
    auto badMethod = [&]() { failRaw(o, 405, "METHOD_NOT_ALLOWED", "Phương thức không được hỗ trợ"); };
    // Manual start, shared by /irrigation/start and /automations/:id/run. Optional request_id in the body makes a retry harmless.
    auto start = [&](const char* zone, uint32_t dur, const char* schedId) {
        const JsonField* rq = c.haveBody ? c.body.get("request_id") : nullptr;
        if (rq && rq->type != JsonType::String) { fail(o, Status::InvalidPayload); return; }
        if (rq) { // request_id: 1..23 of [A-Za-z0-9_-]
            const size_t L = strlen(rq->str); bool ok = L >= 1 && L <= 23;
            for (const char* p = rq->str; ok && *p; ++p) ok = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-';
            if (!ok) { fail(o, Status::InvalidPayload); return; }
        }
        uint32_t h = fnv(2166136261u, zone); h = (h ^ dur) * 16777619u; if (schedId) h = fnv(h, schedId);
        if (rq) for (size_t i = 0; i < kDedupeSlots; ++i) if (dedupe_[i].used && !strcmp(dedupe_[i].reqId, rq->str)) {
            if (dedupe_[i].hash != h) { failRaw(o, 409, "REQUEST_ID_CONFLICT", "Mã yêu cầu đã dùng với nội dung khác"); return; }
            const Task* t = tasks_.find(dedupe_[i].taskId); // same request, same answer; no new task, no new energize
            if (t) { JsonOut w(o.body, sizeof o.body); begin(w); taskJson(w, *t, c.now); done(w, 202); return; }
            char tid[kIdLen]; TaskManager::formatId(dedupe_[i].taskId, tid); // finished and gone from the task history: still never run twice
            failData(o, "REQUEST_ALREADY_PROCESSED", "Yêu cầu này đã được xử lý", "task_id", tid); return;
        }
        if (safety_.stopActive()) { fail(o, Status::StopActive); return; } // live STOP read: wins even before the next poll
        uint32_t taskId;
        const Status st = tasks_.enqueue(zone, dur, TaskSource::Manual, c.now, taskId, schedId);
        if (st != Status::Ok) { fail(o, st); return; }
        if (rq) { Dedupe& dd = dedupe_[dedupeNext_]; dedupeNext_ = (dedupeNext_ + 1) % kDedupeSlots; dd.used = true; strcpy(dd.reqId, rq->str); dd.hash = h; dd.taskId = taskId; }
        const Task* t = tasks_.find(taskId);
        if (!t) { failRaw(o, 500, "INTERNAL", "Lỗi nội bộ"); return; }
        JsonOut w(o.body, sizeof o.body); begin(w); taskJson(w, *t, c.now); done(w, 202); return; // 202 = accepted, not "water is flowing"
    };

    if (n == 0) { notFound(); return; }

    // ---- auth
    if (!strcmp(s[0], "auth") && n == 2) {
        if (!strcmp(s[1], "login")) {
            if (!POST) { badMethod(); return; }
            const JsonField* u = fld(c.body, "username", JsonType::String); const JsonField* p = fld(c.body, "password", JsonType::String);
            if (!c.haveBody || !u || !p) { fail(o, Status::InvalidPayload); return; }
            char tok[33]; Role r;
            Status st;
            if (pre_) { st = pre_->st == Status::Ok ? auth_.loginComplete(u->str, pre_->hash, c.now, tok, r)
                : (pre_->st == Status::InvalidPayload ? auth_.loginReject(c.now) : pre_->st); }
            else st = auth_.login(u->str, p->str, c.now, tok, r);
            if (st == Status::Busy) { failRaw(o, 429, "RATE_LIMITED", "Thử lại sau"); return; }
            if (st == Status::InvalidPayload) { failRaw(o, 401, "UNAUTHORIZED", "Sai tên đăng nhập hoặc mật khẩu"); return; }
            if (st != Status::Ok) { failRaw(o, 503, "UNAVAILABLE", "Không thể tạo phiên"); return; }
            JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); w.kv("token", tok); w.kv("role", r == Role::Admin ? "admin" : "operator");
            w.kv("expires_in_sec", kSessionIdleMs / 1000); w.endObj(); done(w, 200); return;
        }
        if (!strcmp(s[1], "logout")) { if (!POST) { badMethod(); return; } auth_.logout(c.req.token); JsonOut w(o.body, sizeof o.body); begin(w); w.raw("{}"); done(w, 200); return; }
        if (!strcmp(s[1], "session")) {
            if (!GET) { badMethod(); return; }
            JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); w.kv("role", c.role == Role::Admin ? "admin" : "operator"); w.endObj(); done(w, 200); return;
        }
        notFound(); return;
    }

    // ---- system
    if (!strcmp(s[0], "system") && n == 2) {
        if (!strcmp(s[1], "status")) {
            if (!GET) { badMethod(); return; }
            JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj();
            w.kv("boot_id", bootId_); w.kv("mode", modeName(safety_.mode())); w.kvBool("paused", tasks_.automationPaused());
            w.kvBool("stop_latched", safety_.stopLatched()); w.kv("config_revision", cfg_.revision()); w.kv("queued", static_cast<uint32_t>(tasks_.queuedCount()));
            if (tasks_.running()) { w.key("active_task"); taskJson(w, *tasks_.running(), c.now); } else w.kvNull("active_task");
            if (sched_) {
                w.kv("schedule_revision", sched_->revision()); w.kvBool("clock_valid", port_->clockValid());
                char t[20]; if (port_->clockValid()) { port_->localTime(t); w.kv("time", t); } else w.kvNull("time");
            }
            w.endObj(); done(w, 200); return;
        }
        if (!strcmp(s[1], "config")) {
            if (!GET && !PUT) { badMethod(); return; }
            if (PUT) {
                if (needAdmin()) return;
                const JsonField* name = fld(c.body, "device_name", JsonType::String);
                const JsonField* rev = fld(c.body, "config_revision", JsonType::Number);
                if (!name || !rev || c.body.size() != 2) { fail(o, Status::InvalidPayload); return; }
                if (safety_.mode() == SafetyMode::Fault) { fail(o, Status::SafetyFault); return; }
                if (safety_.mode() != SafetyMode::Locked) {
                    failRaw(o, 409, "NOT_LOCKED", "Cần khóa hệ thống trước khi đổi tên"); return;
                }
                const Status st = cfg_.renameController(name->str, rev->num);
                if (st == Status::RevisionConflict) {
                    failData(o, "REVISION_CONFLICT", "Cấu hình đã thay đổi, hãy tải lại", "config_revision", cfg_.revision()); return;
                }
                if (st != Status::Ok) { fail(o, st); return; }
            }
            JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); w.kv("timezone", "Asia/Ho_Chi_Minh"); w.kv("max_session_sec", kHardCapSec);
            w.kv("device_name", cfg_.deviceName()); w.kv("config_revision", cfg_.revision());
            w.kv("max_daily_limit_sec", kMaxDailyLimitSec); w.kv("max_zones", static_cast<uint32_t>(kMaxZones)); w.kv("max_automations", static_cast<uint32_t>(kMaxSchedules));
            w.kv("min_priority", static_cast<uint32_t>(kMinPriority)); w.kv("max_priority", static_cast<uint32_t>(kMaxPriority));
            w.key("channels"); w.beginArr(); bool more = false;
            for (uint32_t ch = 0; ch < kMaxDevices; ++ch) if (channelGpio(static_cast<uint8_t>(ch)) >= 0) { if (more) w.ch(','); w.num(ch); more = true; }
            w.endArr();
            w.endObj(); done(w, 200); return;
        }
        if (!strcmp(s[1], "info") && port_) {
            if (!GET) { badMethod(); return; }
            if (needAdmin()) return;
            JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); w.kv("firmware", kFirmwareVersion); w.kvBool("led_only", true); w.kv("boot_id", bootId_);
            w.kv("uptime_sec", c.now / 1000u); w.kv("free_heap", port_->freeHeap()); w.kv("loop_stalls", safety_.stalls());
            w.kv("fault_reason", faultName(static_cast<uint8_t>(safety_.faultReason()))); w.kv("events_total", log_.total()); w.endObj(); done(w, 200); return;
        }
        if (!strcmp(s[1], "time") && port_) { // same rule as the serial command: only while locked
            if (!POST) { badMethod(); return; }
            if (needAdmin()) return;
            const JsonField* t = fld(c.body, "time", JsonType::String);
            if (!c.haveBody || !t) { fail(o, Status::InvalidPayload); return; }
            if (safety_.mode() == SafetyMode::Ready) { failRaw(o, 409, "NOT_LOCKED", "Cần khóa hệ thống trước khi đặt giờ"); return; }
            const Status st = port_->setLocalTime(t->str);
            if (st == Status::ClockInvalid) { failRaw(o, 503, "RTC_ERROR", "Không ghi được đồng hồ DS3231"); return; }
            if (st != Status::Ok) { fail(o, st); return; }
            JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); w.kvBool("clock_valid", port_->clockValid()); w.endObj(); done(w, 200); return;
        }
        if (!strcmp(s[1], "stop")) { // idempotent; any authenticated role
            if (!POST) { badMethod(); return; }
            tasks_.emergencyStop(c.now);
            JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); w.kv("mode", modeName(safety_.mode())); w.endObj(); done(w, 200); return;
        }
        if (!strcmp(s[1], "unlock")) { // Admin only (proposed); never resumes old tasks
            if (!POST) { badMethod(); return; }
            if (needAdmin()) return;
            const Status st = safety_.unlock(c.now); if (st != Status::Ok) { fail(o, st); return; }
            JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); w.kv("mode", modeName(safety_.mode())); w.endObj(); done(w, 200); return;
        }
        if (!strcmp(s[1], "pause") || !strcmp(s[1], "resume")) {
            if (!POST) { badMethod(); return; }
            tasks_.setAutomationPaused(!strcmp(s[1], "pause"), c.now);
            JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); w.kvBool("paused", tasks_.automationPaused()); w.endObj(); done(w, 200); return;
        }
        notFound(); return;
    }

    // ---- zones / devices (admin writes; any role reads)
    const bool isZone = !strcmp(s[0], "zones"), isDev = !strcmp(s[0], "devices");
    if ((isZone || isDev) && n <= 2) {
        if (n == 1 && GET) {
            JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); w.key(isZone ? "zones" : "devices"); w.beginArr();
            if (isZone) for (size_t i = 0; i < cfg_.zoneCount(); ++i) zoneJson(w, *cfg_.zoneAt(i));
            else for (size_t i = 0; i < cfg_.deviceCount(); ++i) deviceJson(w, *cfg_.deviceAt(i));
            w.endArr(); w.kv("config_revision", cfg_.revision()); w.endObj(); done(w, 200); return;
        }
        if (n == 2 && GET) {
            JsonOut w(o.body, sizeof o.body);
            if (isZone) { const ZoneConfig* z = cfg_.findZone(s[1]); if (!z) { fail(o, Status::ZoneNotFound); return; } begin(w); zoneJson(w, *z); }
            else { const DeviceConfig* d = cfg_.findDevice(s[1]); if (!d) { fail(o, Status::DeviceNotFound); return; } begin(w); deviceJson(w, *d); }
            done(w, 200); return;
        }
        if (!(n == 1 && POST) && !(n == 2 && (PUT || DEL))) { badMethod(); return; }
        if (needAdmin()) return;
        uint32_t rev = 0;
        if (n == 2) { // update/delete need the caller's revision: body for PUT, query ?config_revision=N for DELETE
            if (PUT) { const JsonField* f = fld(c.body, "config_revision", JsonType::Number); if (!f) { fail(o, Status::InvalidPayload); return; } rev = f->num; }
            else if (!queryUint(c.req.query, "config_revision", rev)) { fail(o, Status::InvalidPayload); return; }
        }
        Status st; char id[kIdLen] = {0};
        if (DEL) st = isZone ? cfg_.deleteZone(s[1], rev) : cfg_.deleteDevice(s[1], rev);
        else {
            if (!c.haveBody) { fail(o, Status::InvalidPayload); return; }
            const JsonField* name = fld(c.body, "name", JsonType::String); const JsonField* en = fld(c.body, "enabled", JsonType::Bool);
            if (!name || !en) { fail(o, Status::InvalidPayload); return; }
            if (isDev) {
                const JsonField* ch = fld(c.body, "channel", JsonType::Number);
                if (!ch || ch->num > 255) { fail(o, Status::InvalidPayload); return; }
                DeviceInput in{name->str, static_cast<uint8_t>(ch->num), en->b};
                st = POST ? cfg_.createDevice(in, id) : cfg_.updateDevice(s[1], in, rev);
            } else {
                const JsonField* dv = fld(c.body, "device_id", JsonType::String); const JsonField* d = fld(c.body, "default_duration_sec", JsonType::Number);
                const JsonField* mx = fld(c.body, "max_duration_sec", JsonType::Number); const JsonField* dl = fld(c.body, "daily_limit_sec", JsonType::Number);
                const JsonField* pr = fld(c.body, "priority", JsonType::Number); const JsonField* ds = fld(c.body, "description", JsonType::String); const JsonField* ic = fld(c.body, "icon", JsonType::String);
                if (!dv || !d || !mx || !dl || !pr || pr->num > 255) { fail(o, Status::InvalidPayload); return; }
                ZoneInput in{name->str, ds ? ds->str : "", ic ? ic->str : "", dv->str, en->b, d->num, mx->num, dl->num, static_cast<uint8_t>(pr->num)};
                st = POST ? cfg_.createZone(in, id) : cfg_.updateZone(s[1], in, rev);
            }
        }
        if (st != Status::Ok) {
            if (st == Status::RevisionConflict) { // include the current revision so the client can reload
                failData(o, "REVISION_CONFLICT", "Cấu hình đã thay đổi, hãy tải lại", "config_revision", cfg_.revision()); return;
            }
            fail(o, st); return;
        }
        JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj();
        if (POST) w.kv("id", id); else if (PUT) w.kv("id", s[1]);
        w.kv("config_revision", cfg_.revision()); w.endObj(); done(w, POST ? 201 : 200); return;
    }

    // ---- automations (admin writes; any role reads and may "run now", like a manual start)
    if (!strcmp(s[0], "automations") && sched_ && n <= 3) {
        const Schedule* cur = n >= 2 ? sched_->find(s[1]) : nullptr;
        if (n >= 2 && !cur) { fail(o, Status::ScheduleNotFound); return; }
        if (n == 3) {
            if (strcmp(s[2], "run")) { notFound(); return; }
            if (!POST) { badMethod(); return; }
            if (!cur->enabled) { failRaw(o, 409, "AUTOMATION_DISABLED", "Lịch tưới đang tắt"); return; }
            start(cur->zoneId, cur->durationSec, cur->id); return;
        }
        if (GET) {
            JsonOut w(o.body, sizeof o.body); begin(w);
            if (cur) automationJson(w, *cur);
            else {
                w.beginObj(); w.key("automations"); w.beginArr(); for (size_t i = 0; i < sched_->count(); ++i) automationJson(w, *sched_->at(i)); w.endArr();
                w.kv("schedule_revision", sched_->revision()); w.endObj();
            }
            done(w, 200); return;
        }
        if (!(n == 1 && POST) && !(n == 2 && (PUT || DEL))) { badMethod(); return; }
        if (needAdmin()) return;
        uint32_t rev = 0;
        if (PUT) { const JsonField* f = fld(c.body, "schedule_revision", JsonType::Number); if (!f) { fail(o, Status::InvalidPayload); return; } rev = f->num; }
        if (DEL && !queryUint(c.req.query, "schedule_revision", rev)) { fail(o, Status::InvalidPayload); return; }
        if (!POST && rev != sched_->revision()) {
            failData(o, "REVISION_CONFLICT", "Lịch tưới đã thay đổi, hãy tải lại", "schedule_revision", sched_->revision()); return;
        }
        char id[kIdLen] = {0}; Status st;
        if (DEL) st = sched_->remove(s[1]);
        else {
            const JsonField* z = fld(c.body, "zone_id", JsonType::String); const JsonField* en = fld(c.body, "enabled", JsonType::Bool);
            const JsonField* t = fld(c.body, "time", JsonType::String); const JsonField* d = fld(c.body, "days", JsonType::String);
            const JsonField* du = fld(c.body, "duration_sec", JsonType::Number);
            ScheduleInput in{};
            // Unknown fields are refused: a client must never believe a condition it sent is being enforced.
            if (!z || !en || !t || !d || !du || c.body.size() != (PUT ? 6u : 5u) || !parseTime(t->str, in.minuteOfDay) || !parseDays(d->str, in.weekdayMask)) { fail(o, Status::InvalidPayload); return; }
            in.zoneId = z->str; in.enabled = en->b; in.durationSec = du->num;
            if (POST) st = sched_->add(in, id);
            else { memcpy(id, cur->id, kIdLen); st = sched_->update(id, in); }
        }
        if (st != Status::Ok) { fail(o, st); return; }
        JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); if (!DEL) w.kv("id", id);
        w.kv("schedule_revision", sched_->revision()); w.endObj(); done(w, POST ? 201 : 200); return;
    }

    // ---- irrigation
    if (!strcmp(s[0], "irrigation") && n == 2) {
        if (!strcmp(s[1], "status")) {
            if (!GET) { badMethod(); return; }
            JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); w.kv("mode", modeName(safety_.mode()));
            w.key("active"); if (tasks_.running()) taskJson(w, *tasks_.running(), c.now); else w.null();
            w.key("queue"); w.beginArr(); for (size_t i = 0; i < tasks_.queuedCount(); ++i) taskJson(w, *tasks_.queuedAt(i), c.now); w.endArr();
            w.endObj(); done(w, 200); return;
        }
        if (!strcmp(s[1], "start")) {
            if (!POST) { badMethod(); return; }
            const JsonField* z = fld(c.body, "zone_id", JsonType::String); const JsonField* d = c.haveBody ? c.body.get("duration_sec") : nullptr;
            if (!c.haveBody || !z || (d && d->type != JsonType::Number)) { fail(o, Status::InvalidPayload); return; }
            start(z->str, d ? d->num : 0, nullptr); return;
        }
        if (!strcmp(s[1], "stop")) { // idempotent
            if (!POST) { badMethod(); return; }
            const JsonField* z = fld(c.body, "zone_id", JsonType::String);
            if (!c.haveBody || !z) { fail(o, Status::InvalidPayload); return; }
            if (!cfg_.findZone(z->str)) { fail(o, Status::ZoneNotFound); return; }
            tasks_.stopZone(z->str, c.now);
            JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); w.kv("zone_id", z->str); w.endObj(); done(w, 200); return;
        }
        notFound(); return;
    }

    // ---- tasks
    if (!strcmp(s[0], "tasks") && (n == 1 || n == 2 || n == 3)) {
        if (n == 1) {
            if (!GET) { badMethod(); return; }
            JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); w.key("tasks"); w.beginArr();
            if (tasks_.running()) taskJson(w, *tasks_.running(), c.now);
            for (size_t i = 0; i < tasks_.queuedCount(); ++i) taskJson(w, *tasks_.queuedAt(i), c.now);
            w.endArr(); w.endObj(); done(w, 200); return;
        }
        uint32_t id; if (!parseTaskId(s[1], id)) { fail(o, Status::TaskNotFound); return; }
        if (n == 2) {
            if (!GET) { badMethod(); return; }
            const Task* t = tasks_.find(id); if (!t) { fail(o, Status::TaskNotFound); return; }
            JsonOut w(o.body, sizeof o.body); begin(w); taskJson(w, *t, c.now); done(w, 200); return;
        }
        if (!strcmp(s[2], "cancel")) {
            if (!POST) { badMethod(); return; }
            const Task* t = tasks_.find(id); if (!t) { fail(o, Status::TaskNotFound); return; }
            if (t->status == TaskStatus::Queued || t->status == TaskStatus::Running) { const Status st = tasks_.cancelTask(id, c.now); if (st != Status::Ok) { fail(o, st); return; } } // finished tasks: idempotent
            t = tasks_.find(id);
            if (!t) { fail(o, Status::TaskNotFound); return; }
            JsonOut w(o.body, sizeof o.body); begin(w); taskJson(w, *t, c.now); done(w, 200); return;
        }
        notFound(); return;
    }

    // ---- logs (paginated, oldest first)
    if (!strcmp(s[0], "logs") && n == 1) {
        if (!GET) { badMethod(); return; }
        uint32_t off = 0, lim = kLogPageMax;
        if (c.req.query && strstr(c.req.query, "offset=") && !queryUint(c.req.query, "offset", off)) { fail(o, Status::InvalidPayload); return; }
        if (c.req.query && strstr(c.req.query, "limit=") && (!queryUint(c.req.query, "limit", lim) || lim == 0)) { fail(o, Status::InvalidPayload); return; }
        if (lim > kLogPageMax) lim = kLogPageMax;
        const Event* pg[kLogPageMax]; const size_t got = log_.page(off, lim, pg);
        JsonOut w(o.body, sizeof o.body); begin(w); w.beginObj(); w.kv("total", static_cast<uint32_t>(log_.size())); w.kv("uptime_ms", c.now); w.key("events"); w.beginArr();
        for (size_t i = 0; i < got; ++i) eventJson(w, *pg[i], tasks_);
        w.endArr(); w.endObj(); done(w, 200); return;
    }
    if (!strcmp(s[0], "logs") && n == 2) { // :id = seq
        if (!GET) { badMethod(); return; }
        for (size_t i = 0; i < log_.size(); ++i) {
            char q[11]; snprintf(q, sizeof q, "%u", static_cast<unsigned>(log_.at(i)->seq));
            if (!strcmp(q, s[1])) { JsonOut w(o.body, sizeof o.body); begin(w); eventJson(w, *log_.at(i), tasks_); done(w, 200); return; }
        }
        notFound(); return;
    }
    notFound();
}
}
