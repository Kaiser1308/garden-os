# Nhật ký thử nghiệm #8 trên Linux

Chỉ áp dụng cho máy chủ mô phỏng. Cần Python 3.9+ có SQLite, g++ và libssl-dev.
Chạy ở thư mục gốc với đường dẫn riêng ngoài repo. Dùng một máy chủ cho mỗi tệp.

```sh
python3 simulation/web/journal.py init "$HOME/garden-events.db"
GARDEN_HOST_JOURNAL="$HOME/garden-events.db" sh simulation/web/run.sh 8090
# Trong terminal khác, dùng giá trị after của trang trước cho lần đọc tiếp
python3 simulation/web/journal.py page "$HOME/garden-events.db" --after 0
```

Nếu không đặt biến môi trường, máy chủ chạy như trước. Cấu hình và nhiệm vụ vẫn chỉ ở RAM.
API HTTP /logs giữ nguyên cách đọc RAM theo offset. CLI trên host trả tối đa 20 dòng
theo ID tăng, loại trừ ID đã đọc. Trường lost đếm số dòng sau con trỏ đã bị xoay vòng.
ID chỉ cấp trong giao dịch ghi thành công và tăng trong cùng một tệp. Không dùng con trỏ
của tệp khác. ms là thời gian từ lúc khởi động mô phỏng. ID nhiệm vụ chỉ có nghĩa trong một lần chạy.

## Ranh giới lưu trữ và phục hồi

Bảng default.csv của esp32dev 4 MiB có NVS 0x5000 (20 KiB dùng chung),
hai app 0x140000, SPIFFS 0x160000 tại 0x290000, otadata và coredump.
500 bản ghi RAM 24 byte đã cần 12.000 byte trước metadata, bản sao và vùng thu gom.
Không có phân vùng log riêng. Dung lượng app còn 244.392 byte không phải vùng dữ liệu.
Chưa xác nhận SPIFFS trống hoặc được phép sử dụng. Không mount, format, đổi bảng hay ghi NVS.
Không đưa SQLite hoặc Python vào firmware.

[Zephyr FCB](https://github.com/zephyrproject-rtos/zephyr/blob/main/doc/services/storage/fcb/fcb.rst)
ghi nối tiếp, kiểm checksum và xoay theo sector. [littlefs](https://github.com/littlefs-project/littlefs/blob/master/DESIGN.md)
dùng cặp khối metadata và commit có checksum. Cả hai cần xác định vùng xóa an toàn trước.
Trên host, SQLite synchronous FULL ghi dòng mới, xóa dòng quá hạn và cập nhật bộ đếm
cùng trạng thái nhiệm vụ trong một giao dịch. Giới hạn 500 dòng đã commit, có thêm
trang SQLite và journal tạm. Kiểm tra cấu trúc, phiên bản 1, CRC và chuỗi ID khi mở.
CRC chỉ phát hiện lỗi ngẫu nhiên. Không chống sửa có chủ đích hoặc rollback toàn bộ tệp.

Chỉ init tạo tệp mới với quyền 0600. Khi lỗi, dừng mô phỏng, giữ nguyên tệp và các
tệp phụ, sao lưu ngoại tuyến trước khi phục hồi. Chủ sở hữu xác minh bản sao bằng page,
phục hồi ở đường dẫn khác và dùng con trỏ mới. Chưa hỗ trợ nâng schema tự động.
Không ghi đè bản hỏng. Với ESP32 cần chủ sở hữu duyệt sao lưu, sơ đồ phân vùng và
kịch bản phục hồi trước mọi thao tác. Không xóa kho lỗi để khởi động lại.

## Mức đảm bảo

Tiến trình C++ chỉ gửi số qua socket cục bộ có giới hạn, MSG_DONTWAIT. Chỉ ghi khi
khởi động, đổi revision, đổi tính hợp lệ của giờ, bắt đầu hoặc kết thúc nhiệm vụ,
fault, unlock, clear, rearm và khi báo mất sự kiện. Không chuyển chuỗi do người dùng nhập.
Nếu bộ đệm đầy, bỏ sự kiện và cố báo số lượng qua dropped khi còn chỗ. Khi mất điện
có thể mất phần chưa commit. possible_interruption thay boot nếu lần trước còn dấu
start chưa kết thúc. Dấu này chỉ để chẩn đoán, có thể thiếu hoặc báo nhầm khi mất sự kiện.
Không khôi phục nhiệm vụ hoặc mở khóa từ nhật ký. Lỗi ghi SQLite kéo dài có thể kết thúc
phiên mô phỏng. Chưa đo độ trễ flash, độ mòn, stack/heap hay STOP trên board.

Chạy `sh tests/run.sh` để kiểm tra mất tiến trình ngay trước commit, lỗi xoay vòng,
CRC, mất dòng, phiên bản, phân trang, socket đầy, STOP khi giữ khóa ghi và không ghi lúc rảnh.
Kiểm thử C++ dựng lại config, ID, lịch và budget trên cùng bộ nhớ giả sau khởi tạo
dở và mất điện khi ON. Từng kho có giao dịch riêng, chưa có commit nguyên tử liên kho.
