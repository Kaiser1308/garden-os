# Physical STOP, Watchdog & Output Interlocks Implementation Plan (Issue #1)

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** STOP vật lý (GPIO34) luôn thắng mọi nguồn lệnh, watchdog lỗi thì fail-closed, và rearm chỉ được khi mọi kênh output đã inactive.

**Architecture:** Giữ nguyên `SafetySupervisor` (đã có latch STOP, rearm, fault lock). Thêm 3 thứ: (1) bộ lọc debounce thuần C++ `DebouncedStop` bọc một `StopSampler` (assert tức thì, release chậm) để host test được; (2) `HardwareWatchdog` báo được trạng thái armed/feed-fail và supervisor fault-lock khi không armed; (3) `Output::allInactive()` đọc lại mức GPIO để rearm/poll xác minh. `main.cpp` chỉ chứa adapter GPIO/WDT mỏng.

**Tech Stack:** C++11 (host tests: `sh tests/run.sh`, ASan/UBSan), PlatformIO esp32dev 160 MHz, Velxio simulation (`sh simulation/run.sh`).

**Spec:** GitHub issue #1 (+ `docs/HARDWARE.md`, `docs/SECURITY.md`, `include/Safety.h` header comment)

## Global Constraints

- LED-only guard (`GARDEN_LED_PROTOTYPE == 1` `#error` trong `src/main.cpp`) giữ nguyên. Không flash, không kích hoạt van thật.
- Không nới watchdog: `kWatchdogSeconds = 5`, panic=true giữ nguyên.
- STOP không auth, không phụ thuộc queue/HTTP/flash; STOP thả ra KHÔNG tự resume (cần release → `rearm` → `unlock`).
- GPIO34 chỉ input, không có pull nội: cần pull ngoài. Mức logic 3.3 V.
- Mỗi task: `sh tests/run.sh` xanh (-Wall -Wextra -Werror) trước khi commit. Commit kèm `Co-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>`.
- Quy tắc dự án (CLAUDE.md): chạy GitNexus `impact` TRƯỚC khi sửa symbol, `detect_changes` TRƯỚC khi commit.

## Quyết định cần chủ dự án xác nhận (đã chọn mặc định, đổi được rẻ)

- **Cực tính:** contact phụ của STOP là NC nối 3V3; khỏe = GPIO34 **HIGH**, pull-down ngoài 10 kΩ về GND. Đứt dây / STOP nhấn / mất 3V3 đều → LOW → `asserted()==true` (fail closed).
- **Debounce:** assert ngay ở mẫu LOW đầu tiên; release chỉ khi đủ `kStopReleaseMs = 50` ms liên tục HIGH.
- **Watchdog không armed ⇒ Fault `BootCheck`-loại mới `Watchdog`** (hệ thống khóa, cần `clearfault` rõ ràng).

## Review Focus

- STOP giữ khi boot + queue đã đầy → không thứ gì chạy sau rearm+unlock (không replay).
- STOP chatter (LOW/HIGH xen kẽ nhanh) → luôn giữ latch, không bao giờ release sớm.
- Lệnh start từ serial/API chen vào giữa 2 lần `poll` khi STOP đang assert → không được energize.
- GPIO output còn HIGH sau `emergencyStop` (stuck) → `rearm` bị từ chối, không im lặng.
- `esp_task_wdt_init/add` lỗi, hoặc `feed` lỗi giữa chừng → fault-lock, không chạy "như bình thường".

---

### Task 0: Branch + impact analysis (không sửa code)

- [ ] **Step 1:** `git switch -c fix/1-physical-stop-watchdog`
- [ ] **Step 2:** Chạy `node .gitnexus/run.cjs impact "SafetySupervisor" --direction upstream --repo .`, tương tự cho `IrrigationEngine`, `Output`, `HardwareWatchdog`, `StopInput`, `rearm`. Ghi callers/risk vào mô tả PR; báo HIGH/CRITICAL cho owner trước khi sửa. `UNKNOWN` = xác nhận bằng `rg`.
- [ ] **Step 3:** `sh tests/run.sh` để có baseline xanh (10 suite).

