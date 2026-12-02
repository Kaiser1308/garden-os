# PRD — Garden OS V1

## Bối cảnh đã xác nhận
- Nhà có vài cây sầu riêng, một ít rau, vườn quanh nhà và Wi-Fi.
- Nguồn nước giếng, máy bơm bật bằng công tắc/gạt thủ công, bồn đặt cao. Dung tích và độ cao chưa đo. Tiếp cận bồn khó nên không lắp phao hay can thiệp máy bơm ở V1.
- Chủ dự án có ESP32-WROOM và ESP32-S3. WROOM điều khiển tưới; S3 giữ lại cho giọng nói sau.
- Mục tiêu: ba mẹ sử dụng dễ dàng, giảm việc tưới thủ công; chủ dự án quản lý linh hoạt. Ưu tiên rẻ, bền, local-first, an toàn.

## In scope
Hai zone đầu tiên (sầu riêng, rau), có thể thêm/sửa/xóa qua giao diện trong phạm vi thiết bị đã lắp. Device CRUD có allowlist phần cứng. Automation CRUD (lịch ngày/giờ, enable, hành động tưới có thời hạn). Tưới thủ công, dừng, pause lịch, lock/unlock. Một zone tại một thời điểm. RTC + NTP, offline khi có giờ hợp lệ. Lưu cấu hình, nhật ký, hạn mức, chống chạy lịch trùng. Web UI tiếng Việt chạy từ ESP32; admin/operator; nút vật lý. Kiểm tra an toàn và khôi phục sau reset.

## Out of scope
Điều khiển bồn/bơm, cảm biến đất/mưa/lưu lượng (lưu lượng có thể bổ sung V1.1), giọng nói/S3, AI/Drak, truy cập từ Internet, PCB riêng, backend/database riêng. Không yêu cầu server tại nhà. Không cam kết lượng nước thực tế khi chỉ biết relay.

## Tiêu chí nghiệm thu mục tiêu
CRUD không cần flash lại với kênh đã hỗ trợ; tưới lịch khi mất Wi-Fi; mất điện đóng van NC nếu hoạt động bình thường; boot OFF, không replay tác vụ; dừng vật lý không cần đăng nhập; hủy tác vụ khi zone bị xóa; dữ liệu không mất khi reset bình thường; frontend báo mất kết nối và không giả định van mở/nước chảy. Tất cả cần test. Chỉ chạy giám sát đến khi có ngân sách nước và biện pháp bảo vệ phù hợp.
