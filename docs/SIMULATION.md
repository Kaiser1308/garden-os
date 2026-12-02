# Virtual Hardware Lab (Velxio, QEMU ESP32)

**Phạm vi:** mô phỏng ESP32 + 2 relay + 2 LED đại diện van. Đây là *kết quả mô phỏng*, KHÔNG phải kiểm thử phần cứng thật, không chứng minh an toàn điện hay lưu lượng nước. Firmware vẫn là LED-only (guard `GARDEN_LED_PROTOTYPE` giữ nguyên). Velxio/QEMU không mô phỏng đúng: thời gian đóng/mở cơ học của relay, sụt áp, cuộn van, nhiễu, trạng thái chân khi brown-out/reset ngoài ROM, tải HTTP/Wi-Fi.

## Ba loại kết quả (luôn báo riêng)
| Loại | Lệnh | Chứng minh được | Không chứng minh |
|---|---|---|---|
| Host unit test | `sh tests/run.sh` | logic engine/config | GPIO, Serial, toolchain |
| ESP32 build | `pio run` | biên dịch/liên kết | chạy đúng |
| Simulation | `sh simulation/run.sh` | hành vi chân/Serial trên ESP32 ảo | phần cứng, điện, thủy lực |
| Hardware/LED bench | thủ công, cần chủ sở hữu | — | (chưa thực hiện) |

## Công cụ
- **Velxio** tự host (mã nguồn mở, AGPLv3), chạy bằng Docker: `docker run -d --name velxio -p 3080:80 -v velxio-data:/app/data ghcr.io/davidmonterocrespo24/velxio:master`. Lần đầu container tải các core board (vài phút); sau đó chạy offline, **không cần tài khoản, token hay quota**. Dừng: `docker stop velxio`.
- Node >= 22 (WebSocket tích hợp sẵn), PlatformIO Core (`pipx install platformio`), Docker.
- Velxio chạy QEMU ESP32 phía backend; runner nói chuyện qua WebSocket `/api/simulation/ws/{id}`: gửi `start_esp32`/`esp32_serial_input`, nhận `serial_output`/`gpio_change`/`system`.

## Tệp
- `simulation/run.sh`: `pio run` → khởi động container nếu cần → `simulation/velxio/compile.mjs` → `simulation/velxio/run.mjs`. Thiếu Docker/Node hoặc container không lên thì báo **BLOCKED** (exit 2), không bao giờ báo PASS giả.
- `simulation/velxio/compile.mjs`: biên dịch **cùng mã nguồn** bằng toolchain của Velxio (arduino-esp32 3.3.x, IDF 5.5) qua `/api/compile/`; trải phẳng `src/*.cpp` + `include/*.h`, `src/main.cpp` thành `.ino`, `-DGARDEN_LED_PROTOTYPE=1` thành `#define` (guard `#error` giữ nguyên).
- `simulation/velxio/run.mjs`: chạy lại `simulation/scenarios/*.test.yaml` (các bước `wait-serial`, `write-serial`, `delay`, `expect-pin`), ghi log serial vào `simulation/out/*.velxio.serial.log`.
- `diagram.json` (định dạng sơ đồ cũ) chỉ còn là **tài liệu đi dây tham chiếu**, runner không dùng; bảng pin bên dưới và `docs/wiring/*.svg` là nguồn chính.

### Mô phỏng chính binary PlatformIO (env `esp32dev_sim`)
Lệnh: `pio run -e esp32dev_sim && node simulation/velxio/run.mjs` (mặc định runner nạp `.pio/build/esp32dev_sim/firmware.factory.bin`; `VELXIO_FIRMWARE_B64_FILE` hoặc `GARDEN_BUILD_DIR` để chọn binary khác). `simulation/run.sh` hiện vẫn dùng đường build bằng toolchain Velxio (`compile.mjs`) và ghi chú điều đó.

**Nguyên nhân panic trước đây** ("Guru Meditation Error ... Cache error / Cache disabled but cached memory region accessed", EXCCAUSE 0x7, cả hai lõi trong `esp_cpu_wait_for_intr` của task IDLE): thư viện Arduino dựng sẵn khởi động CPU ở 160 MHz (`CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ=160`), rồi `app_main()` của core Arduino (`cores/esp32/main.cpp`) gọi `setCpuFrequencyMhz(F_CPU / 1000000)` với `F_CPU` = 240 MHz của board `esp32dev`. Đã chứng minh: việc đổi xung nhịp lúc chạy này là tác nhân gây lỗi (A/B bên dưới). Cơ chế bên trong QEMU `esp32-picsimlab` của Velxio mới là giả thuyết: đã quan sát loopTask (CPU1) bị treo trong khi ipc0 chạy trên CPU0 (task watchdog báo sau ~13 s); "Cache error" nhiều khả năng là một ngắt mức 5 (có lẽ interrupt watchdog) bị bộ xử lý ngắt của IDF phân loại nhầm khi bit trạng thái TG1 WDT đọc ra 0 (dòng "Core  / panic'ed" trống cho thấy không có lỗi cache thật được chốt). Bản build Velxio không bị vì nó dùng `app_main` riêng và sdkconfig 240 MHz, không đổi xung nhịp. Bằng chứng: cùng mã nguồn, cùng thư viện, chỉ thêm `board_build.f_cpu = 160000000L` thì kịch bản chuyển từ FAIL sang PASS. Không phải do phiên bản IDF (đã thử 2 phiên bản).

