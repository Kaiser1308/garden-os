# RTC và giới hạn tưới mỗi ngày: Implementation Plan (Issue #2)

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Firmware có giờ thật từ DS3231 và áp dụng giới hạn tưới mỗi ngày; không chắc giờ thì không tưới.

**Architecture:** `RtcClock` (logic thuần, host test được) thay `NullClock`; adapter I2C mỏng nằm riêng. `DailyBudget` và `Scheduler` có sẵn được nối vào `main.cpp`, thêm cách đưa mốc ngày về đúng khi đặt giờ.

**Tech Stack:** C++11, Arduino `Wire`, PlatformIO `esp32dev`, Velxio.

**Spec:** `docs/superpowers/specs/2026-12-03-rtc-daily-budget-design.md`

## Global Constraints
- Giữ chặn `GARDEN_LED_PROTOTYPE`, watchdog 5 giây panic=true, STOP không cần đăng nhập và không tự chạy lại. Không nạp board.
- GPIO21 = SDA, GPIO22 = SCL, địa chỉ 0x68, timeout I2C 20 ms. Không đọc I2C khi đang tưới.
- DS3231 giữ UTC; giờ địa phương = UTC+7; `dayNumber` = số ngày địa phương từ 1970-01-01; thứ Hai = 0.
- Trước khi sửa symbol: `node .gitnexus/run.cjs impact <symbol> --direction upstream --repo .`. Đã chạy cho các lớp chính: LOW, một số kết quả UNKNOWN do trùng tên (chạy lại bằng `--uid`). HIGH/CRITICAL thì báo chủ dự án.
- Làm trên nhánh `feat/2-rtc-daily-budget`. **Không commit cho tới khi chủ dự án đồng ý**; lúc đó chạy `detect-changes` rồi commit một lần.
- Mỗi test phải thấy FAIL trước khi viết code. Mỗi task kết thúc bằng `sh tests/run.sh` xanh.

## Review Focus
- Một lần đọc I2C nhiễu lúc boot: không được thành mốc giờ sai (Task 2).
- Gõ sai ngày, ví dụ `time 2026-02-30 10:00:00`: từ chối, không ghi vào DS3231 (Task 2).
- `budget_recover` khi bản ghi không hỏng: từ chối, nếu không nó thành lệnh xoá giới hạn ngày (Task 5).
- Đặt nhầm năm 2036 rồi sửa ngay: lịch phải chạy lại, không cần reboot (Task 3).
- Giờ mất hợp lệ khi lệnh đang chờ: lệnh lịch không chạy, kể cả khi `bench on` (Task 4).

---

### Task 1: Thử DS3231 giả lập trên Velxio

**Files:**
- Modify: `simulation/velxio/lib.mjs` (bước `attach-rtc`), `simulation/test/runner.test.mjs`
- Tạm (scratchpad, không đưa vào repo): sketch đọc 0x68

**Interfaces:**
- Produces: bước kịch bản `- attach-rtc: ds3231`, chỉ được đặt trước mọi bước khác ngoài `set-pin`.

- [ ] **Step 1:** Viết sketch tạm dùng cùng platform với `platformio.ini`: `Wire.begin(21, 22)`, đọc 16 thanh ghi từ 0x00 mỗi giây, in hex.
- [ ] **Step 2:** Gắn bằng message `esp32_sensor_attach` `{sensor_type:'ds3231', pin:21, addr:0x68}`; nếu worker bỏ qua vì gửi sớm thì truyền qua danh sách sensor trong `start_esp32`. Đạt khi serial in đúng thời gian và giây tăng dần.
- [ ] **Step 3:** Nếu không được sau khi thử cả hai cách: ghi BLOCKED kèm log, bỏ Step 4–5 và hai kịch bản RTC ở Task 6, báo chủ dự án.
- [ ] **Step 4:** Test thất bại trước trong `runner.test.mjs`: kịch bản có `attach-rtc` gửi đúng message trên; `attach-rtc` đặt sau `wait-serial` thì FAIL với `/attach-rtc/`.
- [ ] **Step 5:** Thêm bước vào `runScenario`. Chạy `node --test simulation/test/runner.test.mjs simulation/test/mcp-circuit.test.mjs`: tất cả pass.

