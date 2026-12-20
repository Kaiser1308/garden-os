# Cắm dây bàn thử (ESP32 DevKitC V4, 38 chân, USB-C)

Chỉ cho bàn thử: LED, công tắc STOP, DS3231. **Không nối relay, van hay máy bơm.** Cấp nguồn bằng USB, rút USB trước khi cắm hoặc sửa dây.

![Mạch trong Velxio](wiring/bench_devkitc_v4.png)

Mạch ảo giống từng dây: chạy `node simulation/bench/make.mjs`, mở `simulation/out/bench/garden-bench.vlx` trong editor Velxio (Open project), bấm Run.

## Cần có
- Breadboard 830 hoặc 400 lỗ (chỉ dùng cột 1–30; loại 830 lỗ thường bị ngắt đường nguồn ở giữa).
- Dây cái–đực (board → breadboard) và đực–đực; 2 dây cái–cái cho DS3231.
- 2 LED, 2 điện trở 330 Ω, 1 điện trở 10 kΩ, 1 công tắc trượt 3 chân (không có thì xem dòng 7), DS3231 (có thể thêm sau).
- Để board **nằm ngoài** breadboard: hai hàng chân cách nhau khoảng 25 mm nên cắm vào một breadboard sẽ gần như hết lỗ trống.

## Cắm theo thứ tự
"−" là đường xanh, "+" là đường đỏ ở mép trên. Số là cột, chữ là hàng (f–j, nửa trên như trong hình). 5 lỗ cùng cột trong một nửa thông nhau, nên lệch hàng cũng được, **lệch cột thì sai**. Tên chân là chữ in trên board.

| # | Cắm gì | Từ | Tới |
|---|---|---|---|
| 1 | Dây GND | chân **GND** hàng trái (giữa 12 và 13) | đường − |
| 2 | Dây 3V3 | chân **3V3** (góc trên trái) | đường + |
| 3 | LED A | chân ngắn 5j, chân dài 6j | thêm dây 5i → đường − |
| 4 | Điện trở 330 Ω, dây van A | 6h – 12h | dây chân **25** → 12f |
| 5 | LED B | chân ngắn 14j, chân dài 15j | thêm dây 14i → đường − |
| 6 | Điện trở 330 Ω, dây van B | 15h – 21h | dây chân **26** → 21f |
| 7 | Công tắc STOP | 23j, 24j, 25j (không có công tắc: cắm dây 23g – 24g, rút ra là STOP) | thêm dây 23i → đường + |
| 8 | Điện trở 10 kΩ, dây STOP | 24h – 30h, thêm dây 30i → đường − | dây chân **34** → 24f |
| 9 | DS3231 | VCC → đường +, GND → đường − | SDA → chân **21**, SCL → chân **22** |

Không có phần STOP (dòng 7, 8) thì chân 34 thả nổi và firmware có thể báo `STOP_ACTIVE`.

Công tắc STOP: gạt về phía cột 23 (bên dây đỏ) là bình thường, gạt ra là STOP. Nếu `status` báo `stop=1` thì gạt sang bên kia.

## Thử sau khi cắm
Serial 115200: `status` → `time` → `rearm` → `unlock` → `a 5` (LED A sáng) → `b 5` (LED B sáng) → gạt STOP khi LED đang sáng (phải tắt) → gạt về, `rearm`, `unlock`.

DS3231 mới hoặc vừa thay pin thường chưa có giờ: nếu `time` không báo `valid=1`, gõ `time 2026-12-03 20:00:00` (thay bằng giờ hiện tại) trước `unlock`, nếu không lệnh `a 5` sẽ bị từ chối. Không có DS3231 thì gõ `bench on` trước `unlock`.

## Mô phỏng bắt được lỗi nào (chạy thử 2026-12-03)
| Cố tình nối sai | Kết quả |
|---|---|
| Thiếu điện trở LED | Bị chặn: báo LED sẽ cháy |
| Chập 3V3 với GND | Bị chặn: báo chập nguồn |
| Thiếu dây 3V3 tới công tắc STOP | Không có cảnh báo, nhưng chân 34 đọc 0 (firmware sẽ coi là STOP) |
| Thiếu dây SDA | Không có cảnh báo, nhưng không thấy DS3231 |
| LED cắm ngược | **Không cảnh báo**, LED chỉ không sáng |

DS3231 ảo luôn có sẵn giờ đúng nên mô phỏng không thấy được trường hợp chưa đặt giờ. Mô phỏng cũng không thấy được dây lỏng, cắm lệch lỗ, linh kiện hỏng. Không phải kiểm thử phần cứng.

## Lưu ý với board và module thật
- Module ESP32 có cổng anten rời (U.FL), không thấy anten in: cần gắn anten 2,4 GHz khi dùng Wi-Fi. Thử LED thì không cần.
- Nhiều module DS3231 có mạch sạc pin: không dùng với CR2032 thường nếu chưa ngắt mạch sạc (xem HARDWARE.md).
