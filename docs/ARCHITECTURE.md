# Architecture

Modular monolith trên WROOM, Arduino C++/PlatformIO. Không microservices, không RTOS task cho mỗi module. Có thể bổ sung một đường safety độc lập khi cần đáp ứng deadline; cooperative loop đơn thuần không chứng minh được an toàn khi I/O chặn.

```mermaid
flowchart TD
  UI[Web UI] --> API[REST API / Services]
  BTN[Physical buttons] --> CMD[Command handling]
  API --> CMD
  RTC[RTC / NTP] --> SCH[Scheduler]
  SCH --> BUS[Bounded Event Bus]
  CMD --> BUS
  BUS --> ENG[Automation Engine: Trigger / Condition / Action]
  ENG --> Q[Bounded Task Queue]
  Q --> EX[Task Executor / FSM]
  SAFE[Safety Manager] --> EX
  EX --> DRIVER[Device Driver]
  DRIVER --> VALVE[Relay / NC valve]
  CMD -->|Priority STOP| EX
  STORE[Config store / revision] --> ENG
  STORE --> SAFE
  EX --> LOG[Event log]
```

Only driver owns output GPIO. API delegates to services. Single writer for runtime/config commits; serialize mutations and take snapshots for readers. Manual command creates same bounded task as automation. STOP bypasses ordinary queue. Use monotonic clock for duration, wall clock for schedule. UI/network failure must not stop local logic. Never let slow HTTP or flash writes block safety path without measured bound and independent protection.

## Storage target
LittleFS: `/config/devices.json`, `zones.json`, `automations.json`, `/logs/events.jsonl`, `/www/*`. NVS/Preferences: system config, durable occurrence markers, daily reservations, ID counter and persistent lock as needed. RAM: queue and runtime. Config must be transactionally consistent across related entities: choose validated snapshot with generation/checksum and recoverable previous generation (rather than independent uncoordinated file writes); exact mechanism to design/test. Do not autoformat storage on mount failure. If invalid, lock outputs; explicit recovery. Log ring cap 500 proposed, bounded writes only. Separate durable safety/accounting from optional logging.

## Limits proposed (benchmark before finalizing)
8 devices, 8 zones, 32 automation rules, 16 pending tasks, 1 active, 500 logs, 8 KiB API body, 20 logs/page, 4 sessions. Initially only two GPIO outputs installed. M0/M1 uses 60-second hard LED test cap, do not raise for bench casually. Target 1800s max session after safety/hardware verification; per-zone/day and aggregate water budget pending.
