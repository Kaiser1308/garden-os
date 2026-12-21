# REST API contract V1 (implemented and host-tested; never served from a real board)

### Đăng nhập đồng thời với STOP trên ESP32 (#5, #6)

Phiên hết hạn khi đủ 30 phút kể từ lần đăng nhập hoặc kiểm tra token thành công gần nhất. Đồng hồ đơn điệu 64 bit độc lập với RTC và tick 32 bit của yêu cầu. Phiên chỉ lưu trong RAM và mất sau khởi động lại.

Trong khi xử lý hoặc gửi phản hồi của một lần đăng nhập, ESP32 dành kết nối tiếp theo cho `POST /api/v1/system/stop`. Giữ nguyên kiểm tra Bearer, vai trò và JSON. Yêu cầu hợp lệ khác đến trong lúc bận nhận HTTP 503 với mã `BUSY`. Lỗi cú pháp vẫn do bộ phân tích HTTP xử lý. Không tự phát lại thao tác điều khiển.

Worker chờ băm tối đa theo ngưỡng 3.000 ms. Nếu hết hạn, đăng nhập thất bại với 503, không sinh phiên muộn. Thời gian thực tế còn phụ thuộc lịch chạy, khóa và I/O. Một client chậm vẫn có thể chiếm kết nối nhận STOP. Nút STOP vật lý độc lập và mạng LAN tin cậy vẫn cần thiết.

Base `/api/v1`, HTTP JSON UTF-8 on trusted LAN, mDNS `garden.local` with IP fallback. snake_case, seconds, ISO8601. Resource and command APIs separated. No arbitrary GPIO endpoints. All mutations serialized via services. Routes:

| Method | Path | Purpose |
|---|---|---|
| GET | /system/status | System mode, clock, connectivity, active task, queue, revision |
| GET | /system/info | Firmware, board, heap, flash, uptime |
| GET, PUT | /system/config | Read controller name, revision and fixed limits. Locked Admin may replace the name |
| POST | /system/time | Set the DS3231 (admin, only while locked) |
| POST | /system/pause | Pause automatic schedules |
| POST | /system/resume | Enable schedules, no catch-up |
| POST | /system/stop | Global stop and lock |
| POST | /system/unlock | Explicit unlock after safety checks; no replay |
| GET, POST | /devices | List/register supported hardware |
| GET, PUT, DELETE | /devices/:id | Get/update/delete device |
| GET, POST | /zones | List/create zones |
| GET, PUT, DELETE | /zones/:id | Get/update/delete zone |
| GET, POST | /automations | List/create automation |
| GET, PUT, DELETE | /automations/:id | Get/update/delete rule |
| POST | /automations/:id/run | Request manual execution with validation |
| POST | /irrigation/start | Request bounded watering |
| POST | /irrigation/stop | Stop zone and cancel queued matching tasks |
| GET | /irrigation/status | Active/queued state |
| GET | /tasks | List tasks |
| GET | /tasks/:id | Task status |
| POST | /tasks/:id/cancel | Cancel queued or stop active task |
| GET | /logs | Paginated history |
| GET | /logs/:id | Event detail |
| POST | /auth/login | Authenticate |
| POST | /auth/logout | End session |
| GET | /auth/session | Session and role |

Success envelope: `{"success":true,"data":{},"error":null}`. Error envelope: `{"success":false,"data":null,"error":{"code":"ZONE_NOT_FOUND","message":"Khu vực không tồn tại"}}`. Conflict may include current revision in data. HTTP 200/201/202 success; 400 malformed, 401 unauthenticated, 403 forbidden, 404 missing, 409 state/conflict, 413 oversized, 422 semantic invalid, 429 rate limit, 500 internal, 503 unavailable. 202 only indicates accepted task, not water flow.

### Example start
POST `/irrigation/start` body `{"zone_id":"zone_001","duration_sec":600,"request_id":"req_a8f912"}`. Return 202 with `data:{"task_id":"task_018","zone_id":"zone_001","status":"queued","duration_sec":600}`. Same request ID and payload within documented dedupe retention returns same result; same ID/different payload returns conflict. Do not promise durable deduplication across reboot until implemented. Client should never automatically replay a start across boot; expose boot ID. STOP should be idempotent. Invalid or expired requests must not energize outputs.

