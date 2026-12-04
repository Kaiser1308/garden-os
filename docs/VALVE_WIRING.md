# Mạch 12V cho hai van (bản nháp 2026-12-04)

**Chưa được đấu van thật.** Firmware hiện chỉ dành cho thử LED. Bản này để xem trước và mua trước một phần linh kiện. Thử mạch LED trong `BENCH_WIRING.md` trước.

Phần 220V chỉ là cắm nguồn 12V mua sẵn vào ổ điện trong nhà, nơi khô ráo. Không tự đấu dây 220V.

![Mạch 12V](wiring/valve_12v_draft.png)

## Mạch này làm gì
- **STOP cắt thẳng điện van**, không qua ESP32, kể cả khi ESP32 treo.
- **Nhả STOP hoặc có điện lại thì van không tự mở.** Phải nhấn nút BẬT ở hộp, rồi mở khóa trên web.
- **Relay kẹt hoặc ESP32 treo khi đang tưới:** timer KT tự cắt điện van khi quá giờ.
- **Không cứu được:** van kẹt cơ khí (khóa van nước tay), hoặc timer gặp đúng lúc K0 dính (nhấn STOP vẫn cắt được). Không được giữ hay chèn nút BẬT.

ESP32 không biết timer đã cắt điện van, nên web có thể vẫn ghi đang tưới. Đèn trên K0 sáng là van đang có điện.

## Nối dây 12V
Rút nguồn trước khi đấu. Số chân K0 và KT là số in trên relay và đế. NO là tiếp điểm thường hở.

| Dây | Từ | Tới | Ghi chú |
|---|---|---|---|
| 1 | Nguồn 12V, cực + | Cầu đấu +12V |  |
| 2 | Nguồn 12V, cực − | Cầu đấu 0V |  |
| 3 | Cầu đấu +12V | Cầu chì F1 (1 A), đầu vào |  |
| 4 | Cầu chì F1 (1 A), đầu ra | Mạch hạ áp, IN+ |  |
| 5 | Mạch hạ áp, IN− | Cầu đấu 0V |  |
| 6 | Mạch hạ áp, cổng USB | ESP32, cổng USB-C | Dây cáp USB |
| 7 | Cầu đấu +12V | Cầu chì F2, đầu vào | Cỡ cầu chì chờ chọn van |
| 8 | Cầu chì F2, đầu ra | STOP, tiếp điểm 1, đầu vào |  |
| 9 | STOP, tiếp điểm 1, đầu ra | K0 chân 9 |  |
| 10 | K0 chân 9 | K0 chân 12 | Dây nối tắt trên đế |
| 11 | K0 chân 9 | Nút BẬT, đầu 1 |  |
| 12 | Nút BẬT, đầu 2 | K0 chân 8 |  |
| 13 | K0 chân 8 | KT chân 9 |  |
| 14 | KT chân 1 | K0 chân 14 |  |
| 15 | K0 chân 13 | Cầu đấu 0V |  |
| 16 | K0 chân 5 | Relay 1, COM |  |
| 17 | Relay 1, COM | Relay 2, COM |  |
| 18 | Relay 1, NO | Van 1, dây + |  |
| 19 | Van 1, dây − | Cầu đấu 0V |  |
| 20 | Relay 2, NO | Van 2, dây + |  |
| 21 | Van 2, dây − | Cầu đấu 0V |  |
| 22 | Relay 1, NO | KT chân 14 | Qua diode D4, vạch về phía KT |
| 23 | Relay 2, NO | KT chân 14 | Qua diode D5, vạch về phía KT |
| 24 | KT chân 13 | Cầu đấu 0V |  |

Diode (đầu có vạch nối phía +): **D1** giữa hai dây van 1, **D2** giữa hai dây van 2, **D3** giữa chân 14 (vạch) và 13 của K0.

## Nối dây tín hiệu ESP32
![Dây ESP32](wiring/esp32_signals_draft.png)