### Task 2: `RtcClock`

**Files:**
- Create: `include/RtcClock.h`, `src/RtcClock.cpp`, `tests/test_clock.cpp`
- Modify: `tests/run.sh` (thêm suite `clock` và `src/RtcClock.cpp`)

**Interfaces (Produces):**
```cpp
struct RtcReading { int64_t utc; bool stopped; };            // stopped = cờ OSF
class RtcDevice { public: virtual ~RtcDevice() = default;
    virtual bool read(RtcReading& out) = 0; virtual bool write(int64_t utc) = 0; }; // write cũng xoá OSF
bool decodeDs3231(const uint8_t (&reg)[16], RtcReading& out); // false: BCD/ngày sai, chế độ 12 giờ, bit thế kỷ
void encodeDs3231(int64_t utc, uint8_t (&reg)[7]);
bool parseLocalTime(const char* s, int64_t& utc);             // đúng "YYYY-MM-DD HH:MM:SS", năm 2026..2099
enum class ClockState : uint8_t { Ok, NoDevice, Stopped, OutOfRange, Disagrees, DayMismatch, Stale, NotSaved };
class RtcClock : public WallClock { public:
    RtcClock(RtcDevice& dev, uint32_t (*nowMs)());
    void setKnownDay(uint32_t day);      // gọi lúc boot nếu có ngày đã lưu
    void poll(bool watering);            // mỗi vòng lặp
    bool valid() const override; LocalTime now() const override;
    ClockState state() const;
    bool write(int64_t utc);             // ghi + đọc lại (lệch tối đa 2 giây); chưa hợp lệ cho tới accept()
    void accept(); };
```

- [ ] **Step 1:** Viết `tests/test_clock.cpp` với `RtcDevice` giả và `nowMs` giả. Các test và giá trị:
  - giờ: UTC 2026-12-03 17:00:00 → `weekday 4` (thứ Sáu), `minuteOfDay 0`, `dayNumber 20791`; encode/decode khứ hồi, gồm 2028-02-29.
  - `parseLocalTime`: nhận `2026-12-03 15:20:00`; từ chối `2026-02-30 10:00:00`, `2025-12-31 23:59:59`, `2026-12-03 24:00:00`, thừa hoặc thiếu ký tự.
  - không có thiết bị, OSF bật, năm 2025 hoặc 2100: `valid()` false và `state()` đúng lý do.
  - hai lần đọc đầu lệch nhau quá 60 giây: không hợp lệ; lần sau khớp thì hợp lệ.
  - lệch 61 giây khi đang chạy: bỏ lần đọc, giờ không nhảy; lệch 59 giây: nhận.
  - mất thiết bị: còn hợp lệ ở 600 000 ms, hết hợp lệ ở 600 001 ms; có lại và khớp thì hợp lệ lại.
  - ngày đã lưu D: nhận D−1 và D+366; từ chối D−2 và D+367 (`DayMismatch`).
  - `poll(true)` không gọi `read()`; bình thường đọc mỗi 60 000 ms, chưa hợp lệ thì mỗi 10 000 ms.
  - `millis()` tràn: giờ vẫn tăng đều.
  - `write()` thất bại hoặc đọc lại lệch: false, không hợp lệ. `write()` xong mà chưa `accept()`: không hợp lệ.
- [ ] **Step 2:** `sh tests/run.sh`: suite `clock` lỗi biên dịch vì chưa có `RtcClock.h`. Thêm khai báo với thân rỗng, chạy lại để thấy assert fail.
- [ ] **Step 3:** Viết `src/RtcClock.cpp`. Thời gian trôi cộng dồn vào `uint64_t` mỗi lần `poll`, để tràn `millis()` không ảnh hưởng.
- [ ] **Step 4:** `sh tests/run.sh`: 13 suite pass.