`[env:esp32dev_sim]` chỉ khác `esp32dev` ở `f_cpu` (160 MHz); watchdog, PSRAM và guard `GARDEN_LED_PROTOTYPE` giữ nguyên. **Không nạp env này lên board thật**; binary phần cứng vẫn là `esp32dev` (240 MHz), nên binary mô phỏng không trùng byte với binary phần cứng: báo cáo phải ghi rõ env nào được mô phỏng. `pio run` (không `-e`) dựng cả hai env.

### Binary production `esp32dev` (240 MHz): blocker tái lập được (Issue #3, kiểm 2026-12-02, commit 7c95b0a)
- **Kết quả: FAIL (blocker), không phải PASS.** Binary `esp32dev` chạy trong Velxio QEMU boot tới dòng `GARDEN_OS_BOOT state=LOCKED outputs=OFF` và `WDT add=0 subscribed=1`, rồi panic ngay: `Guru Meditation Error: Core / panic'ed (Cache error). Cache disabled but cached memory region accessed`, EXCCAUSE 0x7, cả hai lõi; runner báo `SIM FAIL 01_safe_boot: timeout waiting for serial "LOCKED"` (exit 1). Dòng `ELF file SHA256: afe50d09f` trong panic khớp `.pio/build/esp32dev/firmware.elf`, xác nhận đúng binary này được nạp.
- Lệnh tái lập: `pio run -e esp32dev && SIM_ENV=esp32dev sh simulation/run.sh simulation/scenarios/01_safe_boot.test.yaml` (hoặc `GARDEN_BUILD_DIR=.pio/build/esp32dev node simulation/velxio/run.mjs simulation/scenarios/01_safe_boot.test.yaml`). Log: `simulation/out/01_safe_boot.velxio.serial.log`.
- Hash (sha256): `esp32dev/firmware.factory.bin` 10bc3af0ac41e680baf579cd7632a45fc387e1a31a3f410c669c142ba66f7e94; `esp32dev/firmware.elf` afe50d09f76741c7ed89657a8b274d84aaa51da769f70309c7fd17f2beb11026; `esp32dev_sim/firmware.factory.bin` 1fbe24eab074cdc42b0d31ff992436bf6052300af526e3fe052ab260fd1767f9; `esp32dev_sim/firmware.elf` 41a2af81cd8e02c5c33ec819ae3fb63ddd1f9ee89f3d31e12635431300779666. Môi trường: pioarduino 55.03.39 (Arduino-ESP32 3.3.9, IDF 5.5.4), Velxio image `ghcr.io/davidmonterocrespo24/velxio@sha256:b224e20282c676bf7622c95cc710e6eabe9bc01341c891c87564035bcc060cd8` (tag :master tại thời điểm chạy).
- Khác biệt duy nhất giữa hai env là `board_build.f_cpu` (240 MHz so với 160 MHz); cùng mã nguồn, cờ, thư viện. Cơ chế nội bộ QEMU vẫn là giả thuyết (xem trên).
- **Khoảng trống phủ (coverage gap):** logic firmware chạy ở 240 MHz chưa từng được mô phỏng; mô phỏng `esp32dev_sim` 11/11 PASS là *tương đương nguồn / khác cấu hình xung nhịp*, KHÔNG phải "binary chính xác". Bù bằng: host unit 142 case (logic), kiểm thử bàn thử LED trên board thật (Issue #14, chưa thực hiện) cho binary 240 MHz. Chưa thử emulator khác (Espressif QEMU, PICSimLab); không thay đổi watchdog production để né lỗi.
- **Quyết định thuộc chủ sở hữu:** (a) ghim `esp32dev` về 160 MHz để binary mô phỏng = binary nạp board (đổi hiệu năng/điện năng; cần đo PBKDF2/Wi-Fi), hoặc (b) giữ 240 MHz và chấp nhận khoảng trống trên. Mặc định giữ (b) cho đến khi có quyết định.

## Bảng pin mapping
| Chức năng | Chân ESP32 | Nối tới | Dây (màu trong sơ đồ) |
|---|---|---|---|
| Lệnh Van A | GPIO25 | Relay 1 chân IN | xanh lá |
| Lệnh Van B | GPIO26 | Relay 2 chân IN | xanh dương |
| Nguồn relay (mô phỏng) | 5V (VIN) | Relay 1 VCC, Relay 2 VCC | đỏ |
| Mass chung | GND | Relay 1 GND, Relay 2 GND, âm (K) của 2 LED | đen |
| Nguồn nhánh van (mô phỏng) | 5V | Relay 1 COM, Relay 2 COM | đỏ |
| Tải van A | Relay 1 NO | điện trở 330 Ω (r1) → LED Van A chân A | cam |
| Tải van B | Relay 2 NO | điện trở 330 Ω (r2) → LED Van B chân A | cam |

Nguồn sự thật cho GPIO là `channelGpio()` trong `src/Config.cpp` và `pins[]` trong `src/main.cpp` (GPIO25/26, tích cực mức CAO). Relay trong mô phỏng là module tích cực mức cao; relay thật thường tích cực mức THẤP — **không** dùng nguyên cấu hình này cho phần cứng thật (xem HARDWARE.md).

## Kịch bản
| Tệp | Kiểm tra |
|---|---|
| 01_safe_boot | boot: 2 chân = 0, trạng thái LOCKED, lệnh start bị từ chối |
| 02_duration_limit | từ chối 0/61/không phải số; 5 s bật rồi tự tắt đúng hạn |
| 03_max_duration_60s | phiên 60 s tự đóng (giới hạn cứng) |
| 04_no_concurrent_valves | van B bị BUSY khi A chạy; chỉ một chân HIGH |
| 05_emergency_stop | `stop`, `!` (kể cả giữa dòng) tắt ngay, khóa lại |
| 06_reset_no_replay | `reboot` khi đang tưới: boot lại LOCKED, chân = 0, không chạy lại |
| 07_config_persists_across_reboot | cấu hình NVS (2 khu, revision 5) còn nguyên sau `reboot`, không tạo lại; vẫn boot LOCKED |
| 09_crypto_selftest | mbedTLS PBKDF2 known-answer self-test (3 vectors) passes on the worker task; boot stays LOCKED. The RNG line in the log is an emulator value, not evidence of entropy |
| 10_crypto_does_not_block_stop | PBKDF2 benchmark runs off the loop: STOP answers and closes the valve while it computes |
| 11_provisioning_serial | USB-serial provisioning (Wi-Fi staging, admin account via worker PBKDF2) persists across reboot, is refused while unlocked, rejects bad input; the network task starts (state=connecting). Wi-Fi/HTTP themselves are not simulated |
| 08_fault_lock_persists | `fault` ghi khóa lỗi bền; sau `reboot` `unlock` bị từ chối (SAFETY_FAULT) cho tới khi `clearfault` rồi `unlock` |

Chưa đo độ trễ dừng: runner hiện chỉ kiểm tra mức chân sau khi chờ ~50 ms, không có dấu thời gian chính xác; phép đo thực tế vẫn cần bàn thử thật.

## Hướng dẫn lắp từng dây (người mới)
### A. Bàn thử THẬT (chỉ LED) — hình `docs/wiring/bench_led_wiring.svg`
Ngắt USB trước khi nối. Chỉ dùng LED, không relay/van.
1. Cắm ESP32 lên breadboard (hai hàng chân hai bên rãnh giữa).
2. Một đầu điện trở 330 Ω vào GPIO25; đầu kia ra một hàng trống.
3. Chân **dài** (A, +) của LED A cắm vào hàng đó. 
4. Lặp lại: GPIO26 → 330 Ω → chân dài LED B.
5. Chân **ngắn** (K, −) của cả hai LED nối vào ray GND; ray GND nối chân GND của ESP32.
6. Kiểm tra lại từng dây theo hình, rồi cắm USB truyền dữ liệu. Mở Serial 115200, gõ `unlock` rồi `a 5`.
Xác nhận vị trí chân theo đúng bo của bạn (sơ đồ minh họa).

### B. Mạch ảo có relay — hình `docs/wiring/virtual_lab_wiring.svg`
Chỉ là sơ đồ mô phỏng/tham chiếu; **không lắp relay thật nếu chưa được chủ sở hữu duyệt.** Đối chiếu bảng pin ở trên và `diagram.json`; mỗi hàng bảng là một dây.

## Giới hạn đã biết / blocker
- Trạng thái chạy mô phỏng (Velxio, 2026-12-02): 11/11 PASS trên binary PlatformIO `esp32dev_sim` (xem README, docs/ROADMAP.md). Wokwi đã bị loại bỏ (hết quota gói miễn phí; thay bằng công cụ tự host).
- Mô phỏng chạy gần thời gian thực (kịch bản 03 mất ~63 s). Runner đọc mức chân từ sự kiện `gpio_change`; chân chưa từng đổi được coi là 0.
- `reboot` là reset phần mềm, không thay thế kiểm thử mất điện/brown-out. Mô phỏng NVS là flash ảo, không chứng minh độ bền ghi hay mất điện giữa chừng.
- Phát hiện nhờ mô phỏng: tràn stack của loop task khi tạo cấu hình lần đầu (nay `SET_LOOP_TASK_STACK_SIZE(16 KB)`, còn trống tối thiểu ~10.8 KB trong mô phỏng; lệnh `stack` in giá trị này, phải đo lại trên phần cứng).
- Velxio là dự án bên thứ ba (AGPLv3, giấy phép thương mại riêng cho SaaS/đóng); chỉ dùng cục bộ cho kiểm thử. Ảnh `:master` không ghim phiên bản: ghim digest sau khi ổn định.
- Kịch bản dùng `expect-pin` trên ESP32 (chân 25/26), không đọc trực tiếp LED; LED/relay là kiểm tra trực quan.