### Task 1: `DebouncedStop` (fail-closed, assert nhanh / release chậm)

**Files:**
- Create: `include/StopDebounce.h` (header-only)
- Create: `tests/test_stop.cpp`; Modify: `tests/run.sh` (thêm `stop` vào danh sách suite)

**Interfaces:**
- Produces:
  ```cpp
  constexpr uint32_t kStopReleaseMs = 50;
  class StopSampler { public: virtual ~StopSampler() = default; virtual bool healthy() = 0; }; // true = mạch STOP khỏe (pin HIGH)
  class DebouncedStop : public StopInput {
  public: DebouncedStop(StopSampler& s, uint32_t (*nowMs)());   // nowMs: hàm thời gian tiêm vào để test
          bool asserted() override;                              // gọi mỗi loop pass; không block
          uint32_t chatter() const;                              // số lần đổi cạnh khi đang trong cửa sổ release
  };
  ```
- Consumes: `StopInput` từ `include/Safety.h`.

- [ ] **Step 1: Viết test (fail trước)** trong `tests/test_stop.cpp`: `assert_on_first_low_sample` (1 mẫu LOW → `asserted()==true`); `release_needs_50ms_continuous_high` (HIGH 49 ms → vẫn true, 50 ms → false); `chatter_resets_release_window` (LOW xen kẽ mỗi 10 ms trong 1 s → luôn true, `chatter()>0`); `first_sample_decides_initial_state` (mẫu đầu tiên LOW → true; mẫu đầu tiên HIGH → false, để boot bình thường không bị latch; fail-closed vì dây đứt luôn đọc LOW).
- [ ] **Step 2:** `sh tests/run.sh` → FAIL (không có header).
- [ ] **Step 3:** Cài `DebouncedStop` trong `include/StopDebounce.h` (state: mẫu đầu tiên đặt trạng thái ban đầu, sau đó `highSince_`). Không dùng `delay`/allocation.
- [ ] **Step 4:** `sh tests/run.sh` → PASS toàn bộ.
- [ ] **Step 5:** Commit `feat(safety): debounced fail-closed STOP input (#1)`.

### Task 2: Watchdog fail-closed

**Files:** Modify `include/Safety.h`, `src/Safety.cpp`, `tests/test_safety.cpp` (struct `Wdt`), `src/main.cpp` (`TaskWatchdog`, `setup()`)

**Interfaces:**
- Produces: `HardwareWatchdog` thêm `virtual bool armed() = 0;` và `virtual bool feed() = 0;` (trả false khi feed không được nhận). `enum class FaultReason` thêm `Watchdog` (cuối enum, không đổi giá trị cũ vì được log dạng `uint8_t`).
- Hành vi: `begin()`: nếu `!wdt_.armed()` → `fault_=true, reason_=Watchdog` (vẫn locked, outputs OFF). `poll()`: nếu `!wdt_.feed()` → `raiseFault(FaultReason::Watchdog, now)`.