### Task 3: Đưa mốc ngày về đúng khi đặt giờ

**Files:**
- Modify: `include/Budget.h`, `src/Budget.cpp`, `include/Scheduler.h`, `src/Scheduler.cpp`, `include/RtcClock.h`, `src/RtcClock.cpp`
- Test: `tests/test_budget.cpp`, `tests/test_persist.cpp`

**Interfaces:**
- Consumes: `RtcClock::write/accept`, `now()`
- Produces:
```cpp
Status DailyBudget::alignDay(uint32_t day);                  // Ok | StorageError
Status Scheduler::alignTo(uint32_t day, uint16_t minute);    // Ok | StorageError
bool Scheduler::markerDay(uint32_t& out) const;              // false nếu chưa có mốc
Status setClock(RtcClock&, DailyBudget&, Scheduler&, int64_t utc); // write -> alignDay -> alignTo -> accept
```

- [ ] **Step 1:** Test ngân sách: mốc ngày 500, đã dùng 20 giây; `alignDay(100)` → mốc 100, vẫn 20 giây; `alignDay(499)` → không đổi; `alignDay(867)` (muộn hơn quá 366) → mốc 867, 0 giây, đã ghi bền. Lưu lỗi → `StorageError`, RAM không đổi.
- [ ] **Step 2:** Test lịch: `highWater_` ở ngày 4000 nhưng chưa lưu mốc; `alignTo(100, 350)`; lịch 360 chạy ở ngày 100. Phút 350 vừa đặt không kích hoạt. Lùi 10 phút thì không chạy lại lịch đã chạy. Reboot sau `alignTo` vẫn giữ mốc mới.
- [ ] **Step 3:** Test `setClock`: lưu lịch lỗi (`failKey = "sched"`) → `StorageError` và `clock.valid()` false. Thành công → hợp lệ ngay.
- [ ] **Step 4:** Chạy để thấy FAIL, viết code, chạy lại để thấy PASS. Sửa luôn chú thích `Budget.h:9` ("never goes backwards") thành "chỉ lùi khi người vận hành đặt giờ, và giữ số giây đã dùng".

### Task 4: `bench on` trong `TaskManager`

**Files:**
- Modify: `include/TaskQueue.h`, `src/TaskQueue.cpp`
- Test: `tests/test_budget.cpp`

**Interfaces (Produces):** `void TaskManager::setBenchBypass(bool on); bool TaskManager::benchBypass() const;`

- [ ] **Step 1:** Test với đồng hồ không hợp lệ: mặc định lệnh tay trả `ClockInvalid`; bật bypass thì lệnh tay chạy, `usedSec == 0`; lệnh `Scheduled` vẫn `ClockInvalid`. Đồng hồ hợp lệ + bypass: vẫn trừ giới hạn và vẫn `DailyLimitExceeded`.
- [ ] **Step 2:** Test lệnh lịch đã vào hàng đợi khi giờ hợp lệ, rồi giờ mất hợp lệ trước lượt chạy, bypass bật: kết thúc `Failed` / `ClockInvalid`, van không mở.
- [ ] **Step 3:** Chạy để thấy FAIL. Áp dụng cùng một điều kiện ở `enqueue` và `dispatch`: bypass bật, nguồn `Manual`, `!clock_->valid()`. Chạy lại để thấy PASS.

### Task 5: Nối vào firmware

**Files:**
- Create: `include/Esp32Rtc.h`, `src/Esp32Rtc.cpp` (`class Ds3231 : public RtcDevice`, trong `#ifdef ARDUINO`)
- Modify: `src/main.cpp`, `include/Budget.h`, `src/Budget.cpp`
- Test: `tests/test_budget.cpp`

**Interfaces:** Consumes mọi thứ ở Task 2–4.