### Config changes
Device and zone creation uses POST without a revision precondition. The server assigns IDs. PUT requires `config_revision` in the body, DELETE in the query. Automations use their own revision as described below. Reload on conflict.

#### Controller display name (#7)
Both authenticated roles may GET `/system/config`. Admin may PUT exactly `{"device_name":"Vườn nhà","config_revision":5}` while locked. Use the revision just read. This replaces the only mutable field. The label is plain text for display, independent of mDNS, Wi-Fi and account names. Render it as text. Timezone, channels, GPIO, safety limits and runtime state cannot be written here.

- JSON body up to 8192 bytes, one flat object, up to 12 fields, keys up to 23 bytes and decoded strings up to 71 bytes. Duplicate keys, nesting and invalid JSON return 400. Oversized bodies return 413. Missing, unknown or mistyped fields return 422. The label must be 1–31 UTF-8 bytes with at least one non-space byte and no C0/C1 controls or DEL. Use literal UTF-8 for supplementary characters. The parser rejects surrogate escapes.
- Unauthenticated 401, Operator 403, ready 409 `NOT_LOCKED`, fault 409 `SAFETY_FAULT`. Stale revision returns 409 `REVISION_CONFLICT` with `data.config_revision`, even for the same label. Device and zone edits share this revision.
- HTTP 200 returns the same data as GET including the committed name and revision. Unchanged name at current revision skips flash and preserves revision. A failed save returns 500 `STORAGE_ERROR` and keeps the current RAM snapshot. API response buffer is 4096 bytes including NUL. No response establishes physical flow.
- The previous NVS config layout loads with `Garden OS` and its original revision. The next successful config change stores the extended record. Older firmware cannot read that format. A/B CRC fallback can recover a previous generation after a torn write. No downgrade or physical power-loss guarantee.

### Errors
INVALID_PAYLOAD, INVALID_DURATION, ZONE_NOT_FOUND, ZONE_DISABLED, DEVICE_NOT_FOUND, DEVICE_IN_USE, INVALID_GPIO, DUPLICATE_TASK, QUEUE_FULL, DAILY_LIMIT_EXCEEDED, SYSTEM_LOCKED, CLOCK_INVALID, REVISION_CONFLICT, STORAGE_ERROR, UNAUTHORIZED, FORBIDDEN. Extend with documented codes for physical STOP, expired task, unsupported type.

### Auth / network
Admin CRUD/config/diagnostics, operator status/manual/stop/pause/resume; unlock permission and physical STOP interlock must be defined explicitly. Session tokens generated securely, expiration, rate limit, hashed salted passwords (no plaintext or hardcoded secrets), CSRF defense if cookies, same-origin UI. No credentials in logs. HTTP lacks encryption, trusted LAN only; no port forward. Physical STOP unauthenticated and independent of API. Slow clients and malformed JSON must not block safety. Limit body 8 KiB, sessions 4 proposed, paginated logs 20/page, bound allocations, poll status every ~2s (reduce background), diagnostics 5–10s. UI marks stale state, never infers physical valve/flow. Final request schemas, auth mechanics and HTTP timeout strategy to be tested before deployment.