| Dây | Từ | Tới |
|---|---|---|
| E1 | ESP32 5V | Module relay DC+ |
| E2 | ESP32 GND (giữa 12 và 13) | Module relay DC− |
| E3 | ESP32 25 | Module relay IN1 |
| E4 | ESP32 26 | Module relay IN2 |
| E5 | IN1 | R2 10k, đầu kia về GND |
| E6 | IN2 | R3 10k, đầu kia về GND |
| E7 | ESP32 3V3 | STOP, tiếp điểm 2, đầu vào |
| E8 | STOP, tiếp điểm 2, đầu ra | ESP32 34 |
| E9 | ESP32 34 | R1 10k, đầu kia về GND |
| E10 | ESP32 3V3 | DS3231 VCC |
| E11 | ESP32 GND (góc trên phải) | DS3231 GND |
| E12 | ESP32 21 | DS3231 SDA |
| E13 | ESP32 22 | DS3231 SCL |

Để dành, firmware chưa dùng: 32 và 33 (nút tưới), 23 (đèn báo). R2, R3 giữ relay tắt khi ESP32 đang khởi động.

## Mua
**Mua trước được**

| Món | Cần đúng điểm này |
|---|---|
| Nút dừng khẩn cấp | Tự giữ, có **2 tiếp điểm NC** (loại 1NO+1NC không dùng được) |
| Nút nhấn nhả (BẬT) | 1 tiếp điểm NO |
| Module 2 relay 5V | Có jumper chọn mức H/L, nhận được tín hiệu 3,3V |
| Mạch hạ áp 12V → 5V có cổng USB, từ 2 A | Loại ra cố định 5V, cổng USB-A, dùng cáp A sang C |
| DS3231, anten Wi-Fi 2,4 GHz đầu U.FL | Board của bạn không có anten sẵn |
| 3 điện trở 10k, 3 diode 1N4007 (D1–D3), 2 diode 1N5819 (D4, D5) | |
| 2 hộp cầu chì, cầu chì 1 A, cầu đấu dây | |

**Chưa mua vội**

| Món | Cách tính |
|---|---|
| Van 12VDC thường đóng | Theo lưu lượng, áp suất |
| Nguồn 12V | Ít nhất 1,5 × (dòng một van + 0,5 A), loại cắm ổ điện có sẵn vỏ. Khi van đang chạy, đo ở KT chân 13–14 phải còn từ 11,4V |
| Cầu chì F2 và dây ra van | Cầu chì khoảng 1,5 × (dòng một van + 0,2 A), nhỏ hơn mức nguồn cấp được; dây phải chịu được dòng lớn hơn cầu chì |
| Timer H3Y-2 12VDC (KT) và đế PYF08A | Thang giờ theo thời gian tưới. Các lần tưới nối tiếp nhau bị timer **đếm liền**, nên phải đặt dài hơn cả chuỗi, nếu không timer cắt giữa chừng |
| Relay MY2N 12VDC (K0) và đế PYF08A | Chờ chốt có báo "van chưa có điện" lên web không. Nếu có thì cần loại nhiều tiếp điểm hơn, đế cũng khác |
| Hộp điện | Theo chỗ đặt |

## Sau khi nhấn STOP
1. Nhả STOP.
2. Tắt nguồn 12V vài giây rồi bật lại (hoặc gõ `rearm` qua USB).
3. Nhấn nút BẬT.
4. Mở khóa trên web.

## Còn phải làm trong firmware
- Nghỉ khoảng 1 giây giữa hai lần tưới để timer đếm lại từ đầu. Khi đó chỉ cần đặt timer dài hơn một lần tưới.
- Báo lên web khi van chưa có điện (cần K0 thêm một tiếp điểm nối về ESP32). Hiện sau khi mất điện mà chưa ai nhấn BẬT, lịch vẫn chạy trên phần mềm, trừ vào hạn mức ngày, nhưng không có nước.

## Đã kiểm tra
- Logic của bảng dây 12V được thử trên máy tính: bấm BẬT, STOP, nhả STOP, mất điện, relay van kẹt, K0 dính. Kết quả đúng như mục "Mạch này làm gì". Phép thử không gồm các diode. Chưa lắp thật.
- Số chân MY2N và H3Y-2 lấy từ datasheet Omron. Hàng khác hãng phải so lại sơ đồ in trên thân.
- Tên chân ESP32 lấy từ ảnh board thật.
- Chưa kiểm: điện áp thật tại KT (dưới 11,4V thì timer có thể không chạy mà không ai biết), module relay có ăn mức 3,3V không, độ bền tiếp điểm với van thật, tiếp điểm STOP ở dòng rất nhỏ (bẩn thì ESP32 báo STOP nhầm, tức là ngừng tưới chứ không tưới bừa).
