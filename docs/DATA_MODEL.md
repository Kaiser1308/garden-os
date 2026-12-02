# Data model and entity lifecycle

IDs server-generated, stable, unique and never reused; references by ID not label. Store schema_version and config_revision. Times ISO8601 with UTC+07:00 for display; durations seconds. Weekday 1=Monday..7=Sunday.

```json
{
  "device": {"id":"dev_001","name":"Van 1","type":"valve","driver":"gpio_relay","enabled":true,"config":{"gpio":25,"active_low":true,"normally_closed":true}},
  "zone": {"id":"zone_001","name":"Sầu riêng","description":"Cây quanh nhà","icon":"trees","device_id":"dev_001","enabled":true,"settings":{"default_duration_sec":600,"max_duration_sec":1800,"daily_limit_sec":3600,"priority":1},"sensor_ids":[]},
  "automation": {"id":"auto_001","name":"Tưới sáng","enabled":true,"trigger":{"type":"schedule","time":"06:00","days":[1,2,3,4,5,6,7]},"conditions":{"operator":"AND","rules":[{"type":"zone_enabled","zone_id":"zone_001"}]},"actions":[{"type":"irrigate","zone_id":"zone_001","duration_sec":600}]},
  "task": {"id":"task_001","automation_id":"auto_001","zone_id":"zone_001","source":"schedule","status":"queued","duration_sec":600,"priority":1,"created_at":"2026-12-02T06:00:00+07:00","started_at":null,"finished_at":null,"stop_reason":null,"config_revision":1},
  "event": {"id":"evt_001","type":"irrigation_started","level":"info","timestamp":"2026-12-02T06:00:01+07:00","source":"automation_engine","zone_id":"zone_001","task_id":"task_001","message":"Đã ra lệnh mở van"},
  "system": {"schema_version":1,"config_revision":1,"device_name":"Garden OS","language":"vi","timezone":"Asia/Ho_Chi_Minh","automation_enabled":true,"safety":{"max_concurrent_zones":1,"max_session_sec":1800,"max_queue_size":16,"queue_timeout_sec":1800,"resume_after_reset":false,"require_valid_clock":true},"logging":{"enabled":true,"max_entries":500}}
}
```
Examples only; active_low is a configurable future relay property, not the current active-high LED driver. V1 rules support one schedule trigger, AND conditions (known types only), exactly one irrigate action. Unsupported types rejected. Manual tasks have null automation_id. Device can have zero or one zone; a runnable zone must have one registered valid valve. One zone has many automations. A task can generate multiple events.

## CRUD rules
- Create device: check driver type, allowed and unused pin, correct output polarity verified; do not energize automatically. V1 user only selects pre-approved hardware channels. Button/RTC are board resources, not freely assignable valves.
- Create zone: unique device binding, valid name, limits `0 < default <= max <= system hard cap`, daily limit positive and validated. Priority bounded; smaller value higher within scheduled class (proposed).
- Rename zone: preserve ID and references. Critical changes (binding, enable, safety limit) stop active and cancel/revalidate queued affected tasks before commit. Cosmetic change need not stop.
- Delete/disable zone: stop active, cancel pending, disable dependent automations; retain invalid references only as explicitly disabled orphan records that cannot be enabled until repaired, or remove them transactionally (owner to choose UI behavior). Do not reuse ID. Device delete while bound: reject with conflict; unbind/delete zone first. Disable device: stop/cancel dependent tasks.
- Automation edits: future schedule applies, pending tasks from old revision canceled/revalidated; disable/delete cancels pending. Proposed safe policy: stop its running task too. Revalidate dependencies on enable. Reject malformed/unknown fields as appropriate.
- Persist candidate atomically, then publish new revision; failed commit retains old configuration but never automatically resumes stopped task. UI must handle stale revision.
