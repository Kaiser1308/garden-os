# REST API contract V1 (implemented and host-tested; never served from a real board)

Base `/api/v1`, HTTP JSON UTF-8 on trusted LAN, mDNS `garden.local` with IP fallback. snake_case, seconds, ISO8601. Resource and command APIs separated. No arbitrary GPIO endpoints. All mutations serialized via services. Proposed routes (35):

| Method | Path | Purpose |
|---|---|---|
| GET | /system/status | System mode, clock, connectivity, active task, queue, revision |
| GET | /system/info | Firmware, board, heap, flash, uptime |
| GET | /system/config | Fixed limits (read-only; there are no writable system settings yet) |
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
POST/PUT/DELETE include expected config_revision (DELETE via header or query parameter, choose one documented approach); server assigns IDs and increments revision only after durable commit. Conflict returns REVISION_CONFLICT/current revision. Full update PUT semantics (not arbitrary merge) with documented schema. Refer to DATA_MODEL.md. Never allow writable runtime state from client.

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
- `GET /` returns the web page without login (no data in it). There is no API call to rearm after a physical STOP (release it, then power-cycle or use serial `rearm`) or to clear a fault (serial only).

### Retry boundary tested over loopback

Both start routes share the same eight accepted request IDs. A dispatch failure (including a failed budget reservation) can produce HTTP 202 with task status `failed`. A retry returns that terminal task, or 409 `REQUEST_ALREADY_PROCESSED` after history eviction. A torn automation DELETE returns 500 `STORAGE_ERROR`, retains the schedule and revision, and leaves its interrupted run cancelled. Sessions and request IDs are volatile. After a reboot, obtain a new session and status, discard outstanding commands and require fresh user intent. The server can accept a reused ID after unlock on the new boot.