- [ ] **Step 1: Test fail trước** trong `tests/test_safety.cpp`: `wdt_init_failure_faults_at_boot` (fake `armed()=false` → `mode()==Fault`, `faultReason()==Watchdog`, `unlock()==SafetyFault`, output off); `wdt_feed_failure_locks_outputs` (đang chạy zone, fake `feed()=false` → outputs off, durable lock `ls.locked`); `wdt_feed_ok_no_fault` (hồi quy: các test cũ vẫn pass, nên `Wdt` mặc định armed/feed true).
- [ ] **Step 2:** `sh tests/run.sh` → FAIL.
- [ ] **Step 3:** Sửa `Safety.h/.cpp` theo Interfaces; cập nhật `Wdt` fake.
- [ ] **Step 4:** `src/main.cpp`: `setup()` giữ `rc` của `esp_task_wdt_init`, `esp_task_wdt_reconfigure` (khi `ESP_ERR_INVALID_STATE`), `esp_task_wdt_add`; truyền vào `TaskWatchdog::setArmed(initOk && addRc==ESP_OK && esp_task_wdt_status(nullptr)==ESP_OK)`. `feed()` trả `esp_task_wdt_reset()==ESP_OK` (giữ log `WDT_FEED_FAIL` một lần). In `WDT init=<rc> reconf=<rc> add=<rc> armed=<0|1>` (giữ chuỗi `WDT add=` cũ nếu scenario đang match; kiểm `rg "WDT add" simulation docs`).
- [ ] **Step 5:** `sh tests/run.sh` PASS; `pio run -e esp32dev` SUCCESS.
- [ ] **Step 6:** Commit `feat(safety): fail closed when watchdog is not armed or feed fails (#1)`.

### Task 3: Xác minh output inactive trước rearm (+ giữ lệnh OFF khi đang latch)

**Files:** Modify `include/IrrigationEngine.h`, `src/IrrigationEngine.cpp`, `include/Safety.h`, `src/Safety.cpp`, `src/Api.cpp` (map status mới), `tests/test_safety.cpp`, `tests/test_engine.cpp` (fake `Output`)

**Interfaces:**
- Produces: `Output::allInactive() const` (pure virtual, đọc lại mức GPIO thật; **không** chứng minh van đóng — ghi rõ trong comment); `bool IrrigationEngine::outputsInactive() const`; `Status::OutputActive` (thêm cuối enum `Status`; `rg "enum class Status"` để tìm, và cập nhật mọi `switch` — đặc biệt ánh xạ HTTP/mã lỗi trong `Api.cpp`).
- Hành vi: `rearm()` trả `Status::OutputActive` nếu `!engine_.outputsInactive()` (sau `StopActive` check). `poll()`: khi `stopLatched_` và `!outputsInactive()` → gọi lại `tasks_.emergencyStop(now)` mỗi pass (re-assert OFF); nếu vẫn active sau lệnh → `raiseFault(FaultReason::StopAsserted, now)`.

- [ ] **Step 1: Test fail trước:** `rearm_refused_when_output_stuck_high` (fake `Output` có cờ `stuck` giữ `allInactive()=false` bất kể `allOff()` → `rearm==OutputActive`, `stopLatched()` vẫn true); `stuck_output_under_stop_raises_fault`; `rearm_ok_when_inactive` (hồi quy).
- [ ] **Step 2:** `sh tests/run.sh` → FAIL.
- [ ] **Step 3:** Cài theo Interfaces. Mọi fake `Output` trong tests (`rg "struct .*: Output"`) thêm override.
- [ ] **Step 4:** `main.cpp` `LedOutput::allInactive()`: `gpio_get_level(pin)==0` cho từng pin trong `pins[]` (output đã bật nên đọc được mức đang lái).
- [ ] **Step 5:** `sh tests/run.sh` PASS; `pio run -e esp32dev` SUCCESS.
- [ ] **Step 6:** Commit `feat(safety): verify outputs inactive before rearm (#1)`.

### Task 4: STOP thắng mọi nguồn lệnh (queue đầy, serial, API, chen giữa 2 poll)

**Files:** Modify `include/Safety.h`, `src/Safety.cpp`, `src/Api.cpp` (các chỗ start/enqueue/unlock), `src/main.cpp` (`loop()`, lệnh serial `a`/`b`), `tests/test_safety.cpp`, `tests/test_api.cpp`

**Interfaces:**
- Produces: `bool SafetySupervisor::stopActive()` = `stopLatched_ || stop_.asserted()` (đọc live); `void SafetySupervisor::enforceStop(uint32_t now)` = phần "STOP" của `poll()` tách ra (không feed WDT, không stall check); `poll()` gọi lại `enforceStop`.
- Hành vi: API start/enqueue và serial `a`/`b` trả bị từ chối (dùng `Status::StopActive`, serial in `STOP_ACTIVE`) khi `stopActive()`. `loop()` gọi `safety.enforceStop(millis())` ngay trước lần `tasks.tick` thứ hai (sau `pollSerial`/`pollCrypto`).

