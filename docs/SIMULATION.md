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
- `simulation/velxio/run.mjs`: chạy lại `simulation/scenarios/*.test.yaml` (các bước `wait-serial`, `write-serial`, `delay`, `expect-pin`, `set-pin`, `attach-rtc`), ghi log serial vào `simulation/out/*.velxio.serial.log`.
- `diagram.json` (định dạng sơ đồ cũ) chỉ còn là **tài liệu đi dây tham chiếu**, runner không dùng; bảng pin bên dưới và `docs/wiring/*.svg` là nguồn chính.

### Mô phỏng chính binary PlatformIO (env `esp32dev`, 160 MHz; quyết định Issue #3, 2026-12-02)
Lệnh: `pio run -e esp32dev && node simulation/velxio/run.mjs` hoặc `sh simulation/run.sh`. **Velxio nạp đúng artifact PlatformIO của `esp32dev` (`.pio/build/esp32dev/firmware.factory.bin`), không còn binary riêng cho mô phỏng** (`GARDEN_BUILD_DIR`/`VELXIO_FIRMWARE_B64_FILE` vẫn chọn được binary khác). Env `esp32dev_sim` đã bị xóa.

**[ĐÃ THAY THẾ bởi kết quả 13/13 ở mục STOP vật lý bên dưới; giữ lại làm lịch sử, artifact cũ]** **Kết quả (2026-12-02, commit 32bdda9 + thay đổi chưa commit lúc chạy, ảnh Velxio image ID `b224e202…`):** `pio run -e esp32dev` SUCCESS; mô phỏng **11/11 SIM PASS** trên chính artifact này. SHA-256: `firmware.bin` 70eb443fd4eb0651e4528ce8ed51aee270604d22869800c7bcf164bc4a0288f1; `firmware.factory.bin` 260663d1995b7b1d021933185b06480e54f99a572355caca5b5d5db9c94205de; `firmware.elf` d5caf637b65970aa26739d437a89da553026ffc28cebd453df36e38b356d54d7; ảnh flash 4 MB gửi vào emulator 75ddf174108aa4b4025c1f78059c1e973473a009547adf80eb59615d20b58d07. Toolchain: PlatformIO Core 6.2.0, pioarduino 55.03.39 (Arduino-ESP32 3.3.9, IDF 5.5.4). Chạy trực tiếp `node simulation/velxio/run.mjs` vì container sẵn có publish `0.0.0.0` nên `run.sh` từ chối (BLOCKED).
### #1 — Đăng ký watchdog khi khởi động, 21-12-2026

