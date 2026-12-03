# Thiết kế #2: đồng hồ DS3231 và giới hạn tưới mỗi ngày

Trạng thái: chủ dự án duyệt 2026-12-03. Issue: #2.

## Mục đích
Lịch tưới chạy đúng giờ thật, và mỗi vùng không tưới quá giới hạn trong ngày kể cả khi mất điện. Khi không chắc giờ thì không tưới.

Hiện nay `Scheduler` và `DailyBudget` đã có và có host test, nhưng `src/main.cpp` dùng `NullClock` (luôn không hợp lệ) và không gắn `DailyBudget`. Việc này nối chúng vào firmware, không viết lại. Phần lõi phải đổi ở ba lớp: `TaskManager` (cho `bench on` đi qua), `DailyBudget` và `Scheduler` (đưa mốc ngày về đúng khi đặt giờ). Nếu GitNexus báo HIGH/CRITICAL thì báo chủ dự án trước khi sửa.

## Phạm vi
**Làm:** đọc/ghi DS3231; gắn giới hạn ngày vào mọi lệnh tưới; lệnh USB để đặt giờ, thử LED và khôi phục; sửa lỗi "giờ nhảy xa về tương lai làm kẹt giới hạn ngày và lịch".

**Không làm:** NTP; API/giao diện cho đồng hồ và lịch (#7); log bền (#8); chọn con số giới hạn tổng mỗi ngày (cần đo lượng nước thật); nạp firmware lên board.

**Không được xảy ra:**
- Mất DS3231 mà giới hạn ngày tự tắt.
- Đọc đồng hồ làm chậm STOP hoặc treo vòng lặp.
- Mất điện hoặc chỉnh giờ lùi làm giới hạn ngày được tính lại từ đầu.
- Tài liệu nói giới hạn theo thời gian bảo vệ được lượng nước trong bồn.

## Cách làm đã chọn
| Cách | Đánh đổi | |
|---|---|---|
| Chỉ DS3231, đặt giờ qua USB | Không cần Internet; phải đặt lại khi pin hết | **Đã chọn** |
| DS3231 + NTP | Tự chỉnh giờ; thêm nguồn giờ có thể sai, mô phỏng không kiểm được | Để sau |
| NTP chính | Phụ thuộc Internet, trái nguyên tắc dự án | Loại |

Chủ dự án cũng đã chọn: không có giờ hợp lệ thì từ chối tưới; muốn thử LED phải gõ lệnh cho phép, reboot là mất.

## Đồng hồ
- Lớp `RtcClock : WallClock` là logic thuần, host test được. Phần I2C (GPIO21/22, địa chỉ 0x68) là adapter mỏng sau interface `RtcDevice`.
- DS3231 giữ giờ UTC. Giờ địa phương = UTC+7, không có giờ mùa hè. `dayNumber` = số ngày địa phương từ 1970-01-01.
- Giữa hai lần đọc, giờ tính tiếp bằng `millis()`. Thời lượng tưới vẫn chỉ dùng `millis()`.
- Đọc lúc boot, sau đó mỗi 60 giây (mỗi 10 giây khi giờ chưa hợp lệ). **Không đọc I2C khi đang tưới.** Mỗi lần đọc là một giao dịch, timeout I2C 20 ms.
- Một lần đọc bị loại nếu: lỗi I2C, cờ dừng dao động (OSF) bật, giá trị không hợp lệ, năm ngoài 2026–2099, hoặc lệch quá 60 giây so với giờ đang tính.
- Giờ hợp lệ khi có lần đọc tốt trong 10 phút gần nhất. Quá hạn thì không hợp lệ, và tự hợp lệ lại khi DS3231 đọc tốt và khớp.
- Lần đọc tốt đầu tiên sau boot còn phải khớp ngày đã lưu: không sớm hơn ngày đã lưu quá 1 ngày, không muộn hơn quá 366 ngày. "Ngày đã lưu" là ngày lớn hơn giữa giới hạn ngày và mốc lịch. Sai thì không hợp lệ cho tới khi giờ khớp trở lại hoặc được đặt lại. Lần đầu sau boot đọc hai lần liền, hai lần phải khớp nhau, để một lần đọc nhiễu không thành mốc giờ sai.

## Giới hạn ngày
- Gắn `DurableBudgetStore` + `DailyBudget` vào `TaskManager` và `SafetySupervisor`, nạp sau `nvs.begin()` và **trước `safety.begin()`** (chỗ duy nhất kiểm lỗi giới hạn ngày lúc boot). Quy tắc có sẵn giữ nguyên: ghi bền trước khi mở van, bị ngắt giữa chừng vẫn tính đủ, không cho bắt đầu trong phút cuối ngày.
- Bản ghi hỏng cả hai bản sao hoặc không đọc được: khoá (fault). Hỏng CRC một bản thì dùng bản kia như hiện nay, có thể thiếu một lượt tưới gần nhất (tối đa 60 giây).
- Giới hạn từng vùng: hai vùng mặc định của bàn LED đang là 86400 giây, tức là không chặn gì. Đổi thành **600 giây/ngày** (10 lượt 60 giây). Chỉ áp dụng khi bộ nhớ còn trống; board đã có cấu hình thì giữ số cũ. Phải đặt số thật cho từng vùng trước khi dùng nước.
- Giới hạn tổng mọi vùng (`globalCapSec`) để 0 trên bàn LED. Phải đặt trước khi thử với nước thật.

## Lệnh USB
Các lệnh thay đổi trạng thái chỉ chạy khi đang LOCKED.

| Lệnh | Tác dụng |
|---|---|
| `time` | In giờ địa phương và trạng thái, kèm lý do khi không hợp lệ |
| `time 2026-12-03 15:20:00` | Ghi giờ địa phương vào DS3231, đọc lại để kiểm, xoá OSF |
| `bench on` / `bench off` | Cho phép tưới tay khi giờ không hợp lệ. Chỉ nằm trong RAM |
| `budget_recover` | Bỏ bản ghi giới hạn ngày bị hỏng. Quên lượng đã tưới hôm nay, có in cảnh báo |

`bench on` chỉ có tác dụng với lệnh tay (USB và API) và chỉ khi giờ không hợp lệ. Giờ hợp lệ thì giới hạn ngày áp dụng bình thường. Lịch không bao giờ dùng được đường này. `status` in `bench=1` khi đang bật.

## Sửa lỗi kẹt ngày tương lai
Giới hạn ngày và mốc lịch (cả bản lưu lẫn `highWater_` trong RAM của `Scheduler`) chỉ tiến, không lùi. Nếu từng ghi nhận một ngày sai ở xa, giới hạn ngày không làm mới và lịch không chạy cho tới ngày đó.

Khi đặt giờ bằng `time ...`, nếu một trong các mốc đó vượt ngày mới quá 1 ngày:
- Giới hạn ngày chuyển về ngày mới và **giữ nguyên số giây đã dùng**.
- Mốc lịch chuyển về phút hiện tại, phút đó không kích hoạt lịch.

Nếu ngày mới muộn hơn ngày đã lưu quá 366 ngày thì lưu ngày mới ngay (vẫn giữ số giây đã dùng), để lần boot sau không từ chối giờ đúng.

Các thay đổi này phải được ghi bền thì đồng hồ mới hợp lệ. Đặt giờ hỏng giữa chừng thì đồng hồ không hợp lệ cho tới khi đặt lại hoặc reboot. Chỉnh lùi từ 1 ngày trở xuống thì không đổi mốc: lịch có thể bị bỏ tối đa khoảng 2 ngày, không tưới lặp.

Giới hạn đã biết: người có cáp USB chỉnh giờ tới rồi lùi lại có thể có thêm một lượt giới hạn ngày. Cơ chế này chống sai sót, không chống phá. Tưới liên tục hơn 10 phút thì giờ hết hợp lệ cho tới khi van nghỉ và đọc lại DS3231.

Driver I2C của ESP-IDF trước 5.5.5 có thể treo khi bus bị kẹt (espressif/esp-idf#18438; #23 đã nâng lên 5.5.5), nên firmware kiểm tra dây trước mỗi lần đọc, tự gỡ, và bỏ driver sau mỗi lần lỗi. Chưa thử được trên mô phỏng, cần đo trên board thật.

## Kiểm chứng
- **Host test:** không có RTC, OSF, I2C lỗi rồi hồi phục, giờ nhảy tới/lùi, reboot, qua nửa đêm, `millis()` tràn, lưu lỗi, kẹt ngày tương lai, `bench` không cho lịch chạy.
- **Build** `esp32dev`.
- **Mô phỏng Velxio:** Velxio có DS3231 giả lập nhưng runner của dự án chưa gắn được nó. Việc đầu tiên của plan là thử gắn và đọc qua I2C; không được thì phần này ghi BLOCKED. Runner thêm bước gắn RTC, kèm `node --test simulation/test/runner.test.mjs`.
  - 13 kịch bản cũ: kịch bản nào bật LED thì thêm `bench on`.
  - Kịch bản mới: không có RTC thì bị từ chối; có RTC thì đặt giờ cố định rồi tưới được; tưới quá giới hạn ngày thì bị từ chối.
- **Board thật:** chưa làm, chờ chủ dự án duyệt. Issue #2 vẫn mở tới khi đo xong.

## Ràng buộc
Giữ chặn `GARDEN_LED_PROTOTYPE`, watchdog 5 giây, STOP không cần đăng nhập và không tự chạy lại. C++11. Chạy GitNexus impact trước khi sửa symbol.

## Người làm tự quyết
Tên hàm, thư viện I2C, định dạng dòng in, cách chia file và thứ tự commit.
