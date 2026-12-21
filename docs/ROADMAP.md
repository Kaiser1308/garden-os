# Implementation roadmap

Status 2026-12-02 (commit 01d4fda): M0–M3 host-tested; M4a/M4b safety + M5a/M5b storage host-tested; M5c boot wiring in firmware (supervisor, queue, scheduler, NVS config/schedule/lock stores, task watchdog) verified in simulation; M6a API service, M6b-1 HTTP parser, M6b-2 crypto adapters, M6c gateway/provisioning/network task done at host + build + simulation level. Latest verified (2026-12-02, Issue #1 branch): `pio run -e esp32dev` PASS, simulation 15/15 PASS (2026-12-03, esp32dev binary, 160 MHz; includes physical STOP scenarios 12/13; simulation only, no Wi-Fi/HTTP; older 11/11 esp32dev_sim figures below are historical). Physical STOP GPIO34 is now read in firmware (bench-only, fail-closed, never auto-resumes; not measured on hardware). DS3231 clock and daily budget are attached (#2, not run on hardware); NTP is not. No hardware or hydraulic trials. The per-milestone reports below are historical (written at the time; later notes supersede them).

## Issue map và thứ tự phụ thuộc (cập nhật 2026-12-03)

Trạng thái ở đây chỉ dựa trên bằng chứng đã chạy (xem README, mục "Ma trận kiểm thử"). "Một phần" nghĩa là có code/host test nhưng tiêu chí chấp nhận của issue chưa đạt; issue vẫn mở.

| Issue | Ưu tiên | Trạng thái | Bị chặn bởi |
|---|---|---|---|
| #1 STOP vật lý, watchdog, interlock | P0 | Một phần. Tác vụ riêng tắt LED khi hết hạn, GPIO34 hoặc STOP USB/HTTP hợp lệ ngay cả khi khóa chung bận. USB loại lệnh cũ qua STOP và cửa sổ nhả, kể cả dữ liệu tồn trong driver UART0. Sau boot và STOP vật lý bắt buộc `rearm` trước `unlock`. Lỗi khởi tạo cần kiểm tra lại khi boot. `SafetySupervisor` + watchdog task + kiểm tra feed đã host-test/mô phỏng; GPIO34 STOP đã gắn trong firmware (đọc GPIO34, mức thấp/hở = STOP, không tự chạy lại; mô phỏng kịch bản 12, 13 PASS, CHƯA đo phần cứng) | không (đo trễ cần bàn thử, chủ sở hữu duyệt) |
| #2 DS3231/NTP + ngân sách ngày bền | P0 | Một phần (2026-12-03): DS3231 (đặt giờ qua USB) và giới hạn ngày bền đã gắn trong firmware; host test + mô phỏng 15/15. Thiết kế: `docs/superpowers/specs/2026-12-03-rtc-daily-budget-design.md`. NTP để sau. CHƯA chạy trên DS3231/board thật; chưa có giới hạn tổng mọi vùng; phải đặt giới hạn thật cho từng vùng trước khi dùng nước, và bỏ `bench on` cùng lúc với chặn LED | board thật (chủ sở hữu) |
| #3 Binary PlatformIO / emulator | P0 | Triển khai quyết định chủ sở hữu 2026-12-02: `esp32dev` = 160 MHz, Velxio nạp đúng artifact PlatformIO (không còn `esp32dev_sim`); `pio run -e esp32dev` SUCCESS, mô phỏng **13/13 PASS** (11 cũ + STOP vật lý; SHA-256 trong docs/SIMULATION.md); profile `esp32dev_240_diag` giữ làm chẩn đoán (FAIL đã biết). Còn: thông báo WDT `task not found` lúc boot chưa giải thích; 160 MHz chưa được chấp nhận cho thực địa (cần số đo bàn thử LED, #14). #3 đã đóng; hai mục còn lại chuyển sang #14 | #14 |
| #4 Runner Velxio + cổng CI | P1 | Đã đóng (2026-12-03): ảnh ghim digest, loopback, bất biến liên tục, PASS/FAIL/BLOCKED + report.json; chủ sở hữu xác nhận đã huỷ token Wokwi. CHƯA kiểm: chạy lại hoàn toàn offline; job mô phỏng `workflow_dispatch` chưa từng chạy trên GitHub | không |
| #5 Auth ESP32 + provisioning | P1 | Một phần: PBKDF2/RNG, provisioning serial, tài khoản bền (M6b-2/M6c); đã benchmark `cryptobench 10000` = `1616 ms` trên ESP32-D0WD-V3 @ 160 MHz (2026-12-20, commit `6146c46`; lưu ý `IsolatedHasher` timeout 3000 ms nên > ~18 000 vòng sẽ vượt timeout ở 160 MHz). Chưa thử HTTP login qua Wi-Fi thật | không |
| #6 HTTP + LAN | P1 | Một phần: parser, task mạng, gateway; đã kiểm tra socket loopback trên host và STOP hợp lệ khi chờ khóa, chưa thử Wi-Fi trên ESP32. 2026-12-04: trang web tại `/`, tên `garden.local`, lệnh `net` in địa chỉ IP, task mạng 16 KB stack, kết nối im lặng quá 100 ms bị bỏ khi có yêu cầu khác chờ; tất cả chỉ build, chưa chạy trên board | #5 (benchmark) cho nghiệm thu |
| #7 Automation CRUD + system API | P1 | Phần lớn xong (2026-12-04), host test: lịch tưới thêm/sửa/xoá/chạy ngay, đặt giờ, thông tin máy, chi tiết log. Còn: chưa có cài đặt hệ thống nào ghi được; chưa chạy trên board thật | board thật (chủ sở hữu) |
| #8 Event log bền + phục hồi mất điện | P1 | Log chỉ RAM; tầng lưu A/B giảm 6.144 byte RAM tĩnh (xem kết quả 2026-12-20 bên dưới) | #1, #2 cho nghiệm thu thực địa |
| #9 Operator dashboard | P1 | Một phần (2026-12-04): trang web tiếng Việt nằm trong firmware (`web/index.html`), test bằng trình duyệt với lõi firmware trên máy tính. CHƯA mở từ board thật qua Wi-Fi | #5, #6, board thật |
| #10 Admin dashboard | P2 | Một phần (2026-12-04): sửa khu vực, van, lịch tưới, đặt giờ trên web. Chưa có: trang chẩn đoán, quản lý tài khoản/Wi-Fi | #9 |
| #11 Velxio MCP | P2 | Đã đánh giá (2026-12-02, nhánh feat/11-velxio-mcp, xếp chồng trên #4): MCP chỉ qua stdio trong container; import nhận sai board, không có công cụ chạy/serial/pin, compile ESP32 qua MCP không có (core thiếu); dựng được `garden.vlx` hiển thị ESP32+2 relay+2 LED; `node simulation/mcp/run.mjs` + 8 test offline. Chưa thử Codex/Cursor, chưa thêm nút/RTC, chưa kiểm điện. Xem docs/SIMULATION.md | #4 |
| #12 Simulator lõi dùng chung | P2 | Chưa làm | ngữ nghĩa #1/#2 (harness host có thể song song) |
| #13 Sơ đồ đấu dây/chọn phần cứng | P1 | Một phần: bản nháp mạch 12V hai van có bảng từng dây (2026-12-04, `docs/VALVE_WIRING.md`), chưa lắp, chưa chọn van/nguồn | số đo/ảnh từ chủ sở hữu |
| #14 Cổng triển khai vật lý | P0 | Chưa thực hiện | #1, #2, #8, #13 + tích hợp mạng |
| #15 Đồng bộ tài liệu | P1 | Tài liệu này | không |
| #16 Serial stop-all bật chớp zone đang chờ | P1 | Đã sửa (merge vào master 2026-12-03): `TaskManager::stopAll` không dispatch; host test. Đếm cạnh bật khi RX chưa đọc, khi còn lệnh USB cũ, lúc ghi flash và chờ khóa trên host. Velxio bắt cạnh lên sau STOP, chưa tạo được hàng đợi qua serial, chưa đo trên bàn thử LED | bàn thử LED (chủ sở hữu) |
| #17 `Scheduler::remove` báo Ok khi lưu lỗi | P1 | Phần `remove()` đã sửa (merge vào master 2026-12-03): lưu bền trước rồi mới đổi RAM, lỗi trả `StorageError`; host test lỗi ghi/ghi dở. CÒN: chưa kiểm mất điện thật, chưa có API lịch | #7, #8 cho phần còn lại |
| #18 Config commit để lại lịch cũ, boot sau bị fault | P1 | Đã sửa (2026-12-03), host test: lịch được lưu lại sau khi đổi zone; lúc boot, lịch của zone đã xoá bị bỏ và lịch vượt max bị tắt thay vì fault. Giới hạn: nếu mọi lần lưu lịch đều lỗi trong khi hạ rồi nâng lại max, lịch có thể bật lại sau reboot. Chưa thử mất điện thật | #7, #8 cho phần còn lại |
| #19 request_id gửi lại có thể tưới lần hai | P1 | Đã sửa (2026-12-03), host test: trả 409 `REQUEST_ALREADY_PROCESSED`. Chỉ nhớ 8 mã gần nhất, mất khi reboot (docs/API_SPEC.md) | không |
| #20 Hai job crypto tranh chấp | P1 | Đã sửa (2026-12-03): `WorkerSlot` nhận job bằng atomic; host test nhiều thread. CHƯA chạy trên hai lõi ESP32 thật | board thật (chủ sở hữu) |
| #21 Lỗi đọc NVS bị coi là bản ghi trống | P1 | Đã sửa (2026-12-03), host test: lỗi đọc = `Corrupt` (fault, khoá); cấu hình/lịch không đọc được thì không bị ghi đè. Nhánh lỗi của `NvsBlobStore` chưa từng chạy trên board/mô phỏng. Giới hạn: chưa có lệnh khôi phục khi bản ghi hỏng hẳn (phải xoá NVS qua USB); lõi Arduino tự xoá phân vùng NVS khi `nvs_flash_init` báo hết trang/khác phiên bản, sau đó firmware thấy bộ nhớ trống | #8 |
| #22 Mất bộ đếm ID làm trùng ID | P2 | Đã sửa (2026-12-03), host test: bộ đếm được nâng quá mọi ID còn trong cấu hình. Giới hạn: ID của mục đã xoá có thể dùng lại nếu mất bộ đếm | không |

**Thứ tự đề xuất:** #15 → #3 → #4 (đang làm theo yêu cầu chủ sở hữu) → #1/#2 (P0 firmware) → #5/#6 hoàn thiện → #7/#8 → #9/#10 → #11/#12; #13/#14 song song khi chủ sở hữu cung cấp số đo.

## Quy ước báo cáo kết quả
Mỗi báo cáo ghi riêng từng dòng: host unit, build ESP32 (từng env), mô phỏng (nói rõ env/binary), bàn thử LED, thủy lực. Mỗi dòng chỉ là **PASS** (đã chạy, có lệnh + bằng chứng), **FAIL** (đã chạy, lỗi), hoặc **BLOCKED** (không chạy được, nêu lý do). Không bao giờ báo PASS cho thứ chưa chạy; mô phỏng không thay phần cứng; binary mô phỏng khác binary nạp board phải ghi rõ.

## Checklist PR
- [ ] Đọc issue + phụ thuộc; không viết lại phần đã xong.
- [ ] `sh tests/run.sh` pass; thêm test hồi quy cho thay đổi hành vi.
- [ ] `pio run -e esp32dev` nếu động tới firmware.
- [ ] `sh simulation/run.sh` nếu đổi firmware/pin/serial/an toàn; cập nhật `simulation/scenarios/`, `diagram.json`, bảng pin, SVG.
- [ ] Giữ LED guard, bất biến trong AGENTS.md; không có secret/token trong code, log, tài liệu.
- [ ] Cập nhật README (ma trận kiểm thử), TEST_RESULTS.txt, mục issue map này và ROADMAP với kết quả thật.
- [ ] Mô tả PR liệt kê PASS/FAIL/BLOCKED từng dòng và giới hạn còn lại.

| Milestone | Status | Deliverables |
|---|---|---|
| M0 driver | Alpha LED implementation | GPIO25/26, guarded LED-only compile |
| M1 engine | Alpha host tests | lock/unlock, timed session, manual stop, rollover, Serial |
| M2 device + zone | **Done (host)** | `src/Config.cpp`: Device Registry + Zone Manager CRUD, 26 host tests. Persistence = interface only (M5). |
| Sim lab | **Done (simulation only)** | Velxio (Docker, QEMU ESP32): `simulation/run.sh`, `simulation/velxio/{compile,run}.mjs`, 8 scenarios 8/8 PASS; diagram.json kept as wiring reference only |
| M3 queue + scheduler | **Done (host)** | `TaskQueue.*` (TaskManager), `Scheduler.*`, 30 host tests; RTC/NTP clock = interface only |
| M4 safety/recovery | **In progress: M4a budget + M4b safety supervisor done (host)**; hardware watchdog/STOP drivers, main.cpp wiring, simulation scenarios pending | durable budget, interlocks, watchdog, boot checks, fault tests; safety incrementally from M0 |
| M5 storage | **M5a+M5b done (host): A/B CRC records, durable adapters, durable schedules + occurrence markers, RAM event ring, NVS adapter (compiled only); durable log, main.cpp boot wiring, real-flash tests pending** | revision, validated durable config snapshot, backup/recovery, bounded logs; M3/M4 durability dependencies must be implemented before real scheduling |
| M6 API | **M6a done (host): service layer + auth; HTTP transport, ESP32 hasher/RNG, user storage, automations, system config/info pending** | services, auth, REST contracts, polling, validation |
| M7 dashboard | Pending | operator/admin, full CRUD, logs, diagnostics |
| M8 integration | Pending | LED/board, power, relay and supervised water trials, acceptance gates |

## Historical: M2 sprint acceptance criteria (DONE, kept for reference)
Keep existing engine tests. Add Device Registry with two known LED channels and no arbitrary GPIO; Zone Manager in RAM first with persistence interface. Implement create/read/list/update/delete, stable ID allocation abstraction, validation and unique bindings, enabled state. Integrate runtime lookup from zone ID to channel; do not let registry bypass driver. Test active disable/delete, rename, duplicate pin/binding, limits, invalid IDs. Ensure stop before critical mutation and no reuse of IDs; document persistence still pending. Do not implement web UI or actual valve operation in this sprint. Provide host tests, attempt firmware build if available, report exact results. Then proceed milestone by milestone, respecting release gates and owner permission for physical deployment.

## Later extensions
Flow meter (V1.1), soil/mưa (V2), tank/pump (deferred due site), S3 voice over LAN/ESP-NOW (separate), AI/Drak (future). No need to implement abstractions for these before current requirements work.

## M2 report (2026-12-02)
**Results (separate categories):**
- Host unit: `sh tests/run.sh` — 11/11 engine + 26/26 config pass (ASan+UBSan, -Wall -Wextra -Werror). Actually run.
- ESP32 build: `pio run` — SUCCESS (PlatformIO 6.2.0, espressif32, RAM 7.1%, Flash 21.9%). Actually run.
- Wokwi lint: `wokwi-cli lint .` — 0 errors (1 info: board type "undocumented"); negative test confirmed lint rejects bad pins. Actually run.
- Simulation (Wokwi CLI 0.29.1, free plan, scenarios 01–06): **6/6 PASS**, run via `sh simulation/run.sh` (exit 0). Simulation only, not hardware. VCD logic-analyzer traces written to simulation/out/ (not analysed for latency yet).
- Issues found by simulation and fixed: (a) scenario 05 sent `!` without newline, so the next command was swallowed by the "discard rest of line" rule (documented behaviour, scenario fixed); (b) EN-button reset did not trigger a reboot in Wokwi CLI (scenario hung) — replaced by a new bench serial command `reboot` (locks, then ESP.restart()), EN button/pull-up removed from diagram; (c) VCD export needed a logic analyzer part (added on GPIO25/26). Note `reboot` is a software reset, not a power-loss/brown-out test.
- Wokwi free plan: ~5 min session limit; simulation runs slower than real time (6 scenarios ≈ 4–10 min).
- LED bench / hydraulic: not performed.

**Decisions made (proposed defaults, owner may change):**
- Device = channel 0/1 only (allowlist `channelGpio`); unique channel; one zone per device (`DeviceInUse`); delete of bound device → `DeviceBound`.
- IDs `dev_NNN` / `zone_NNN` from `IdAllocator`; burned on failed commit; never reused. MemoryIdAllocator is volatile: **IDs can repeat after reboot until M5 persists the counter.**
- Updates/deletes need current revision (`RevisionConflict`); creates do not. Revision bumps only after `ConfigStorage::save` succeeds.
- Critical changes (zone: binding, disable, default/max/daily limit; device: channel change, disable; any delete) stop the active zone *before* commit and never auto-resume on commit failure. Invalid/rejected requests do not stop anything. Cosmetic edits do not stop.
- Validation: name 1–31 bytes printable UTF-8; 0 < default ≤ max ≤ 60 s (bench cap); default ≤ daily ≤ 86400; priority 1–9.
- Starts: `ConfigManager::startZone` → engine (still the only starter; driver is the only GPIO writer).

**Known limitations / found issues:**
- Daily limit is validated but **not enforced** (needs M4 durable budget). No queue/pending-task cancellation yet (M3); when M3 lands, critical edits must cancel/revalidate queued tasks.
- `ConfigManager` is not yet wired into `main.cpp`/Serial (firmware still uses raw channels A/B); no REST API.
- Delete leaves no orphan records (transactional removal chosen); automations don't exist yet.
- Non-reentrant, single-context; no locking.
- Firmware banner line `GARDEN_OS_BOOT ...` added in setup (Serial command set unchanged).
- Strict host `TEST_RESULTS.txt` older snapshot was engine-only; refreshed below.
- First `pio run` took ~17 min (toolchain download); later builds ~1 s.

**Next:** M3 (queue + scheduler) with matching simulation scenarios; measure stop latency from VCD; hardware LED bench still needs the owner.

## M3 report (2026-12-02)
**Results (separate categories):**
- Host unit: `sh tests/run.sh` — 11 engine + 26 config + 30 tasks/scheduler pass (ASan+UBSan, -Wall -Wextra -Werror). Actually run.
- ESP32 build: `pio run` — SUCCESS (RAM 7.1%, Flash 21.9%). Actually run. New sources compile, but `main.cpp` does not use them yet, so firmware behaviour is unchanged.
- Simulation (Wokwi): **BLOCKED** — `WOKWI_CLI_TOKEN` not set in this environment. Not run. No scenario added because the serial protocol/pin map did not change; add one when M3 is wired into `main.cpp`.
- LED bench / hydraulic: not performed.

**What was added**
- `TaskManager` (include/TaskQueue.h): cap-16 queue, one running task, history ring of 16 terminal tasks, monotonic never-reused task IDs. States Queued/Running/Completed/Cancelled/Expired/Failed with mandatory stop reason. Dispatch order: manual > scheduled, then zone priority (smaller first), then FIFO. Expiry (default 1800 s, wrap-safe). Revalidation (zone/device enabled, duration ≤ zone max) immediately before energizing. Starts only via `ConfigManager::startZone` -> engine.
- No duplicate active/queued task per zone (`DuplicateTask`); `QueueFull`; STOP paths (`cancelTask`, `stopZone`, `emergencyStop`) never allocate, so they work when the queue is full.
- `IrrigationEngine::lockEpoch()`: every lock()/begin() bumps it; the manager flushes all tasks on a changed epoch, so lock then unlock between ticks never resumes old tasks.
- `ConfigObserver` hooks in ConfigManager: `onZoneCritical` (before commit: cancel queued + running tasks of the affected zone; failed commit never resumes) and `onCommitted` (revalidate queue/schedules).
- Pause: blocks scheduled enqueue, cancels queued scheduled and stops a scheduled active task; manual still allowed (proposed policy).
- `Scheduler`: up to 8 weekly schedules (weekday mask, minute of day, explicit duration). Fires only on an exact minute match, once per minute (global high-water key), never on an invalid clock, no catch-up after forward jumps, no refire after backward jumps, first valid minute after boot is a baseline (no reboot double-fire). Schedules removed/disabled on zone delete / lowered max (no dangling executable refs).

**Known limitations**
- Queue cap 16 is not reachable in practice: dedupe per zone and the 2-channel allowlist bound pending tasks to 2, so `QueueFull` is untested. Reaching it needs more channels.
- Schedules, task IDs, history and the clock high-water mark are RAM-only: after reboot IDs restart and the boot-minute baseline is the only reboot guard (durable occurrence markers: M5). Daily budget still not enforced (M4).
- No RTC/NTP `WallClock` implementation, no timezone/DST handling (clock supplies local time); schedules crossing midnight are not special-cased (each run bounded to ≤60 s).
- Not wired into `main.cpp` / Serial / REST; engine still can be started directly by the bench serial path (the manager then leaves queued tasks waiting, `Busy`).
- Non-reentrant, single-context, no locking. Queue timeout counts from enqueue.
- Scheduled "skip when paused/locked/duplicate" only increments a counter; no log yet.

**Next:** M4 (durable budget, interlocks, watchdog) before any real scheduling; wire TaskManager into main.cpp with a simulation scenario once WOKWI_CLI_TOKEN is available.

## M4a report: durable daily budget (2026-12-02)
**Results (separate categories):**
- Host unit: `sh tests/run.sh` — 11 engine + 26 config + 30 tasks/scheduler + 14 budget pass (ASan+UBSan, -Wall -Wextra -Werror). Actually run.
- ESP32 build: `pio run` — SUCCESS (RAM 7.1%, Flash 21.9%); `Budget.cpp` compiles, `main.cpp` unchanged so firmware behaviour is unchanged. Actually run.
- Simulation (Wokwi): **BLOCKED** — `WOKWI_CLI_TOKEN` not set; firmware behaviour/serial/pins unchanged (main.cpp does not use the budget yet), so no scenario added.
- LED bench / hydraulic: not performed.

**What was added**
- `Clock.h` (WallClock/LocalTime moved out of Scheduler.h), `Budget.h/.cpp` (`DailyBudget`, `BudgetStore` interface; durable NVS implementation is M5, tests use a mock).
- `TaskManager::setBudget(budget, clock)`: once attached, every start (manual too) needs a valid clock and a durable reservation made at dispatch, immediately before `startZone`. Not attached = isolated bench mode (old behaviour).
- Enqueue does a read-only pre-check (`DailyLimitExceeded`/`ClockInvalid`/`MidnightGuard`/`StorageError`); dispatch re-reserves authoritatively. Failures become Failed tasks with reasons `DailyLimitReached`/`ClockInvalid`/`StorageFault`.
- Unused time is refunded only for deliberate stops (task cancel, zone STOP, pause) after commanded OFF, elapsed rounded up, and only if the save succeeds. Emergency stop, config change, reboot: stays fully charged.
- Day watermark never decreases (clock rollback keeps the counters); new day resets; corrupt/unreadable store => faulted, all starts denied until `recoverFromFault()` (explicit).
- Last minute of the day (minute 1439) rejects starts (runs ≤ 60 s) = proposed "reject sessions crossing midnight".
- Optional aggregate cap (`globalCapSec`, 0 = none). **The value must come from measured consumption before water trials; no default is proposed.**

**Known limitations**
- Commanded-time accounting only; not water volume. No flow sensor.
- Store is a mock: nothing durable on the device until M5. `main.cpp` is not wired to TaskManager/budget.
- 16 budget slots: deleted zones keep a slot (and the aggregate total) until the day rolls, preventing reset-by-recreate; when full, new zones are denied (`LimitReached`).
- (Historical; since #2, setting the clock moves a far-off watermark back and keeps the used seconds, and far-off times are refused at boot.) A clock jumping far forward advances the watermark and cannot be undone except by `recoverFromFault()`; no sanity bound on forward jumps yet.
- A queued task is not charged until dispatch; two queued tasks may both pass the pre-check, the second fails at dispatch if the limit is hit.
- Release uses the `now` supplied by the caller; the `config changed` path does not refund because it has no timestamp (conservative).

**Next (M4b+):** boot self-test/persistent lock, watchdog + loop-stall detection, interlock/STOP-input abstraction with rearm, fault tests; then wire into `main.cpp` with a simulation scenario.

## M4b report: safety supervisor (2026-12-02)
**Results (separate categories):**
- Host unit: `sh tests/run.sh` — 11 engine + 26 config + 30 tasks/scheduler + 14 budget + 11 safety pass (ASan+UBSan, -Wall -Wextra -Werror). Actually run.
- ESP32 build: `pio run` — HARDWARE: ESP32 240MHz, 320KB RAM, 4MB Flash ; RAM:   [=         ]   7.1% (used 23288 bytes from 327680 bytes) ; Flash: [==        ]  21.9% (used 286861 bytes from 1310720 bytes) ; ========================= [SUCCESS] Took 6.69 seconds =========================. Actually run. `main.cpp` unchanged.
- Simulation (Wokwi): **BLOCKED** (no `WOKWI_CLI_TOKEN`); no pin/serial change yet.
- LED bench / hydraulic: not performed.

**What was added** (`Safety.h/.cpp`, `SafetySupervisor`; interfaces `LockStore`, `StopInput`, `HardwareWatchdog` have no device implementation yet)
- `begin()`: outputs OFF + locked, flush queue; Fault if the persistent lock is set, the lock store is unreadable, or the budget is faulted. Never auto-unlocks.
- Physical STOP latch: asserted input => emergency stop (no auth, no queue dependency); needs release, then `rearm()`, then explicit `unlock()`. None of these resume tasks. STOP held at boot blocks unlock.
- Loop stall: a gap > 1000 ms (proposed `kLoopStallMs`) between polls while running => fault, outputs off, durable lock. Idle gaps are ignored.
- `raiseFault()` locks first, persists best-effort; `clearFault()` clears the durable lock only when the save succeeds, and is separate from `unlock()`.
- `poll()` feeds the watchdog once per completed pass.

**Known limitations**
- Stall is detected only after the loop resumes; a true hang relies on the hardware watchdog and the independent STOP power cut (not built, owner decision on wiring).
- No ESP32 implementations of the three interfaces, no GPIO for the STOP input, nothing wired into `main.cpp`; the pin map is unchanged, so physical STOP is untested.
- Stuck relay/valve, flow and valve position cannot be detected in software. Output read-back is not available.
- Stop latency is not measured (needs VCD analysis / hardware).

**Next:** wire supervisor + TaskManager + budget into `main.cpp` with ESP32 NVS/task-watchdog implementations (M5 storage first for durability), add simulation scenarios (needs token), measure stop latency. A STOP GPIO would change pin mapping: ask the owner before any wiring/GPIO decision.

## M5a report: durable storage layer (2026-12-02)
**Results (separate categories):**
- Host unit: `sh tests/run.sh` — 11 engine + 26 config + 30 tasks/scheduler + 14 budget + 11 safety + 11 storage pass (ASan+UBSan, -Wall -Wextra -Werror). Actually run.
- ESP32 build: `pio run` SUCCESS (RAM 7.1%, Flash 21.9%). Actually run. New sources compile but are not linked into behaviour (`main.cpp` unchanged).
- Simulation (Wokwi): **BLOCKED** (no `WOKWI_CLI_TOKEN`); no pin/serial change.
- LED bench / hydraulic / real flash power-cut tests: not performed. Torn writes are only simulated by a host mock.

**What was added** (`Storage.h/.cpp`)
- `BlobStore` interface (ESP32 NVS/LittleFS adapter still to write). `RedundantRecord`: A/B slots with magic, format version, length, generation and CRC32; each save overwrites the older slot, so an interrupted write cannot destroy the last good copy; load takes the highest valid generation. Size/magic mismatch = Corrupt (never reinterpreted).
- Adapters: `DurableConfigStorage` (ConfigStorage: revision bumps only after the durable save), `DurableBudgetStore`, `DurableLockStore`, `DurableIdAllocator` (counter saved before the ID is handed out, so IDs are never reused across reboots; unreadable store => no IDs).
- `ConfigManager::restore()`: treats the loaded snapshot as untrusted and revalidates strings, channel allowlist, unique channel/device bindings, limits, ID formats and dangling references; only allowed while the engine is Locked; installs nothing on any error.

**Known limitations**
- Raw POD dump: layout is tied to the build (version + sizeof guard rejects a mismatch as Corrupt instead of migrating). Needs a migration path before field updates.
- Corrupt config at boot is reported, never auto-formatted; the explicit recovery flow/UI is not written. Boot sequencing (load, restore, supervisor, budget) is documented only, not yet in `main.cpp`.
- Not yet persisted: schedules, task history, scheduler occurrence markers, clock watermark, event log ring (M5b). Scheduler still has only the boot-minute baseline against double fire.
- Scratch buffers are static (single-context, non-reentrant; ~6 KB RAM).
- ID counters and config are saved in separate records: a crash between them can burn an ID (safe) but never reuse one.
- Flash wear: budget is saved per start/stop; bound/rate-limit before real use.

**Next (M5b):** ESP32 NVS `BlobStore`, boot sequence in `main.cpp` (needs the owner's go-ahead on serial/pin changes), schedule + occurrence-marker persistence, bounded event log, simulation scenarios when the token exists.

## M5b report (2026-12-02)
**Results (separate categories):**
- Host unit: `sh tests/run.sh` — 11 engine + 26 config + 30 tasks/scheduler + 14 budget + 11 safety + 11 storage + 7 persist pass (ASan+UBSan, -Wall -Wextra -Werror). Actually run.
- ESP32 build: `pio run` — RAM:   [=         ]   7.1% (used 23288 bytes from 327680 bytes) ; Flash: [==        ]  21.9% (used 286861 bytes from 1310720 bytes) ; ========================= [SUCCESS] Took 7.87 seconds =========================. Actually run. `NvsBlobStore.h` is parsed (included by main.cpp) but never instantiated, so the bench behaviour is unchanged.
- Simulation (Wokwi): **BLOCKED** (no `WOKWI_CLI_TOKEN`); serial/pins unchanged.
- LED bench / hydraulic / real NVS power-cut tests: not performed.

**What was added**
- Scheduler persistence: `ScheduleState` + `ScheduleStorage`, `DurableScheduleStorage`, `Scheduler::restore()` (revalidates zone refs, limits, ID counter; nothing installed on error). With storage attached, add succeeds only after a durable save, schedule IDs never reused across reboots.
- Occurrence marker: when schedules are due in a minute, that minute key is saved durably BEFORE any task is enqueued; if the save fails the occurrence is skipped and not retried. After reboot the marker raises the baseline, so a reboot or backward clock step cannot refire it.
- `EventLog`: bounded RAM ring (128 events, oldest overwritten, paginated, no allocation); task terminal transitions and supervisor unlock/fault/clear are logged once per transition. Logging is best effort and never affects a safety decision.
- `NvsBlobStore.h` (BlobStore over the nvs API since #21; originally Preferences). No auto-format on failure.

**Known limitations**
- main.cpp still runs the bench serial path: no boot sequence (load config -> restore -> schedules -> supervisor), no queue/scheduler/budget/supervisor in firmware. This needs the owner's go-ahead on serial-protocol changes and a simulation run (token missing) before it can be called done.
- Remove-schedule persistence is best effort; a stale durable copy could resurrect a deleted schedule at boot (it is revalidated, but still valid). Make remove transactional before real use.
- Event log is RAM only (lost on reboot); flash-backed log, task history and clock watermark persistence remain.
- Raw POD layout limitation from M5a still applies; `NvsBlobStore` untested on a device; NVS wear from budget/marker saves not bounded.

**Next:** boot wiring in main.cpp (+ simulation scenarios once WOKWI_CLI_TOKEN exists), transactional schedule removal, then M6 API.

## Simulation gate re-run (2026-12-02, after M4a/M4b/M5a/M5b)
- Wokwi CLI v0.29.1 `sh simulation/run.sh`: **6/6 PASS** (01_safe_boot … 06_reset_no_replay), exit 0, with `WOKWI_CLI_TOKEN` supplied by the owner via the environment. Simulation only, not hardware.
- Scope: this verifies the existing bench firmware is unchanged by M4/M5 library additions. The new M4/M5 code is not wired into `main.cpp`, so it is **not** exercised by simulation. Earlier "simulation BLOCKED" notes in the M3-M5b reports refer to the time of writing.
- Token handling: never stored in the repo; export it in the shell (rotate it if it was shared).

## M5c attempt: boot wiring in main.cpp — NOT DONE, reverted (2026-12-02)
**Results (separate categories):**
- Host unit: `sh tests/run.sh` — all 7 suites pass (11 + 26 + 30 + 14 + 11 + 11 + 7). Actually run, after the revert.
- ESP32 build: `pio run` SUCCESS for the restored bench firmware (RAM 7.1%, Flash 21.9%, identical size to the last verified build). The wired variant also compiled (RAM 12.4%, Flash 24.8%).
- Simulation (Wokwi): the wired firmware **FAILED**: it boot-looped (TG1WDT_SYS_RESET) during first-boot default creation, inside the first `ConfigManager::createDevice` after a successful NVS open (raw NVS write took 5 ms, so not slow flash; suspected cause: stack/size or a defect in the persistent path, **not diagnosed**). Scenarios 01 and 02 failed because of it. Afterwards the Wokwi free-plan monthly CI minutes ran out ("used up your Free plan monthly CI minute quota"), so no further simulation is possible: **simulation BLOCKED**. The shipped `main.cpp` is the pre-wiring bench firmware, last simulated at 6/6 PASS earlier on 2026-12-02 (M5b state).
- LED bench / hydraulic: not performed.

**Where the work is parked**
- `experimental/main_wired.cpp.txt`: the wired main (supervisor, TaskManager, NVS config/schedule/lock stores, task watchdog 5 s, bench commands `zones`, `fault`, `clearfault`, bench "BUSY" policy kept, NoStop/NullClock stubs, budget deliberately not attached). Not built, known to boot-loop in simulation.
- `experimental/scenarios/07_*, 08_*`: scenarios for config persistence across reboot and the durable fault lock. Never passed (never reached them).

**Next steps for whoever resumes**
1. Reproduce the hang with a smaller step (e.g. call `cfg.createDevice` after `nvs.begin()` with serial traces), check loop-task stack high-water mark (`SET_LOOP_TASK_STACK_SIZE`, make `ConfigState`/`ScheduleState` locals static) and whether `DurableObject<ConfigState>` buffers fit.
2. Do not feed/arm the task watchdog around first-boot storage init without measuring its duration.
3. Re-run `sh simulation/run.sh` (needs a Wokwi plan with CI minutes) including scenarios 07/08 before claiming M5 wiring done. Until then M4/M5 code is host-tested only and is not part of the running firmware.

## M6a report: REST service layer (2026-12-02)
**Results (separate categories):**
- Host unit: `sh tests/run.sh` — 11 engine + 26 config + 30 tasks/scheduler + 14 budget + 11 safety + 11 storage + 7 persist + 12 api pass (ASan+UBSan, -Wall -Wextra -Werror). Actually run.
- ESP32 build: `pio run` SUCCESS (RAM 7.1%, Flash 21.9%); new sources compile for the target but are not linked into the running firmware.
- Simulation: **BLOCKED** (Wokwi free-plan CI quota used up; and this milestone changes no firmware behaviour, pins or serial protocol). LED bench / hydraulic: not performed.

**What was added:** `Json.h/.cpp` (strict bounded flat-object parser, bounded writer), `Api.h/.cpp` (`AuthService`, `ApiService`), `tests/test_api.cpp`, spec notes in docs/API_SPEC.md. All mutations go through ConfigManager/TaskManager/SafetySupervisor, so every existing invariant (one active zone, bounds, revision, persist-before-success, no dup tasks) holds; the API never touches the driver; no raw GPIO endpoint exists; GET can never start or stop anything.

**Known limitations**
- No HTTP server, no timeouts/slow-client handling, no TLS (trusted LAN only); handle() must run in the single main-loop context. Slow HTTP must be proven not to delay the safety path before any field use.
- Users/sessions are RAM only; no provisioning flow; login throttle is global (one attacker can lock out everyone for 30 s: accepted trade-off, physical STOP and bench serial are unaffected).
- Auth hasher/RNG for ESP32 not implemented; tests use a non-secure fake hash.
- Response body capped at 4 KiB; schedules/automations, system config/info and log detail endpoints missing; log events expose numeric enum codes, not Vietnamese text (UI concern, M7).
- Daily budget and clock are not part of the API wiring (budget not attached anywhere yet).

**Next:** M7 dashboard needs the transport; first resolve the M5c boot-wiring hang and re-run the simulation before putting an HTTP server on the board.

## Wokwi -> Velxio, M5c boot wiring completed (2026-12-02)
**Results (separate categories):**
- Host unit: `sh tests/run.sh` — 11 + 26 + 30 + 14 + 11 + 11 + 7 + 12 pass (ASan+UBSan, -Wall -Wextra -Werror). Actually run.
- ESP32 build: `pio run` SUCCESS (RAM 13.0%, Flash 25.7%) with the wired `main.cpp`. Actually run. Note the installed PlatformIO platform is now pioarduino 61.04.00 (Arduino-ESP32 4.0.0 / IDF 6.1.1): an experiment replaced the global `espressif32` platform; `platformio.ini` still says `platform = espressif32` and should be pinned.
- Simulation (Velxio, self-hosted QEMU ESP32): **8/8 PASS** (01-08) via `sh simulation/run.sh`. It simulates the **Velxio-toolchain build (arduino-esp32 3.x / IDF 5.5) of the same sources, NOT the PlatformIO binary**: the PlatformIO binary panics Velxio's QEMU when a core idles ("Cache disabled but cached memory region accessed"; cause not investigated further, treated as an emulator/toolchain-version issue). So the PlatformIO binary has **no simulation coverage**.
- LED bench / hydraulic / real-flash power-cut: not performed.

**Why Velxio:** Wokwi's free CI quota ran out; Velxio is self-hosted (AGPLv3, Docker, no account/token/Internet at run time). Removed: `wokwi.toml`, Wokwi CLI/token use, VCD capture. `diagram.json` kept only as wiring reference (not used by any tool now). The Wokwi token that was pasted into the session should be revoked at wokwi.com.

**Bugs found by the simulation and fixed in the new firmware wiring**
1. Loop-task stack overflow during first-boot config creation (NVS multi-page write) => crash/hang (this was the M5c hang seen under Wokwi). Fix: `SET_LOOP_TASK_STACK_SIZE(16 KB)` + static buffers; minimum free stack ~10.8 KB in simulation (`stack` command). **Measure on hardware.**
2. `a 0` started a 5 s run (the queue treats 0 as "zone default"); the serial path now rejects an explicit 0 as INVALID_DURATION. Scenario 02 covers it.
3. Persistent fault lock was read before NVS was opened (ignored after reboot). NVS is now opened first. Scenario 08 covers it.

**Firmware behaviour now (bench):** boot LOCKED with outputs OFF -> NVS init -> supervisor checks -> config load/restore (first boot creates devices "Bench A/B" + zones) -> schedules restore. Serial commands unchanged plus `zones`, `fault`, `clearfault`, `stack`; `unlock` can answer SAFETY_FAULT/STOP_ACTIVE. Starts go ConfigManager/TaskManager -> engine -> LedOutput. Serial path keeps the old "BUSY, no queue" policy. Task watchdog 5 s (reset => LOCKED). Corrupt/unreadable NVS or config => BOOT_FAULT + persistent lock (explicit `clearfault` + `unlock`).

**Known limitations**
- (Historical; physical STOP GPIO34 is now read in firmware, see top status.) No physical STOP input (stub), no RTC (schedules never fire), daily budget not attached (needs a trusted clock): the bench stays unenforced on daily limits. Serial "BUSY" policy bypasses the queue by design for the bench.
- No stop-latency measurement yet (runner checks pins after ~50 ms); NVS wear, power-cut during write and the PlatformIO binary are untested.
- First-boot defaults and the LED guard are unchanged; API transport (M6b) is still not in the firmware.
- Velxio image tag `:master` is unpinned; pin its digest. The runner replays the old scenario YAML subset only (wait-serial, write-serial, delay, expect-pin).

## PlatformIO platform pinned (2026-12-02)
- `platformio.ini` now pins pioarduino **55.03.39** (Arduino-ESP32 3.3.9 / IDF 5.5.4). `pio run` SUCCESS (RAM 12.6%, Flash 25.5%). Actually run. This replaces the unpinned `espressif32` (which had drifted to Arduino 4.0.0 / IDF 6.1.1).
- Simulation of the **PlatformIO binary** on Velxio: still **FAILS 0/8** (same "Cache disabled but cached memory region accessed" panic on idle, now on IDF 5.5.4 as well), so the IDF version is not the cause; likely sdkconfig differences (Velxio disables task/interrupt watchdog). Not investigated further. Simulation coverage remains the Velxio-toolchain build of the same sources (8/8 PASS, see above). Do not report PlatformIO-binary simulation as passed.

## M6b-1: HTTP request parser/formatter (host-tested only) (2026-12-02)
- Added include/Http.h, src/Http.cpp, tests/test_http.cpp (suite added to tests/run.sh). Transport-agnostic, non-blocking: strict HTTP/1.x head parsing (bare CR/LF, folding, duplicate Content-Length/Authorization, Transfer-Encoding, Expect, wrong Content-Type, oversize head/path/query/body all rejected with the right status), Bearer token accepted only in exact 32-hex shape, idle 2 s / total 5 s request timeouts (millis-wrap safe), one response per connection, no CORS, Cache-Control: no-store, exact Content-Length, bounded formatter.
- Host unit: 9 suites pass (http: 6 tests incl. 3000 fuzzed requests) under ASan+UBSan, -Werror. Actually run.
- NOT done: socket server/WiFi on ESP32 (needs owner decisions on credentials storage and network exposure), PBKDF2/RNG adapters, firmware wiring, simulation of HTTP. The parser has not been run on the ESP32 or in the emulator. Trusted-LAN plain HTTP only.

## M6b-2: ESP32 crypto adapters (2026-12-02)
Separate result lines:
- **Host unit:** `sh tests/run.sh` — 10 suites pass (new: crypto, 8 tests; api/http updated for the new hasher interface). Crypto tests use OpenSSL as an independent PBKDF2 reference (known-answer vectors cross-checked with python hashlib), error injection (backend failure/zero output/corrupt output, hash Busy/Failed, no entropy, stuck/biased/read/seed/generate failures) and isolation tests with fakes. Actually run (ASan+UBSan, -Werror).
- **Target build:** `pio run -e esp32dev` SUCCESS (RAM 12.9%, Flash 27.0%); mbedTLS PBKDF2, bootloader_random and FreeRTOS worker link.
- **Simulation (Velxio-toolchain build of the same sources):** 10/10 SIM PASS (01-08 unchanged, 09 crypto self-test, 10 STOP during PBKDF2). The PlatformIO binary was not simulated in this run (see Issue #3 notes below). The emulator RNG proves nothing about physical entropy.
- **Hardware verification:** NOT performed. Not done on a real ESP32: iteration-count benchmark (10 000 is provisional), physical entropy behaviour, worker timing, stack use. Needs owner approval for an upload.
- **Known limitations:** crypto is not wired into any network service yet (no AuthService instance in firmware, no persisted accounts, no provisioning command); ConditionedRandom/ApiService are not thread-safe (M6c must serialize); health tests are stuck-source detectors only; NVS (and later Wi-Fi credentials) unencrypted without flash encryption, which was not enabled; plain HTTP.
- Decisions recorded in docs/SECURITY.md. API change: `PasswordHasher::hash` now returns CryptoResult and takes the iteration count; `AuthService` stores version and iterations per account.

## Issue #3: PlatformIO binary now simulated (2026-12-02)
- Root cause (found by a separate Opus worker, trigger proven by A/B build): Arduino core boots at 160 MHz then calls setCpuFrequencyMhz(240); Velxio's QEMU cannot survive that switch (reported as a "Cache disabled" panic). Not the IDF version, not firmware logic. Mechanism beyond the trigger is a hypothesis.
- Fix: sim-only env `esp32dev_sim` (f_cpu 160 MHz, otherwise identical). `simulation/run.sh` now builds and simulates **that PlatformIO binary**. Cherry-picked from branch fix/pio-sim-binary (04f46b8).
- Simulation: **10/10 SIM PASS** on the esp32dev_sim PlatformIO binary (run in this session). Host unit: 10 suites pass. Target build: esp32dev and esp32dev_sim SUCCESS.
- Limitation: the 240 MHz production binary (`esp32dev`) is still never simulated and never flashes the sim env. Owner decision pending: pin production to 160 MHz, or keep the gap.
- Watchdog check (requested after the worker's finding): setup now logs `WDT add=0 subscribed=1` and the feed reports `WDT_FEED_FAIL` if ever rejected; neither fired, so the loop task is armed and every firmware feed succeeded. A single `esp_task_wdt_reset: task not found` line at boot comes from a caller outside the project code and is unexplained; it is not a failure of the safety feed. Real-board confirmation is still required.

## Open owner decision (noted 2026-12-02): production CPU clock vs simulation
The 240 MHz production binary (`esp32dev`) is never simulated; only `esp32dev_sim` (160 MHz) is. Options: (a) set f_cpu 160 MHz on `esp32dev` so the simulated and flashed binaries are identical; (b) keep 240 MHz and accept the gap. Undecided; default stays (b) until the owner chooses. Also pending: pioarduino/Velxio image pinning, real-board confirmation of the watchdog and PBKDF2 benchmark.

## M6c: network task, shared lock, serial provisioning (2026-12-02)
Separate result lines:
- **Host unit:** 11 suites pass (new: gateway, 6 tests: two-phase login with hash outside the lock, lockout/failure mapping, provisioning validation and durability, account/Wi-Fi persistence and hostile snapshots, end-to-end HTTP exchange). ASan+UBSan, -Werror. Actually run.
- **Target build:** esp32dev and esp32dev_sim SUCCESS. RAM 26.7%, Flash 76.2% (Wi-Fi stack; the 1.3 MB app partition is getting tight).
- **Simulation (historical, superseded by 13/13 on the esp32dev binary, see top status; PlatformIO binary of esp32dev_sim at that time):** 11/11 SIM PASS (new 11: serial provisioning persists across reboot, refused while unlocked, bad input rejected, serial log contains no secrets). The emulator has no usable network: **Wi-Fi association, the listener and any HTTP request are NOT exercised**; the scenario only shows the task starts and reports state=connecting without disturbing the valve logic.
- **Hardware verification:** NOT performed (Wi-Fi, HTTP serving, reconnect behaviour, RF/entropy interplay, PBKDF2 timing).
- **Limitations:** see docs/SECURITY.md (M6c notes). Not done: API endpoints for settings/automation (Issue #7), UI hosting (Issue #9), rate limiting per client, TLS.

## Issue #23: ESP-IDF 5.5.5 (2026-12-03)
- `platformio.ini` now pins pioarduino **55.03.312-1** (Arduino-ESP32 3.3.12 / ESP-IDF 5.5.5) for the I2C driver fix (espressif/esp-idf#18438), checked in the linked library. This replaces 55.03.39.
- Host 204/204, node 35/35, `pio run -e esp32dev` SUCCESS, Velxio 15/15 on the new artifact (simulation only). Hardware verification: NOT performed.

## Source audit & on-device smoke test (2026-12-20, commits `92b594c`..`6146c46`)
Separate result lines:
- **Host unit:** `sh tests/run.sh` — **PASS 215/215** (13 suites, ASan+UBSan, `-Wall -Wextra -Werror`); `node --test simulation/test/runner.test.mjs simulation/test/mcp-circuit.test.mjs` — **PASS 35/35**; `simulation/web/server.cpp` compiles cleanly (`-Werror`).
- **ESP32 build:** `pio run -e esp32dev` & `pio run -e esp32dev_240_diag` — **SUCCESS** (RAM 27.7% = 90 904 / 327 680 B, Flash 81.4% = 1 066 340 / 1 310 720 B; 0 warnings with `-Wall -Wextra`).
- **Simulation (Velxio, PlatformIO `esp32dev` 160 MHz artifact):** `VELXIO_CONTAINER=velxio-issue1 VELXIO_PORT=3081 sh simulation/run.sh` (from stopped container) — **PASS 15/15** (`dirty=false`, 4 MB flash SHA-256 `394aa411f1f3168d3014c21125e602fd42351e397ff3b524eb5594b520259b55`, `firmware.factory.bin` SHA-256 `78f459092aa6c89a1475354f6a55a766031b063d5ab145ab133e446f596b3090`). Wi-Fi/HTTP not simulated.
- **On-device bare-board serial smoke test (owner-authorized, LED-only):** `/dev/ttyUSB0`, `ESP32-D0WD-V3 (rev v3.1)`, 160 MHz — **PASS**: boot `LOCKED outputs=OFF`, `WDT init=259 reconf=0 add=0 subscribed=1 armed=1` (no `task not found` error), GPIO34 fail-closed `stop=1 latched=1`, `STACK_FREE_MIN 12688`, `CRYPTO selftest=PASS rng_source=READY rng=OK health=OK`, `cryptobench 10000` = `1616 ms`, NVS config persisted across `reboot`.
- **Wired LED bench (STOP switch + latency) / Wi-Fi+HTTP on board / hydraulic:** NOT performed.

## Storage RAM measurement (2026-12-20)

The baseline was master `aab1dc1`, including the prior source audit. Build both revisions with `pio run` and compare the esp32dev linker totals. Static RAM fell from 90,904 to 84,760 bytes (6,144 bytes freed). Application flash fell from 1,066,340 to 1,066,292 bytes. The A/B reader now reads directly into two record images and copies only the selected payload. A cold save scans the same images and reuses one to assemble the write. Both slots still undergo length and CRC validation. All storage calls must continue to be serialized.

The loop checks STOP before its final task tick. RTC reads already have a 20 ms transaction timeout and periodic retry. NVS writes can still hold the shared firmware lock; actual STOP latency during flash work needs a wired bench. The 29,176-byte embedded page polls status every two seconds while visible and reloads lists on revision changes. The network task serves one client at a time. Real LAN timings, heap high-water use and flash latency require device measurements.

Implementation references compared: [Arduino-ESP32 Preferences](https://github.com/espressif/arduino-esp32/blob/master/libraries/Preferences/src/Preferences.cpp) reads an NVS blob into caller storage; [littlefs configuration](https://github.com/littlefs-project/littlefs/blob/master/lfs.h) allows preallocated read/program buffers.

- Host unit PASS, 216 cases across 13 suites (baseline 215).
- ESP32 160 MHz build PASS.
- ESP32 240 MHz diagnostic build PASS.
- Velxio 160 MHz simulation PASS, 15/15 including the repeated reboot in scenario 07. Runner/circuit unit tests PASS, 35/35.
- LED bench and board serial BLOCKED. USB identified one CP2102; physical wiring was unknown. No upload or reset.
- Hydraulic BLOCKED. No actuator testing authorized.

## HTTP RAM measurement (2026-12-20)

Compared with `f918f26`, `pio run` for esp32dev reduced static RAM from 84,760 to 78,808 bytes (5,952 freed). Flash grew by 36 bytes to 1,066,328. The single-client exchange reuses one buffer for headers, then the body, then the formatted response. Header fields are copied out before body reception. The synchronous handler must finish reading the request before response formatting starts. The API response remains separate. Each body copy is bounded by the received chunk and remaining Content-Length.

The host regression covers an 8 KiB body received bytewise, in 256-byte chunks and all at once, followed by an empty GET. Velxio has no HTTP client, so existing safety scenarios apply unchanged. LAN latency and heap use remain unmeasured. Issue #6 stays open.

- Host unit PASS, 217/217 across 13 suites with `sh tests/run.sh`.
- ESP32 160 MHz build PASS. An overlapping build lost dependency files. The simulation build succeeded after that conflict.
- ESP32 240 MHz diagnostic build PASS.
- Simulation PASS, 15/15 with `VELXIO_CONTAINER=velxio-issue1 VELXIO_PORT=3081 sh simulation/run.sh`. The default container failed the image and binding check.
- Runner and circuit PASS, 35/35 with `node --test simulation/test/*.test.mjs`.
- LED bench BLOCKED. No physical board access authorized.
- Hydraulic BLOCKED. No physical testing authorized.

## #1 Khôi phục sau STOP và lỗi khởi động (2026-12-20)

Sau mỗi boot và STOP vật lý, nhả STOP, gửi `rearm` qua USB rồi mới `unlock` qua USB hoặc API quản trị. Cả hai chân phải tắt. Không ghi flash để nhớ STOP. Do đó mọi lần khởi động đều chốt lại, kể cả khi GPIO34 đang HIGH. `clearfault` chỉ xóa lỗi có thể phục hồi. Lỗi khởi tạo hoặc bản ghi khóa hỏng yêu cầu sửa nguyên nhân rồi boot lại thành công. Khóa bền hợp lệ vẫn cần xóa chủ động.

Ca 16 thử nhả STOP, xóa lỗi, mở khóa và chạy khi chưa rearm, thêm lỗi đồng thời và reset, sau đó thử khôi phục. Host kiểm thêm BootCheck với dữ liệu vùng còn dùng được, lỗi lồng nhau và API quản trị. Chưa tiêm lỗi flash thật. Đường STOP vẫn dùng khóa chung với HTTP và flash, chưa xác nhận 100 ms. Giữ LED-only và để #1 mở.

Host PASS 222/222. Build ESP32 PASS cả hai cấu hình. Runner PASS 35/35. Chromium PASS 7/7. Velxio 160 MHz PASS 16/16. Bàn LED và thủy lực BLOCKED. Lệnh và mã kiểm tra ảnh flash trong TEST_RESULTS.txt.

## #1 và #6 – STOP khi HTTP hoặc lưu trữ giữ khóa (2026-12-20)

Dựa trên #28 (`3541fb7`). Đọc socket và băm mật khẩu diễn ra ngoài khóa, nhưng
`ApiGateway` giữ `fwLock` trong lúc phát hành phiên và khi hoàn tất cấp tài khoản
có ghi NVS. Vòng lặp chờ khóa trước khi gọi `safety.poll`. Hai kiểm thử host dừng
ngay trong các bước này và kích hoạt STOP. Khi bỏ lần chạy monitor trong ca
đăng nhập, kiểm tra LED tắt thất bại. Các ca này kiểm tra thứ tự, không đo thời gian.

`monitorStop` lấy mẫu sau mỗi lần nghỉ một tick. Chỉ đường GPIO dùng chung vùng
tới hạn ngắn. Mẫu LOW tắt LED và được giữ cho tới khi bộ chống dội đọc.
Mỗi lần bật cũng đọc lại chân. Supervisor vẫn quản lý chốt, hàng đợi, kiểm tra
đầu ra và yêu cầu rearm rồi unlock. Lỗi cấu hình GPIO34 hoặc tạo tác vụ gây
BootCheck. Giữ LED-only và sơ đồ chân. Khi ghép #24 cần giữ cả kiểm tra lỗi
cấu hình chân và tác vụ riêng, tránh cấu hình chân hai lần.

Giới hạn còn lại gồm thời gian tạm dừng CPU khi ghi flash, khả năng bỏ sót xung
giữa hai mẫu, stack tác vụ mới và độ trễ đồng bộ trạng thái sau khi tắt LED.
STOP qua HTTP/USB, watchdog và deadline vẫn có thể chờ khóa. Tiếp theo cần
kiểm thử deadline khi ghi chậm, tách ghi flash khỏi khóa với kiểm tra revision
trước khi công bố và đo độ trễ trên bàn LED sau khi có phép.

- Host unit PASS 224/224, `sh tests/run.sh`.
- ESP32 build PASS cả esp32dev và esp32dev_240_diag, `pio run`.
- Velxio PASS 16/16, ca 12 thêm cryptobench, `VELXIO_CONTAINER=velxio-issue1 VELXIO_PORT=3081 sh simulation/run.sh`.
- LED bench BLOCKED, chưa được phép thử.
- Hydraulic BLOCKED, chưa được phép thử.

## #1, #6, #16 — Deadline và STOP phần mềm khi khóa chung bận

Nền PR #29, `7089587`. Trước thay đổi, khi một tác vụ đang ghi flash và giữ
`fwLock`, chỉ GPIO34 tắt được LED qua bộ giám sát riêng. Sau khi lấy lại
khóa, vòng lặp còn có thể chuyển từ A sang B trước khi đọc lệnh USB.

- Engine chuyển mốc bắt đầu và thời lượng xuống bộ giám sát. Bộ giám sát
  dùng phép trừ số nguyên không dấu, tắt LED khi hết hạn và từ chối bật nếu
  việc ghi trước khi chạy đã kéo dài quá hạn. Engine và hàng đợi cập nhật
  khi lấy lại khóa. Hết hạn bình thường vẫn cho phép chuyển vùng.
- Tác vụ USB đọc tối đa 32 byte mỗi lượt. `stop` nguyên dòng và `!` giữa
  dòng tắt LED, bỏ lệnh cũ đang đợi và ưu tiên xử lý trước tick. Bốn chỗ
  đợi dành cho lệnh thường, quá tải có thể bỏ lệnh và báo `Line discarded`.
  `stop` hủy mọi lượt, `!` còn khóa máy. Không đổi chân hay cú pháp.
- HTTP chỉ ngắt sớm với POST /api/v1/system/stop, thân trống hoặc JSON
  object hợp lệ và phiên còn hạn. Khóa bảng phiên tách khỏi khóa firmware.
  API vẫn xử lý quyền và hủy tác vụ dưới khóa chung. Mỗi nguồn STOP giữ
  ngăn bật riêng tới khi xử lý xong. Không nguồn nào bỏ được chốt GPIO34.
- Tham khảo [Grbl](https://github.com/gnea/grbl/blob/master/grbl/serial.c)
  tách ký tự điều khiển và [Marlin](https://github.com/MarlinFirmware/Marlin/blob/2.1.x/Marlin/src/feature/e_parser.cpp)
  nhận diện lệnh khẩn trong luồng nối tiếp. Ở đây dùng tác vụ đọc riêng,
  không chạy mã Serial hoặc parser trong vùng tới hạn GPIO.

Kiểm thử host dừng ngay trong callback ghi blob hoặc trước khi gateway
lấy khóa. Kiểm tra mức LED ở 999 và 1000 ms giả lập qua tràn millis,
đếm mọi lần bật A/B và thử STOP chồng lấp với xung GPIO34. Socket chạy
trên loopback với lõi API. Velxio kiểm tra cạnh lên sau STOP trong ca 05,
không tạo được hàng đợi qua USB và không mô phỏng HTTP.

Giới hạn còn lại gồm lúc flash làm CPU ngừng chạy, tràn UART trước khi
đọc, HTTP còn chờ client khác hoặc băm mật khẩu, watchdog và thời gian
đồng bộ trạng thái sau khi tắt. Chưa xác minh mốc 100 ms. Bước tiếp theo
là đo stack tác vụ USB và độ trễ từ nhận lệnh đến GPIO dưới tải trên bàn
LED khi có phép, kiểm tra tác vụ mạng với client chậm và tách ghi flash
khỏi khóa có kiểm tra revision. Giữ LED-only và khóa sau reset.

- Host unit PASS 228/228, `sh tests/run.sh`.
- Socket loopback PASS, `sh simulation/web/run.sh --test-stop`.
- ESP32 build PASS esp32dev và esp32dev_240_diag, `pio run`.
- Runner và MCP PASS 36/36, `node --test simulation/test/runner.test.mjs simulation/test/mcp-circuit.test.mjs`.
- Velxio PASS 16/16, `VELXIO_CONTAINER=velxio-issue1 VELXIO_PORT=3081 sh simulation/run.sh` trên esp32dev.
- LED bench BLOCKED, chưa có phép.
- Hydraulic BLOCKED, chưa có phép.

## #1, #16 — Lệnh USB cũ qua STOP (2026-12-21)

Trên host, khi A chạy và B chờ, STOP HTTP của operator gặp hàng đợi USB
`unlock`, `a 1`. Với GPIO34, hàng đợi có thêm `status`, `rearm` và vòng lặp
chờ 51 ms sau mẫu HIGH đầu tiên. Trước sửa, cả hai ca đều bật A lần thứ hai
dù không có byte mới (kiểm thử đỏ ở `19eb348`). Sau sửa chỉ có cạnh lên ban
đầu, A/B tắt, hàng đợi trống và máy khóa. Kiểm tra lại bằng `sh tests/run.sh`.

StopCutoff đổi thế hệ khi nhận STOP phần mềm hoặc mẫu LOW đầu tiên. USB
ghi nhận thế hệ trước khi đọc byte đầu dòng và kiểm tra khi rút lệnh,
rồi kiểm tra lại sau khi lấy mẫu STOP ngay trước khi xử lý. Trong khi
còn STOP phần mềm hoặc chưa xác nhận HIGH liên tục 50 ms, dòng điều
khiển mới cũng bị loại (`STOP_ACTIVE stale`). Vẫn nhận `stop`, `!`,
`lock` và `status`. Sau STOP vật lý cần gửi mới `rearm`, `unlock` và lệnh
chạy. STOP HTTP vẫn kiểm tra phiên, phương thức, đường dẫn và JSON.

Điểm kiểm tra cuối phân định lệnh đã bắt đầu thực thi. Nếu STOP đến sau
đó, khóa GPIO chặn bật lại cho tới khi lõi xử lý STOP. Không hoàn tác
thay đổi cấu hình đã bắt đầu. Chưa biết thời điểm byte đến bộ đệm UART
trước khi phần mềm đọc. Chưa đo tràn RX, độ trễ, stack hoặc Wi-Fi trên bo.
Giữ LED-only. Bàn LED và thủy lực BLOCKED.

Kết quả nhánh trên #30 (mã nguồn `2e03185`, tài liệu đang sửa khi chạy).
Host PASS 231/231, socket STOP PASS, runner và MCP PASS 36/36. Cả hai
cấu hình `pio run` PASS. Velxio esp32dev PASS 16/16, ca 16 nhận
`STOP_ACTIVE stale` khi nối `rea` trước LOW với `rm` sau nhả. Xem
README và TEST_RESULTS.txt để chạy lại. Mô phỏng không có HTTP.

## #1, #16 — Dữ liệu UART0 còn trong driver khi STOP

Trên PR #31 (`1de3a46`), A chạy và B chờ. Để nguyên `rearm`, `unlock`, `a 1` trong RX, chỉ đọc sau HTTP STOP 200 hoặc sau GPIO34 HIGH đủ 50 ms. Không gửi thêm byte. Host ghi hai cạnh bật và A chạy lại vì lúc đọc mới gắn thế hệ. Sau sửa chỉ còn cạnh khởi chạy đầu, cả hai tắt và hàng chờ rỗng. Kết quả giống nhau trên bản tích hợp cục bộ có #24–31.

[Grbl](https://github.com/gnea/grbl/blob/master/grbl/serial.c) bỏ dữ liệu bằng cách dịch đuôi hàng đợi. Cách đó ở đây có thể mất `!` hoặc `stop`. [Arduino-ESP32](https://github.com/espressif/arduino-esp32/blob/3.3.12/cores/esp32/esp32-hal-uart.c) đếm byte khả dụng nhưng [ESP-IDF 5.5.5](https://github.com/espressif/esp-idf/blob/v5.5.5/components/esp_driver_uart/src/uart.c) còn giữ một lô khi vòng RX đầy. Dùng uart_read_bytes với thời gian chờ bằng 0. Khi nhả chặn, khóa riêng RX bao trùm việc chuyển thế hệ sang trạng thái cho phép và xử lý dữ liệu tồn. Nhả khóa chân trước khi đọc. Đường tắt khẩn không đợi khóa RX. Giữ thế hệ 0 cho dữ liệu tồn, kể cả dòng chưa hết, vẫn nhận STOP. Nếu lỗi đọc thì tiếp tục chặn lệnh điều khiển đến khi đọc cạn.

Tối đa 12 lượt × 32 byte khi nhả, ứng với [vòng mặc định 256 byte](https://github.com/espressif/arduino-esp32/blob/3.3.12/cores/esp32/HardwareSerial.cpp) và tối đa 128 byte lưu tạm trên esp32dev. Đánh giá lại nếu đổi driver, kích thước vòng hay SoC. Byte đến đồng thời có thể bị từ chối, lệnh mới sau ranh giới không cần khoảng chờ bổ sung. Vẫn có giới hạn inbox bốn dòng. Không xác định tuổi byte chưa công bố từ ISR, FIFO phần cứng, cầu USB hoặc máy gửi. Không bảo đảm khi mất byte do tràn. Chưa đo độ trễ hay stack USB và monitor trên bo. Giữ LED-only và sơ đồ chân.

Ca host dùng đồng hồ giả ở 49/50 ms, vòng đầy, vùng tạm, dòng dở, lỗi đọc và khôi phục mới. Ca Velxio 16 kiểm tra thêm `status` vẫn báo chốt sau dòng dở. Không dùng mô phỏng để suy ra tuổi byte hoặc kết quả Wi-Fi.

Kết quả trên mã 5d1a641 và ca 16 ở 56c507d. Lần chạy trung gian dừng vì kỳ vọng sai `stop=0`. Cả hai trường trạng thái đều báo chốt cho tới khi rearm.

- Host unit PASS 233/233 trên nhánh, 241/241 trên bản tích hợp cục bộ, `sh tests/run.sh`.
- Socket PASS `sh simulation/web/run.sh --test-stop`, tích hợp PASS `sh tests/socket.sh`, trace và Chromium.
- Runner và MCP PASS 36/36 trên nhánh, 37/37 tích hợp, `node --test simulation/test/runner.test.mjs simulation/test/mcp-circuit.test.mjs`.
- ESP32 build esp32dev PASS trên cả hai cây, `pio run`.
- ESP32 build esp32dev_240_diag PASS trên cả hai cây, `pio run`.
- Velxio esp32dev PASS 16/16, `VELXIO_CONTAINER=velxio-dace24 VELXIO_PORT=3094 sh simulation/run.sh`. Bản tích hợp PASS 16/16 với velxio-issue1 cổng 3081.
- Bàn LED BLOCKED, chưa có phép đo trên bo.
- Thủy lực BLOCKED, chưa có phép thử van.

Bản tích hợp được chạy từ bản sao chỉ mục không có .git nên báo cáo ghi unknown/dirty. Đã đối chiếu bản vá, mã băm ảnh flash, firmware.factory.bin và 16 log trên từng cây.