## Implemented in M6a (src/Api.cpp, host-tested; see docs/ROADMAP.md)
Transport-independent `ApiService::handle(request, now, response)`; the HTTP server (trusted LAN only) is a later step.
- Routes: auth login/logout/session; system status/stop/unlock/pause/resume; devices and zones list/get/create/update/delete; irrigation start/stop/status; tasks list/get/cancel; logs (offset/limit, max 20 per page).
- Request schemas are flat JSON (proposed): zone = name, description?, icon?, device_id, enabled, default_duration_sec, max_duration_sec, daily_limit_sec, priority; device = name, channel, enabled; PUT adds config_revision; DELETE takes `?config_revision=N` (chosen approach); start = zone_id, duration_sec?, request_id?.
- Roles (proposed): operator = read, start/stop, cancel tasks, system stop/pause/resume; admin = also CRUD and **unlock**. Extra codes: REQUEST_ID_CONFLICT, RATE_LIMITED, PAYLOAD_TOO_LARGE, TASK_NOT_FOUND, SAFETY_FAULT, STOP_ACTIVE, PAUSED, DEVICE_DISABLED, CHANNEL_IN_USE, LIMIT_REACHED, METHOD_NOT_ALLOWED, NOT_FOUND. Semantic validation errors are 422, malformed JSON 400.
- Auth: bearer token (32 hex from RNG), 4 sessions without eviction, 30 min idle timeout, 5 failed logins => 30 s lock (global), hashes compared in constant time. Password hashing and RNG are injected interfaces (ESP32: PBKDF2-HMAC-SHA256 + hardware RNG, **not yet written**); no default users, no embedded secrets; provisioning is not exposed over the API yet.
- Both POST `/irrigation/start` and POST `/automations/:id/run` share one FIFO of 8 accepted request IDs in RAM across sessions. No time-based expiry. A hit does not refresh the slot. Unkeyed commands and rejections (including 409 `QUEUE_FULL`) do not consume slots. A rejected ID may be retried. An accepted task whose budget save fails **does** consume a slot.
- After authentication and route checks, replay returns 202 and the original task's current status (including `cancelled` or `failed`). No enqueue, output activation or budget reservation. After 16 subsequent task finishes overwrite its history entry, replay returns 409 `REQUEST_ALREADY_PROCESSED` with `data.task_id`. A different command returns 409 `REQUEST_ID_CONFLICT` even after history eviction. The comparison uses a 32-bit fingerprint of zone, requested seconds (0 for omitted manual duration) and automation ID if present. It cannot guarantee detection of every collision.
- The eighth later accepted new key evicts the original. A reboot clears all keys. In either case the same command can start again and incur another debit, even if a previous task ID is known. Never automatically retry across a change of `boot_id` from `/system/status` or an uncertain retention window. Reconcile state and require a fresh operator decision.

## Automations, system and web page (Issue #7, host-tested)
- Automation JSON is flat, in and out: `{"zone_id":"zone_001","enabled":true,"time":"06:00","days":"135","duration_sec":30}`; `days` = digits 1 (Monday) to 7 (Sunday). One weekly trigger and one irrigate action; the only conditions are the built-in ones (zone and device enabled, daily limit, clock, safety). Unknown fields are refused with 422, so a client never believes a condition is enforced. IDs are `sched_NNN`.
- PUT carries `schedule_revision` in the body, DELETE in the query; a stale one is 409 REVISION_CONFLICT with the current value. It is computed from the stored schedules, separate from `config_revision`. Admin writes; any role reads and may call `/run` (same checks as a manual start, optional `request_id`; a disabled automation is 409 AUTOMATION_DISABLED).
- Editing, disabling or deleting an automation first stops and cancels the runs it started (no budget refund). A failed save leaves the old schedule in force; the cancelled run does not resume.
- `/system/status` also has `time` (null when the clock is not valid), `clock_valid`, `schedule_revision`; a running task has `remaining_sec` (commanded time, not water flow). `/system/info` is admin only. `/system/time` takes `{"time":"YYYY-MM-DD HH:MM:SS"}` (UTC+7).
- Log events use names (`type`, `status`, `reason`), `/logs/:id` takes the event `seq`; `zone_id` is present only while the task is among the last 16.
- `GET /` returns the web page without login (no data in it). There is no API call to rearm after boot or physical STOP (release it and use serial `rearm` before admin unlock, even after a power cycle) or to clear a fault (serial only).
- `GET /` returns the web page without login (no data in it). There is no API call to rearm after a physical STOP (release it, then power-cycle or use serial `rearm`) or to clear a fault (serial only).

### Retry boundary tested over loopback
Both start routes share the same eight accepted request IDs. A dispatch failure (including a failed budget reservation) can produce HTTP 202 with task status `failed`. A retry returns that terminal task, or 409 `REQUEST_ALREADY_PROCESSED` after history eviction. A torn automation DELETE returns 500 `STORAGE_ERROR`, retains the schedule and revision, and leaves its interrupted run cancelled. Sessions and request IDs are volatile. After a reboot, obtain a new session and status, discard outstanding commands and require fresh user intent. The server can accept a reused ID after unlock on the new boot.