- [ ] **Step 1: Test fail trước:** `stop_with_full_queue_flushes_and_never_replays` (đầy queue tới `kQueueMax` — xem `TaskQueue.h`; assert STOP → `queuedCount()==0`, outputs off; thả STOP → rearm → unlock → vẫn không có gì chạy); `enqueue_refused_while_stop_asserted_before_poll` (set `stop.down=true` *không* gọi `poll`, API start → `StopActive`, `f.on` không bật); `stop_asserted_between_polls_cannot_energize` (ở `tests/test_api.cpp`).
- [ ] **Step 2:** `sh tests/run.sh` → FAIL.
- [ ] **Step 3:** Cài; tìm điểm gọi bằng `rg "enqueue\\(" src` (Api.cpp, Scheduler.cpp — Scheduler đi qua `TaskManager` nên cần kiểm tra: nếu `sched.poll` có thể start khi STOP, gate nó bằng `safety.stopActive()` trong `loop()`).
- [ ] **Step 4:** `sh tests/run.sh` PASS.
- [ ] **Step 5:** Commit `fix(safety): physical STOP dominates all command sources (#1)`.

### Task 5: Adapter GPIO34 trong firmware + lệnh serial `rearm`/`stopstat`

**Files:** Modify `src/main.cpp`; Test: build + simulation (Task 6)

**Interfaces:**
- Consumes: `DebouncedStop` (Task 1), `stopActive/enforceStop` (Task 4).
- Produces (trong anon namespace): `class GpioStopSampler : public StopSampler` (`healthy()` = `gpio_get_level(GPIO_NUM_34)==1`); khởi tạo `gpio_set_direction(GPIO_NUM_34, GPIO_MODE_INPUT)` ở đầu `setup()`, **trước** `safety.begin()`; thay `NoStopInput` + cập nhật comment "no physical STOP" ở đầu file. Serial: `rearm` → `OK rearmed (still LOCKED)` / `STOP_ACTIVE` / `OUTPUT_ACTIVE`; `status` thêm `stop=<0|1> latched=<0|1>`. Cập nhật dòng help.

- [ ] **Step 1:** Cài theo Interfaces (không GPIO nào khác bị đụng; GPIO34 không strapping).
- [ ] **Step 2:** `pio run -e esp32dev` SUCCESS; `sh tests/run.sh` PASS.
- [ ] **Step 3:** Commit `feat(firmware): GPIO34 STOP adapter, rearm serial command (#1)`.

### Task 6: Mô phỏng Velxio (STOP, fail-closed)

**Files:** Modify `diagram.json`, `simulation/mcp/circuit.mjs` (nếu cần phần tử mới); Create `simulation/scenarios/12_physical_stop.test.yaml`, `13_stop_held_at_boot.test.yaml`; Modify `docs/SIMULATION.md`, `TEST_RESULTS.txt`

