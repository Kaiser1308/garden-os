# Garden OS v0.1.0-alpha — Sprint 01 (M0–M1)

Firmware thử nghiệm LED trên ESP32-WROOM DevKit. Chưa dùng cho van thật hoặc vận hành tưới không giám sát. Không có Wi-Fi, RTC, CRUD, hàng đợi, lưu bền vững hay giới hạn ngày trong sprint này.

## 1. Đấu LED
- GPIO25 → điện trở 330 Ω → anode LED A; cathode → GND.
- GPIO26 → điện trở 330 Ω → anode LED B; cathode → GND.
- Có thể thêm điện trở kéo xuống 10 kΩ từ mỗi GPIO về GND để giữ mức thấp khi reset. Đối chiếu tên chân trên board thực tế. Chỉ cấp nguồn board qua USB từ máy tính; không nối nguồn 12V, relay hoặc máy bơm.
- GPIO HIGH = LED sáng (giả lập yêu cầu mở van); LOW = LED tắt. Đây KHÔNG phải logic chung cho mọi relay.

## 2. Nạp firmware
Cài VS Code + PlatformIO IDE. Mở thư mục chứa platformio.ini. Kết nối cáp USB có truyền dữ liệu. Build, Upload, Serial Monitor (115200 baud, gửi LF hoặc CRLF). Hoặc dùng terminal PlatformIO:

```sh
pio run
pio run -t upload
pio device monitor -b 115200 --echo
```

Board `esp32dev` là giả định cho DevKit ESP32 cổ điển, không phải S3. Nếu cần, chọn board đúng trong platformio.ini. Toolchain không ghim phiên bản trong prototype này; nên ghim sau khi build thành công trên máy thật.

## 3. Lệnh Serial
| Lệnh | Hành vi |
|---|---|
| status | Xem LOCKED/IDLE/RUNNING, khu vực, thời gian còn lại |
| rearm | Sau khởi động hoặc STOP, nhả STOP và kiểm tra cả hai đầu ra đã tắt. Vẫn khóa sau lệnh này. |
| unlock | Mở khóa thử nghiệm sau boot/lock; không tự tiếp tục phiên cũ |
| a 5 | LED A sáng 5 giây (1–60 giây) |
| b 10 | LED B sáng 10 giây |
| a / b | Mặc định 5 giây |
| stop | Tắt LED đang sáng; không bỏ khóa |
| lock | Tắt cả hai LED và khóa |
| ! | Khóa khi ký tự đến bộ đọc Serial; phần còn lại của dòng bị bỏ qua |
| zones | In `CONFIG zones=N devices=N rev=N` (cấu hình đã nạp từ NVS) |
| fault / clearfault | Bench: ghi khóa lỗi bền (unlock → SAFETY_FAULT sau reboot) / xóa khóa lỗi (vẫn LOCKED, cần unlock) |
| time | In giờ và trạng thái đồng hồ |
| time 2026-12-03 15:20:00 | Đặt giờ địa phương vào DS3231 (chỉ khi LOCKED) |
| bench on / bench off | Cho bật LED bằng tay khi chưa có giờ hợp lệ (chỉ khi LOCKED; reboot là mất) |
| budget_recover | Bỏ bản ghi giới hạn ngày bị hỏng; quên lượng đã tưới hôm nay |
| stack | In `STACK_FREE_MIN n`: stack trống tối thiểu của loop task |

Mỗi lần boot đều LOCKED, cần `rearm` rồi `unlock` chủ động. Không nhận yêu cầu mới khi đang chạy. Không có hàng đợi ở bản này. Gửi mỗi lệnh trên một dòng. Với `!`, kết thúc bằng newline trước khi gửi lệnh tiếp. Nếu TX buffer đầy, phản hồi có thể bị bỏ qua; hỏi status lại.

## 4. Kiểm thử
Chạy `sh tests/run.sh` trên Linux/macOS hoặc môi trường có C++ compiler tương thích. Test kiểm tra logic engine giả lập, không kiểm tra GPIO vật lý, Serial, toolchain ESP32 hay khả năng đóng van.

Thử trên board (không có DS3231 thì gõ `bench on` trước mỗi lần `unlock` đầu tiên sau boot): status (LOCKED), a 5 (từ chối), rearm, unlock, a 5 (LED A sáng), b 5 ngay trong 5 giây (BUSY), đợi LED tắt, b 10, stop, lock, a 5 (từ chối), unlock, b 10 rồi nhấn EN/reset (cả LED tắt, LOCKED). Thử `!` trong lúc LED sáng.

## 5. Giới hạn và bước tiếp theo
- `millis()` dùng để đo thời lượng; engine không dùng delay. Deadline được kiểm tra trong loop, không bảo đảm thời gian đóng độc lập nếu CPU treo. Chưa có watchdog chuyên biệt hoặc ngắt nguồn vật lý.
- Không có cảm biến dòng nước, bồn hay xác nhận van. Không bảo đảm tránh cạn nước. Không kết nối van thật bằng firmware này.
- Cần xác minh GPIO boot bằng phần cứng, relay tương thích 3.3 V, tải DC, diode dập xung, cầu chì, nguồn, STOP vật lý, và áp lực/lưu lượng trước khi triển khai nước.
- Sprint tiếp theo: Zone Manager + Device Registry cấu hình động, Task Queue, kiểm thử liên kết. Scheduler/RTC và cấu hình bền vững sau đó.

Tài liệu tham chiếu: https://docs.platformio.org/en/stable/boards/espressif32/esp32dev.html ; https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/peripherals/gpio.html