Trên SDK ghim Arduino-ESP32 3.3.12, ESP-IDF 5.5.5, cấu hình ESP32 bật TWDT, panic sau 5 giây và kiểm tra IDLE0, không kiểm tra IDLE1, FreeRTOS không SMP. [app_startup.c](https://github.com/espressif/esp-idf/blob/v5.5.5/components/freertos/app_startup.c#L192-L207) khởi tạo trước setup. [task_wdt.c](https://github.com/espressif/esp-idf/blob/v5.5.5/components/esp_system/task_wdt/task_wdt.c#L273-L316) thêm handle IDLE0 rồi đăng ký idle_hook_cb. Trong khi đó [Arduino](https://github.com/espressif/arduino-esp32/blob/3.3.12/cores/esp32/main.cpp#L59-L85) chỉ reset trong vòng lặp sau setup và khi bật loopTaskWDTEnabled. [enableLoopWDT](https://github.com/espressif/arduino-esp32/blob/3.3.12/cores/esp32/esp32-hal-misc.c#L126-L153) bật cấp tự động, nên dự án dùng API IDF trực tiếp để chỉ cấp qua SafetySupervisor.

Bản cũ gọi init lần hai (259), sau đó [reconfigure](https://github.com/espressif/esp-idf/blob/v5.5.5/components/esp_system/task_wdt/task_wdt.c#L557-L601) đổi mặt nạ 1 → 0 dưới spinlock, gỡ hook và xóa IDLE0. [Callback](https://github.com/espressif/esp-idf/blob/v5.5.5/components/esp_system/task_wdt/task_wdt.c#L457-L465) đã vào trên CPU0 có thể chờ khóa, sau đó [reset dòng 707](https://github.com/espressif/esp-idf/blob/v5.5.5/components/esp_system/task_wdt/task_wdt.c#L696-L717) không tìm thấy handle. Việc bỏ theo dõi IDLE0 xảy ra ngay cả khi không in lỗi.

Đối chiếu bằng `xtensa-esp32-elf-objdump -d firmware.elf | grep -B4 'call.*<esp_task_wdt_reset>'`. ELF tích hợp cục bộ SHA-256 `bfd9fb565f6916ff130035e6f6ff3423db9746d8176e8397aaf835214d3533d7` chỉ có ba lệnh gọi trực tiếp. Trong cửa sổ giữa init và dòng báo đăng ký, setup chưa trả về (loại loopTask tại 0x400e70fd), safety.begin chưa chạy (loại TaskWatchdog::feed tại 0x400e102f). Còn IDLE0 qua idle_hook_cb tại 0x400eb497. Đã kiểm tra lại trên bản chẩn đoán riêng của 057d38e. Lấy task_wdt.c.obj từ libesp_system.a, dùng objcopy để tạo bí danh real_task_reset cho .text.esp_task_wdt_reset và đánh dấu symbol gốc weak. Hàm thay thế gọi bản gốc rồi chỉ in khi lỗi. ELF chẩn đoán `a3947384363b99716f01048ffce5fab0d0ceda513460cbd41b69423dac967d42` ghi `TRACE task=IDLE0 core=0 caller=0x400d37ce rc=261`. Lệnh call8 ở 0x400d37cb trong idle_hook_cb trả về đúng địa chỉ đó. Không đưa mã đo vào firmware. Mẫu cũ có lỗi ở 36/37 lần boot, không có WDT_FEED_FAIL. Không quy reset TG0WDT_SYS_RESET ở ca 11 cũ cho callback này khi thiếu PC và danh sách task quá hạn. Ca 10 cũ dưới tải đã tắt GPIO25 trước khi hết 180 giây chờ chuỗi kết quả crypto, không ghi nhận reset.

Bản mới giữ nguyên TWDT của SDK, kiểm tra cấu hình lúc biên dịch, xác nhận IDLE0 rồi chỉ thêm loopTask nếu thiếu và đọc lại trạng thái. Mã 0 trong `WDT idle0=0 loop=0 armed=1` là ESP_OK. Ca 01 chờ dòng này. Kiểm thử host giả lập thiếu handle, mất đăng ký, SDK chưa khởi tạo, hết bộ nhớ, add thành công nhưng không có đăng ký, và đăng ký lặp. Khi thiếu bảo vệ, SafetySupervisor giữ khóa. Crypto chia CPU0 với IDLE0 ở tskIDLE_PRIORITY (time slicing bật). Cần đo lại độ trễ đăng nhập trên board, nhất là giới hạn 3000 ms của IsolatedHasher. Không thay đổi thời hạn, GPIO hay đường cấp watchdog.


**Kiểm chứng trên nhánh #1 từ b17907f** với Velxio b224e20282c6 và ảnh flash 4 MiB SHA-256 `61d95627ffd84bd96ea3d568b9c216811ffa5441e3f25c1f6e2531dd5d289fee`. Chạy `sh simulation/run.sh` ở 160 MHz, 15/15 PASS, 22/22 lần boot có cả hai đăng ký, không có task not found, WDT_FEED_FAIL hoặc panic. Ca 10 mất 90,3 s, ca 11 mất 49,8 s. Nhánh master có 15 ca. Lịch sử tích hợp và ca 16 giữ riêng.

Chạy riêng `sh simulation/run.sh simulation/scenarios/10*.yaml` PASS 68,3 s. Hai lượt khác dùng cùng runner (chỉ đổi đường dẫn báo cáo), ghim Docker vào CPU 6,7, giữ mặc định 180 s/bước và 300 s/ca. Không thêm tải mất 92,7 s, thêm hai tiến trình mỗi tiến trình bận 87 ms rồi nghỉ 13 ms mỗi chu kỳ mất 121,2 s. Mức bận CPU 6/7 theo /proc/stat lần lượt 57,0/58,3% và 98,5/98,6%. Cả hai có OK stopped, GPIO25 LOW sau lệnh STOP 9 và 21 ms theo runner, rồi kết quả 20000 vòng OK. Máy có tác vụ khác. Mỗi điều kiện một mẫu, không suy ra độ trễ trên board hoặc độ ổn định lâu dài.

**Đối chứng âm FAIL** khi chỉ giữ đăng ký IDLE0 mà vẫn để crypto ưu tiên 1 trên CPU0 (ảnh `fbf6cb769b34ee05a86aeba10d5af6d5760e94034de65f240ed9168220645370`, CPU 2,3). Ca 10 đã trả OK stopped, sau đó TWDT báo IDLE0 quá hạn, CPU0 chạy crypto, CPU1 chạy loopTask. Backtrace ELF a3a570b60 đi qua mbedtls_sha256_update, pkcs5_pbkdf2_hmac và benchJob, rồi SW_CPU_RESET và runner hết thời gian đợi kết quả. Vì vậy cần cả thay đổi ưu tiên worker. Không dùng bản này để đo hiệu năng.

### STOP vật lý GPIO34 trong mô phỏng (Issue #1, 2026-12-02)
**Đây là kết quả MÔ PHỎNG, không phải đo phần cứng.** Firmware nay đọc GPIO34 (STOP vật lý, chỉ bàn thử LED; không có phần cứng thật nào được đo). Runner lái chân GPIO34 của ESP32 ảo: mặc định HIGH (contact NC đóng tới 3V3, lành), bước `set-pin` (name 34, value 0|1) mở/đóng contact giữa kịch bản; `set-pin` đứng đầu kịch bản đặt trạng thái lúc boot (kịch bản 13 bắt đầu với contact MỞ). Trong `diagram.json` contact là công tắc trượt `sw_stop` (3V3 → GPIO34, mặc định đóng) + điện trở kéo xuống 10 kΩ `r_stop` (GPIO34 → GND); `diagram.json` vẫn chỉ là tài liệu tham chiếu, runner không đọc nó. Chân LOW/để hở = STOP (fail-closed). Khoảng trống: chưa mô phỏng được tiếp xúc nhảy/nhiễu, chân thả nổi thật sự (runner luôn lái mức 0 hoặc 1), hay đứt dây thật.
**Thứ tự boot (giới hạn, nói đúng những gì đã xác lập):** API Velxio không có thông điệp đặt mức chân TRƯỚC khi CPU chạy (`esp32_gpio_in` chỉ có tác dụng khi worker đang chạy). Kênh duy nhất trước boot là `bus_map.pulls` trong `start_esp32`: runner khai báo contact thành pull cùng mức (lành = up, mở = down), worker áp nó trước khi báo `booted`, rồi runner còn bơm cùng mức bằng `esp32_gpio_in`. Đã xác lập: các kịch bản cũ (HIGH mặc định) 11/11 PASS, và log chân cho thấy firmware chạm GPIO25/26 lần đầu sau ~2,3 s kể từ lúc start. KHÔNG xác lập: thứ tự cứng giữa áp mức và mẫu GPIO34 đầu tiên của firmware, nên không khẳng định tính tất định theo nghĩa đó. Vì vậy kịch bản 13 chỉ khẳng định KẾT QUẢ sau dòng boot (`unlock` = `STOP_ACTIVE`, `stop=1 latched=1`, chân = 0), điều vẫn đúng dù mẫu đầu tiên đến sớm hay muộn vì chân luôn được giữ LOW và STOP chốt lại; không khẳng định "mẫu đầu tiên đã LOW".
- `16_clearfault_rearm` kiểm tra cả hai chân LOW sau nhả STOP, `clearfault`, `unlock`, `a 5`. Thử thêm lỗi đồng thời và reboot. Chỉ lệnh mới sau `rearm` và `unlock` mới bật LED.
- `12_physical_stop`: rearm, unlock, `a 30` (GPIO25 = 1), mở contact → GPIO25/26 = 0, `unlock` = `STOP_ACTIVE`, đóng lại → `unlock` vẫn `STOP_ACTIVE` (không tự chạy lại), `rearm` → `OK rearmed`, `unlock` OK, chân vẫn 0.
- `13_stop_held_at_boot`: boot với contact mở → `unlock` = `STOP_ACTIVE`, `status` có `stop=1 latched=1`, chân 25/26 = 0; thả contact → `rearm` → `unlock` OK.
**[ĐÃ THAY THẾ bởi "Kết quả hiện hành" bên dưới (artifact mới sau bản sửa C1); giữ lại làm lịch sử, artifact cũ]** **Kết quả (2026-12-02, commit ac8fcd1 + thay đổi chưa commit lúc chạy, container riêng `velxio-issue1` cổng 3081, ảnh ghim digest `b224e202…`):** `pio run -e esp32dev` SUCCESS; **13/13 SIM PASS** (11 kịch bản cũ không đổi). SHA-256 ảnh flash 4 MB gửi vào emulator (artifact `esp32dev`): `81e75495daa0183337f3a12be433295af6f036ad77df09f164c596e61f3f8ebd`; `firmware.factory.bin` 72218b7609ba3102f264be10c2f3561ba51ed2ea69d59306db0826984bbc1d36; `firmware.bin` 11050fa451b1f097657650aac257179b7112f1b5ee703ea4a50ca69cf550b22d; `firmware.elf` 20861ab7051f80fe94e6a691fc6b594983f2f24f70d6af55c12b32b56628783a. Dòng chẩn đoán WDT trong log boot: `WDT init=259 reconf=0 add=0 subscribed=1 armed=1` (kèm `task_wdt: esp_task_wdt_init: TWDT already initialized` và `esp_task_wdt_reset: task not found` như đã ghi ở trên). Watchdog không bị nới (5 s, panic).
**Lưu ý thời gian (lịch sử, artifact cũ `81e75495…`):** kịch bản 10 chờ `CRYPTO_BENCH iterations=20000`, mất ~67–69 s trên emulator (máy chủ đang tải) nên đã vượt giới hạn cũ 60 s/bước (lần chạy đầu: FAIL do timeout, firmware không lỗi). Mặc định mới là **180 s/bước** (`simulation/velxio/lib.mjs`, `run.mjs`; `STEP_TIMEOUT_MS` vẫn ghi đè được). Chạy `sh simulation/run.sh` KHÔNG ghi đè (container `velxio-issue1`): 13/13 SIM PASS, kịch bản 10 mất 71,6 s; cùng SHA-256 ảnh flash `81e75495daa0183337f3a12be433295af6f036ad77df09f164c596e61f3f8ebd`.
**Kết quả hiện hành (2026-12-03, #23 nâng ESP-IDF 5.5.5 (pioarduino 55.03.312-1), commit ba43ba0 + thay đổi chưa commit lúc chạy):** `sh simulation/run.sh` (container `velxio-issue1` cổng 3081, ảnh ghim digest `b224e202…`): `pio run -e esp32dev` SUCCESS, **15/15 SIM PASS**, ảnh flash 4 MB SHA-256 `965b27fadd69c9a4617e6e36057344e82ca739142370abcb6b621256a081ddaf`. Bước `attach-rtc: ds3231` (đặt đầu kịch bản) gắn DS3231 giả lập vào I2C 0x68; giờ ban đầu là giờ máy chủ nên kịch bản phải tự đặt giờ. Các kịch bản khác không có RTC nên gõ `bench on` trước khi bật LED. Không mô phỏng được: bus I2C kẹt, pin RTC hết, lịch tưới tới giờ chạy.

**[ĐÃ THAY THẾ bởi kết quả ở trên; giữ làm lịch sử]** **Kết quả (2026-12-03, bản sửa #18–#22, commit ef6d321 + thay đổi chưa commit lúc chạy):** `sh simulation/run.sh` (container `velxio-issue1` cổng 3081, ảnh ghim digest `b224e202…`): `pio run -e esp32dev` SUCCESS, **13/13 SIM PASS**, ảnh flash 4 MB SHA-256 `c1c3d6084a27c3b99aa2c97fe97b7b8d3a0a04aa1278238b3b9b7b249d23e64d`. Không mô phỏng được lỗi đọc NVS, mất bộ đếm ID, lịch tưới, HTTP và việc gửi job crypto từ hai lõi: các phần đó chỉ kiểm bằng host test.

**[ĐÃ THAY THẾ bởi kết quả ở trên; giữ làm lịch sử]** **Kết quả (2026-12-03, bản sửa #16/#17, commit fc9acce + thay đổi chưa commit):** `sh simulation/run.sh` (container `velxio-issue1` cổng 3081, ảnh ghim digest `b224e202…`): `pio run -e esp32dev` SUCCESS, **13/13 SIM PASS**, ảnh flash 4 MB SHA-256 `89fd74ef6cd7ac9f56c1a71228300ce32e051373b37f27976941d96e2580a7d9`. Mô phỏng KHÔNG kiểm được STOP khi còn task chờ trong hàng đợi (serial từ chối lệnh tưới thứ hai bằng `BUSY`, HTTP không mô phỏng): #16 chỉ được kiểm bằng host test.

**[ĐÃ THAY THẾ bởi kết quả 2026-12-03 ở trên; giữ làm lịch sử]** **Kết quả (2026-12-02, sau bản sửa C1 "STOP trước mọi route API/lệnh serial", commit 269eeae + thay đổi chưa commit lúc chạy chỉ gồm tài liệu và kịch bản 13, container riêng `velxio-issue1` cổng 3081, ảnh ghim digest `b224e202…`, chạy `sh simulation/run.sh` không ghi đè thời gian):** `pio run -e esp32dev` SUCCESS; **13/13 SIM PASS**. Kịch bản 13 nay chờ đúng `stop=1 latched=1` (log: `LOCKED zone=- remaining_ms=0 stop=1 latched=1`). SHA-256 ảnh flash 4 MB gửi vào emulator (artifact `esp32dev`): `25a6bfe83ef3ce504136d637e715a77b3575fe265b1bcb1c1028fbeb6d9c9d9c`; `firmware.factory.bin` 8eeb963371719b0068acf45b5ba688f42fb2eedd89c0b30dfd0816acbf31e1e4; `firmware.bin` f9ec78873eb948dccc3d8a589fb02540fc6bf648b333584cf24d65081483b33b; `firmware.elf` a3268615a0363cae04636b7003ad8dbf74dac1a2ed745c6f926fdd0178de3dbf. Dòng WDT trong log boot (cả 17 lần boot): `WDT init=259 reconf=0 add=0 subscribed=1 armed=1`. Kịch bản 10 mất 69,9 s (mặc định 180 s/bước). Watchdog không bị nới (5 s, panic).

**Nguyên nhân panic ở 240 MHz** ("Guru Meditation Error ... Cache error / Cache disabled but cached memory region accessed", EXCCAUSE 0x7, cả hai lõi): thư viện Arduino dựng sẵn khởi động CPU ở 160 MHz, rồi `app_main()` của core Arduino gọi `setCpuFrequencyMhz(F_CPU / 1000000)` với `F_CPU` = 240 MHz của board `esp32dev`. Việc đổi xung nhịp lúc chạy là tác nhân gây lỗi (A/B: cùng mã nguồn, chỉ thêm `board_build.f_cpu = 160000000L` thì FAIL → PASS; không phải do phiên bản IDF). Cơ chế bên trong QEMU `esp32-picsimlab` vẫn là giả thuyết.

**Còn lại:** 160 MHz là mục tiêu phát triển/bàn thử LED, **chưa được chấp nhận cho thực địa**: cần số đo trên bàn thử LED do chủ sở hữu duyệt (PBKDF2, Wi-Fi, thời gian, STOP) tại Issue #14. Profile chẩn đoán `[env:esp32dev_240_diag]` (240 MHz) giữ lại để tái lập blocker; **không nạp lên board**.

### Profile chẩn đoán `esp32dev_240_diag` (240 MHz, cũ là binary production): blocker tái lập được (Issue #3, kiểm 2026-12-02, commit 7c95b0a)
- **Kết quả: FAIL (blocker), không phải PASS.** Binary `esp32dev` chạy trong Velxio QEMU boot tới dòng `GARDEN_OS_BOOT state=LOCKED outputs=OFF` và `WDT add=0 subscribed=1`, rồi panic ngay: `Guru Meditation Error: Core / panic'ed (Cache error). Cache disabled but cached memory region accessed`, EXCCAUSE 0x7, cả hai lõi; runner báo `SIM FAIL 01_safe_boot: timeout waiting for serial "LOCKED"` (exit 1). Dòng `ELF file SHA256: afe50d09f` trong panic khớp `.pio/build/esp32dev/firmware.elf`, xác nhận đúng binary này được nạp.
- Lệnh tái lập: `pio run -e esp32dev_240_diag && SIM_ENV=esp32dev_240_diag sh simulation/run.sh simulation/scenarios/01_safe_boot.test.yaml` (hoặc `GARDEN_BUILD_DIR=.pio/build/esp32dev_240_diag node simulation/velxio/run.mjs simulation/scenarios/01_safe_boot.test.yaml`). Log: `simulation/out/01_safe_boot.velxio.serial.log`.
- Hash (sha256): `esp32dev/firmware.factory.bin` 10bc3af0ac41e680baf579cd7632a45fc387e1a31a3f410c669c142ba66f7e94; `esp32dev/firmware.elf` afe50d09f76741c7ed89657a8b274d84aaa51da769f70309c7fd17f2beb11026; `esp32dev_sim/firmware.factory.bin` 1fbe24eab074cdc42b0d31ff992436bf6052300af526e3fe052ab260fd1767f9; `esp32dev_sim/firmware.elf` 41a2af81cd8e02c5c33ec819ae3fb63ddd1f9ee89f3d31e12635431300779666. Môi trường: pioarduino 55.03.39 (Arduino-ESP32 3.3.9, IDF 5.5.4), Velxio image `ghcr.io/davidmonterocrespo24/velxio@sha256:b224e20282c676bf7622c95cc710e6eabe9bc01341c891c87564035bcc060cd8` (tag :master tại thời điểm chạy).
- Khác biệt duy nhất giữa hai env là `board_build.f_cpu` (240 MHz so với 160 MHz); cùng mã nguồn, cờ, thư viện. Cơ chế nội bộ QEMU vẫn là giả thuyết (xem trên).
- Hash/khoảng trống ở trên là của lần kiểm cũ (binary 240 MHz tên `esp32dev` lúc đó); bây giờ binary nạp board và binary mô phỏng là một (160 MHz).

## Runner Velxio: bất biến, báo cáo, cổng CI (Issue #4)
**Kết quả có 3 trạng thái:** PASS (exit 0), FAIL (exit 1: chạy được nhưng sai, emulator rớt/crash, vi phạm bất biến, quá thời gian), **BLOCKED** (exit 2: không chạy được, ví dụ thiếu Docker/Node/pio, không kết nối được emulator, thiếu firmware; *không chứng minh gì*, không phải PASS).

**Bất biến kiểm tra liên tục (mỗi sự kiện, không chỉ ở bước `expect-pin`):** (1) loại trừ lẫn nhau GPIO25/26, (2) cạnh lên không có lệnh serial nào trong 5 s trước đó = xung bất thường, (3) chân chưa quan sát = UNKNOWN, (4) emulator ngắt kết nối / báo `crash` / báo `error` giữa chừng = FAIL, (5) độ trễ dừng ≤ 1500 ms, (6) giới hạn thời gian kết nối (10 s), từng bước (60 s) và cả kịch bản (300 s); SIGINT/SIGTERM dừng emulator sạch. Mọi chuyển trạng thái chân được ghi kèm ms trong `simulation/out/<kịch bản>.velxio.serial.log`.

**Báo cáo:** `simulation/out/report.json` và `report.txt` (trạng thái từng kịch bản, lý do, commit + cây bẩn hay không, sha256 ảnh flash 4 MB và `firmware.factory.bin`, image ID của container, phiên bản Node, độ dài xung, độ trễ dừng, sha256 từng log). Không chứa biến môi trường, token hay bí mật.

**Tự kiểm tra runner (không cần Docker):** `node --test simulation/test/runner.test.mjs` (16 test với emulator giả, gồm test âm: chân UNKNOWN, rớt kết nối, crash, hai van cùng HIGH, xung bất thường, dừng chậm, timeout, không kết nối được = BLOCKED). Đã thử đột biến: bỏ kiểm UNKNOWN / bỏ phát hiện ngắt kết nối / bỏ kiểm bất biến thì test tương ứng FAIL.

**Container:** `simulation/run.sh` ghim ảnh theo digest, chỉ gán cổng `127.0.0.1:3080` (không mở ra LAN), dùng named volume (`velxio-data`, `-arduino15`, `-arduino`, `-ccache`, `-build`) để cache lõi/biên dịch sống qua việc tạo lại container, kiểm tra Node >= 22, pio, Docker. Container cũ sai ảnh/cổng bị từ chối với BLOCKED; `VELXIO_RECREATE=1` mới thay thế (volume ẩn danh cũ được giữ nguyên, không xóa). Biến: `VELXIO_CONTAINER`, `VELXIO_PORT`, `VELXIO_IMAGE`, `SIM_ENV`. Chạy lại offline: sau lần đầu (ảnh Docker + gói PlatformIO đã cache) không cần Internet; chưa được kiểm chứng khi ngắt mạng thật. Không dùng dịch vụ mô phỏng có quota (đã bỏ Wokwi).

**Windows:** dùng WSL2 (Ubuntu) với Docker Desktop bật tích hợp WSL; trong WSL cài `pipx install platformio`, Node 22 (nvm), rồi `sh simulation/run.sh` từ thư mục repo. Cổng 3080 chỉ ở loopback; trình duyệt Windows thường vẫn truy cập được `http://127.0.0.1:3080` qua chuyển tiếp localhost của WSL2 (chưa kiểm chứng trên Windows trong phiên này).

**CI (`.github/workflows/ci.yml`):** mỗi push/PR chạy host test + tự kiểm tra runner và build `esp32dev` (kèm sha256 `firmware.bin` và `firmware.factory.bin`). Mô phỏng chỉ chạy khi kích hoạt tay (`workflow_dispatch`, `simulation=true`); BLOCKED làm job fail (không bao giờ xanh), `summary` ghi "NOT RUN" cho mô phỏng và "NOT PERFORMED" cho bàn thử/thủy lực. Workflow chưa được chạy trên GitHub trong phiên này (chỉ kiểm cú pháp YAML cục bộ); cần xác nhận ở lần push đầu.

**Việc của chủ sở hữu:** token Wokwi từng lộ (theo Issue #4) phải được thu hồi/xoay ở tài khoản Wokwi nếu chưa làm. Kiểm tra lịch sử git cục bộ (`git log --all -p`) không thấy chuỗi dạng token `wok_...`, nhưng không kiểm được nơi khác (chat, log CI cũ).

## Velxio MCP và chỉnh sửa mạch tương tác (Issue #11)
**Phạm vi:** công cụ hỗ trợ dựng/xuất mạch cho agent. Không phải kiểm thử firmware, không xác nhận điện, không thêm vùng vật lý hay kích hoạt phần cứng. Kiểm thử firmware vẫn là `simulation/velxio/run.mjs` (WebSocket). Kiểm tra ngày 2026-12-02 trên ảnh ghim digest `b224e202…` (Velxio MCP server 1.30.0).

### Cách chạy (localhost, không token/quota)
MCP của ảnh này **chỉ dùng được qua stdio**: docstring nói có SSE ở `/mcp` nhưng `main.py` không gắn route đó (`/mcp/sse` trả về trang SPA). Server được khởi chạy trong container:
```
docker exec -i -w /app velxio python -c "from app.mcp.server import mcp; mcp.run('stdio')"
```
Cấu hình agent (mẫu; **chưa thử với agent nào thật**: chỉ lệnh stdio ở trên được kiểm bằng client trong `simulation/mcp/client.mjs`). Không tự sửa cấu hình toàn cục; chủ sở hữu tự thêm:
- Claude Code: `claude mcp add velxio -- docker exec -i -w /app velxio python -c "from app.mcp.server import mcp; mcp.run('stdio')"`
- Codex (`~/.codex/config.toml`): `[mcp_servers.velxio]` với `command = "docker"`, `args = ["exec","-i","-w","/app","velxio","python","-c","from app.mcp.server import mcp; mcp.run('stdio')"]`
- Cursor (`.cursor/mcp.json`): `{"mcpServers":{"velxio":{"command":"docker","args":[…như trên…]}}}`

Container `velxio` phải đang chạy (`sh simulation/run.sh` tạo nó, ghim digest, cổng 127.0.0.1). Lưu ý: container dùng khi kiểm tra này là container có sẵn, publish `0.0.0.0:3080` (cùng image ID với digest ghim nhưng KHÔNG phải loopback); `run.sh` sẽ từ chối nó, cần `VELXIO_RECREATE=1` hoặc cổng khác.

### Tái lập
```
node simulation/mcp/run.mjs            # import -> update_circuit -> export_vlx/export_wokwi_json -> compile probe (exit 0 / 1 / 2 BLOCKED)
node --test simulation/test/mcp-circuit.test.mjs   # ánh xạ diagram.json, không cần Docker (chạy trong CI)
```
Đầu ra: `simulation/out/mcp/{transcript.json,summary.json,garden.vlx,export.wokwi.json}`. Mở `garden.vlx` trong editor (`http://127.0.0.1:3080/editor` → Open project). Ảnh thật: `docs/wiring/velxio_editor_mcp_import.png` (ESP32 DevKit V1, 2 relay, 2 điện trở, 2 LED đã hiển thị, dây đã nối; bố cục do giữ nguyên tọa độ `diagram.json` nên chồng chéo; chưa kiểm từng dây bằng tay).

### MCP làm được / không làm được (đã quan sát)
| Công cụ | Kết quả |
|---|---|
| `import_wokwi_json` | Chạy, nhưng **nhận sai board**: `board-esp32-devkit-c-v4` không có trong bảng ánh xạ nên rơi về `arduino:avr:uno` (lỗi upstream, ghi ở `summary.json`) |
| `update_circuit` / `create_circuit` | Chạy; script dùng để sửa board, linh kiện và dây (kết quả khớp `mapDiagram`) |
| `export_vlx` / `import_vlx` | Chạy; vòng xuất→nhập giữ nguyên dây, mang theo 34 tệp nguồn thật; **chỉ nhận board đã đổi thành `wokwi-esp32-devkit-v1`** |
| `export_wokwi_json` | Chạy |
| `compile_project` / `run_project` | AVR thử nghiệm biên dịch được; **ESP32 không được**: `Platform 'esp32:esp32' not found` (arduino-cli của MCP không có core ESP32; route backend `/api/compile/start` dùng bộ ESP-IDF đóng gói sẵn nên `compile.mjs` vẫn chạy). `run_project` chỉ biên dịch, không chạy |
| chạy firmware, đọc serial/chân, assert | **Không có công cụ MCP nào** (9 công cụ: compile_project, run_project, import/export_wokwi_json, import/export_vlx, create/update_circuit, generate_code_files). Dùng `run.mjs` |

### Ánh xạ `diagram.json` → Velxio (`simulation/mcp/circuit.mjs`)
`diagram.json` giữ nguyên là nguồn đi dây tham chiếu; bảng pin và SVG phía trên không đổi. Bản dựng cho Velxio là **vật thay thế để mô phỏng**, không phải sơ đồ đi dây tham chiếu cho phần cứng, chưa được kiểm chứng điện:
- `board-esp32-devkit-c-v4` → `wokwi-esp32-devkit-v1` (bố cục chân khác; GPIO25/26 có ở cả hai); `5V` → `VIN`.
- `wokwi-relay-module` → relay SPDT trần `relay` của Velxio (chân COIL+/COIL−/COM/NO/NC), `coil_voltage=3.3`, `coil_resistance=1000` (cuộn 5 V mặc định kéo ở 75 % = 3,75 V nên chân GPIO 3,3 V không bao giờ đóng được). IN→COIL+, GND→COIL−; dây VCC của module không có chân tương ứng nên **bị bỏ và được liệt kê**. Đây không phải module relay thật.
- `wokwi-logic-analyzer` (và 3 dây) bị bỏ, được liệt kê: không có trong catalog, runner đã đọc `gpio_change`.
- Catalog có `pushbutton`, `ds1307`, `ds3231` (`diagram.json` có DS3231; nút chưa thêm). Không bỏ im lặng bất cứ thứ gì: test kiểm mọi dây hoặc được ánh xạ hoặc được liệt kê.

### Phương án không dùng MCP (fallback)
`sh simulation/run.sh` (build + chạy kịch bản), `node simulation/velxio/compile.mjs` (biên dịch bằng toolchain Velxio), và nhập tay `garden.vlx` hoặc dựng mạch trong editor. Chưa dùng Playwright để chạy kịch bản mạch; chưa chạy firmware trong editor đã nhập (ngoài phạm vi: kiểm thử firmware thuộc `run.mjs`).

## Bảng pin mapping
| Chức năng | Chân ESP32 | Nối tới | Dây (màu trong sơ đồ) |
|---|---|---|---|
| Lệnh Van A | GPIO25 | Relay 1 chân IN | xanh lá |
| Lệnh Van B | GPIO26 | Relay 2 chân IN | xanh dương |
| Nguồn relay (mô phỏng) | 5V (VIN) | Relay 1 VCC, Relay 2 VCC | đỏ |
| STOP vật lý (mô phỏng) | GPIO34 (chỉ vào, không pull nội) | công tắc `sw_stop` từ 3V3 (contact NC, mặc định đóng = HIGH) + điện trở 10 kΩ `r_stop` xuống GND | vàng |
| RTC DS3231 | GPIO21 (SDA), GPIO22 (SCL), 3V3, GND | module DS3231 (`rtc`) | trắng/vàng |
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
| 11_provisioning_serial | USB-serial provisioning (Wi-Fi staging, operator-only reboot keeps LAN off, then admin via worker PBKDF2) persists across reboot, is refused while unlocked, rejects bad input; the network task starts (state=connecting). Wi-Fi/HTTP themselves are not simulated |
| 08_fault_lock_persists | `fault` ghi khóa lỗi bền; sau `reboot` `unlock` bị từ chối (SAFETY_FAULT) cho tới khi `clearfault` rồi `unlock` |
| 12_physical_stop | mở contact GPIO34 khi đang tưới: chân 25/26 = 0, `unlock` = STOP_ACTIVE, đóng lại vẫn STOP_ACTIVE, `rearm` rồi `unlock` OK, không tự chạy lại |
| 13_stop_held_at_boot | boot với GPIO34 LOW (contact mở/đứt dây): fail-closed, `unlock` = STOP_ACTIVE, `stop=1 latched=1`, chân 25/26 = 0 |
| 14_no_rtc_refused | không có RTC: `a 5` = CLOCK_INVALID; `bench on` cho bật tay; sau `reboot` lại bị từ chối |
| 15_rtc_time_and_daily_limit | có RTC: đặt giờ, 9 lượt A và 1 lượt B × 60 s, reboot giữa lượt B. A bị chặn, chỉnh lùi một ngày vẫn chặn B, đặt giờ tiến sang ngày mới vẫn chặn B |

Độ trễ dừng: runner ghi từ lúc gửi `stop`/`!` tới lúc GPIO xuống LOW (thời gian của đồng hồ emulator + WebSocket, ~7–9 ms trong lần chạy 2026-12-02) vào `report.json`; giới hạn kiểm tra 1500 ms (`MAX_STOP_LATENCY_MS`). Đây là số mô phỏng, KHÔNG phải độ trễ lệnh→GPIO→relay thật (cần bàn thử, Issue #1/#14).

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

### C. Bàn thử cho board DevKitC V4 của chủ dự án
Breadboard từng lỗ, mạch Velxio tương ứng và danh sách lỗi đấu dây mô phỏng bắt được: `docs/BENCH_WIRING.md`.

## Giới hạn đã biết / blocker
- Trạng thái chạy mô phỏng (Velxio, 2026-12-02): 13/13 PASS (gồm STOP vật lý 12, 13; mô phỏng, không phải đo phần cứng) trên binary PlatformIO `esp32dev` (160 MHz, cùng artifact với board) (xem README, docs/ROADMAP.md). Wokwi đã bị loại bỏ (hết quota gói miễn phí; thay bằng công cụ tự host).
- Mô phỏng chạy gần thời gian thực (kịch bản 03 mất ~63 s). Runner theo dõi mọi sự kiện `gpio_change` kèm dấu thời gian; chân chưa từng được quan sát là **UNKNOWN** (không còn coi là 0): `expect-pin` trên chân UNKNOWN báo FAIL sau tối đa 1,5 s chờ.
- `reboot` là reset phần mềm, không thay thế kiểm thử mất điện/brown-out. Mô phỏng NVS là flash ảo, không chứng minh độ bền ghi hay mất điện giữa chừng.
- Phát hiện nhờ mô phỏng: tràn stack của loop task khi tạo cấu hình lần đầu (nay `SET_LOOP_TASK_STACK_SIZE(16 KB)`, còn trống tối thiểu ~10.8 KB trong mô phỏng; lệnh `stack` in giá trị này, phải đo lại trên phần cứng).
- Velxio là dự án bên thứ ba (AGPLv3, giấy phép thương mại riêng cho SaaS/đóng); chỉ dùng cục bộ cho kiểm thử. Ảnh được **ghim theo digest** trong `simulation/run.sh` (cập nhật có chủ đích, chạy lại toàn bộ kịch bản rồi ghi digest mới ở đây).
- Kịch bản dùng `expect-pin` trên ESP32 (chân 25/26), không đọc trực tiếp LED; LED/relay là kiểm tra trực quan.

Trong kịch bản STOP, đặt `forbid-rises: on` ngay trước thao tác nhấn STOP hoặc gửi lệnh dừng. Kể từ đó mỗi sự kiện GPIO25/26 chuyển sang HIGH làm kịch bản thất bại, kể cả khi đã trở về LOW trước bước kiểm tra tiếp theo. Chỉ dùng `forbid-rises: off` khi kịch bản sắp yêu cầu một lần chạy hợp lệ mới. Kịch bản 05, 10, 12 kiểm đường serial, STOP khi đang hash và tiếp điểm GPIO34.