- [ ] **Step 1:** Thêm vào `diagram.json` một công tắc mô hình hóa contact STOP NC→3V3 + pull-down 10 kΩ tại GPIO34, **mặc định ở trạng thái khỏe (HIGH)**; nếu không thì cả 11 scenario cũ sẽ fail-closed. Xác nhận `simulation/mcp/circuit.mjs` + schema scenario hỗ trợ điều khiển công tắc/`set-control` trong lúc chạy; nếu không hỗ trợ → ghi rõ khoảng trống, chỉ giữ scenario "boot với STOP đang giữ" (đặt trạng thái công tắc ban đầu = LOW).
- [ ] **Step 2:** Viết `12`: unlock → `a 30` → pin25=1 → ngắt công tắc → pin25=0, pin26=0 → `unlock` trả `STOP_ACTIVE` → nối lại → `unlock` vẫn `STOP_ACTIVE` → `rearm` → `OK rearmed` → `unlock` OK → pin vẫn 0 (không resume). `13`: boot với STOP LOW → `unlock` = `STOP_ACTIVE`, pin 25/26 = 0.
- [ ] **Step 3:** `sh simulation/run.sh` (cần docker+node≥22; nếu exit 2 = BLOCKED, ghi đúng là KHÔNG pass). Mong đợi 13/13 SIM PASS cùng artifact SHA-256 ghi trong báo cáo; 11 scenario cũ không đổi kết quả.
- [ ] **Step 4:** Cập nhật `TEST_RESULTS.txt`/`docs/SIMULATION.md`: kết quả, SHA-256, log WDT mới; nhấn mạnh đây là mô phỏng, không phải đo phần cứng.
- [ ] **Step 5:** Commit `test(sim): physical STOP scenarios (#1)`.

### Task 7: Tài liệu thiết kế cutout độc lập + rearm (không kích hoạt van)

**Files:** Modify `docs/HARDWARE.md`, `docs/SECURITY.md` (nếu liệt kê STOP), `include/Safety.h` header comment

- [ ] **Step 1:** `docs/HARDWARE.md`: ghi cực tính GPIO34 đã chọn (3 quyết định ở trên), sơ đồ pull-down, giới hạn "stuck-healthy không phát hiện được bằng phần mềm" (cần contact phụ thứ hai hoặc test pulse — liệt kê là việc mở), thiết kế cutout thời lượng độc lập phần cứng (ví dụ timer/supervisor IC cắt enable driver relay sau T tối đa, không phụ thuộc MCU) và quy trình rearm 3 bước: nhả latching STOP cơ → firmware `rearm` (kiểm outputs inactive) → `unlock` rõ ràng.
- [ ] **Step 2:** Mục "chưa đo": ≤100 ms command→GPIO OFF dưới tải **chỉ** đo trên LED bench khi owner duyệt (#14); lưu ý host test chỉ chứng minh "1 vòng poll", và `kLoopStallMs = 1000` lớn hơn mục tiêu → cần đo thực.
- [ ] **Step 3:** Commit `docs(hardware): STOP polarity, independent cutout and rearm design (#1)`.

### Task 8: Kiểm tra cuối + PR

- [ ] **Step 1:** `sh tests/run.sh` (11 suite), `pio run -e esp32dev`, `sh simulation/run.sh` (hoặc ghi BLOCKED).
- [ ] **Step 2:** `node .gitnexus/run.cjs detect-changes --scope compare --base-ref master --repo .` (không `partial/truncated`).
- [ ] **Step 3:** Mở PR dùng skill `pr`; tick checklist #1 chỉ cho mục thực sự xong; comment lên #1 danh sách còn mở: đo ≤100 ms trên LED bench, stuck-healthy, hardware cutout vật lý. **Không đóng #1** cho tới khi owner xác nhận bench.

## Self-review

- Coverage vs #1: STOP GPIO34+debounce+fail-closed (T1,T5), STOP dominates (T4), watchdog checks (T2), outputs OFF on reset (đã có `output.begin()`; giữ), cutout/rearm design (T7), verify channels inactive trước rearm (T3), giữ fault lock (không đổi; T2 dùng nó), host regressions (T1-4), sim (T6), đo bench (T7/T8, owner-gated).
- Nhất quán tên: `StopSampler::healthy`, `DebouncedStop`, `HardwareWatchdog::armed/feed`, `Output::allInactive`, `IrrigationEngine::outputsInactive`, `SafetySupervisor::stopActive/enforceStop`, `Status::OutputActive`, `FaultReason::Watchdog`.
- Rủi ro đã biết: đổi chữ ký `HardwareWatchdog::feed` và `Output` là thay đổi interface → mọi fake trong tests phải cập nhật (T2/T3 đã nêu); log `WDT add=` có thể được scenario match.