- [ ] **Step 1:** Test rồi sửa `recoverFromFault()`: trả false và không ghi gì khi `!faulted()`.
- [ ] **Step 2:** `Ds3231`: một giao dịch đọc 16 thanh ghi; ghi 7 thanh ghi giờ rồi xoá bit 7 của 0x0F. `Wire.setTimeOut(20)`.
- [ ] **Step 3:** `bootStack`: `nvs.begin()` → `budget.begin()` → `safety.begin()`; truyền `&budget` vào `SafetySupervisor`; `tasks.setBudget(&budget, &wallClock)`; sau khi khôi phục lịch, `setKnownDay` bằng ngày lớn hơn giữa `watermarkDay()` và `markerDay()`. Bỏ `NullClock`. Giới hạn vùng mặc định 86400 → 600.
- [ ] **Step 4:** `loop`: gọi `wallClock.poll(engine.state() == State::Running)` ngay sau `safety.poll`.
- [ ] **Step 5:** Lệnh serial, chỉ khi LOCKED (trừ `time` không tham số). Chuỗi trả về:
  - `time` → `TIME 2026-12-03 15:20:00 valid=1 state=ok`
  - `time <giờ>` → `OK time set` | `INVALID` | `RTC_ERROR` | `STORAGE_ERROR` | `BUDGET_FAULT`
  - `bench on` / `bench off` → `BENCH on` / `BENCH off`
  - `budget_recover` → `OK budget recovered (today's usage forgotten)` | `REJECTED not faulted` | `STORAGE_ERROR`
  - `a`/`b` bị từ chối → `CLOCK_INVALID`, `DAILY_LIMIT`; phút cuối ngày → `CLOCK_INVALID`
  - `status` thêm ` bench=0|1` ở cuối; tăng bộ đệm cho đủ.
- [ ] **Step 6:** `sh tests/run.sh` pass; `pio run -e esp32dev` SUCCESS, ghi lại % RAM/Flash (trước đó Flash khoảng 76%).

### Task 6: Mô phỏng, tài liệu, kiểm tra cuối

**Files:**
- Modify: kịch bản `simulation/scenarios/*` có bật LED, `README.md`, `TEST_RESULTS.txt`, `docs/{ROADMAP,SIMULATION,HARDWARE,AUTOMATION_ENGINE,TEST_PLAN}.md`, `diagram.json` + sơ đồ dây nếu thiếu RTC
- Create: `simulation/scenarios/14_no_rtc_refused.test.yaml`, `15_rtc_time_and_daily_limit.test.yaml`

- [ ] **Step 1:** Kịch bản cũ có bật LED: gửi `bench on`, chờ `BENCH on` trước `unlock`, và lặp lại sau mỗi `reboot`.
- [ ] **Step 2:** Kịch bản 14: không có RTC; `unlock`, `a 5` → `CLOCK_INVALID`, GPIO25 = 0; `lock`, `bench on`, `unlock`, `a 5` → GPIO25 = 1.
- [ ] **Step 3:** Kịch bản 15 (cần Task 1 đạt): `attach-rtc`; `time 2026-12-03 10:00:00` → `OK time set`; 10 lượt `a 60` + `lock` + `unlock` (khoá khẩn vẫn tính đủ 60 giây); lượt 11 → `DAILY_LIMIT`. `reboot`, chờ `valid=1`, `a 60` vẫn `DAILY_LIMIT`.
- [ ] **Step 4:** `docker start velxio-issue1`; `VELXIO_CONTAINER=velxio-issue1 VELXIO_PORT=3081 sh simulation/run.sh`: 15/15 PASS; `docker stop velxio-issue1`.
- [ ] **Step 5:** Cập nhật tài liệu: kết quả thật từng dòng; bàn LED và board thật ghi "chưa chạy"; bỏ câu nói chưa gắn RTC/giới hạn ngày; ghi rõ phải đặt giới hạn thật trước khi dùng nước, và khi bỏ chặn LED thì phải bỏ `bench on`.
- [ ] **Step 6:** Review toàn nhánh, chạy `node .gitnexus/run.cjs detect-changes --scope all --repo .`, báo chủ dự án và hỏi trước khi commit. Issue #2 vẫn mở.
