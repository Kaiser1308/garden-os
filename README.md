# Garden OS — Agent Handoff

Bộ bàn giao dự án tưới cây tự động cho gia đình, ngày 2026-12-02. Source hiện tại: v0.1.0-alpha (M0–M1), chỉ thử LED trên ESP32-WROOM. Tài liệu V1 là thiết kế mục tiêu, không phải các chức năng đã code xong.

## Bắt đầu
1. Giải nén, mở thư mục này trong VS Code hoặc coding agent.
2. Yêu cầu agent đọc `AGENTS.md` và toàn bộ `docs/` trước khi sửa code.
3. Chạy `sh tests/run.sh` (cần shell và C++ compiler). Trên Windows có thể dùng WSL/Git Bash nếu có compiler.
4. Nếu đã cài PlatformIO: `pio run`. Chỉ upload khi chủ dự án cho phép, sau khi xác minh board. Xem `docs/SPRINT_01.md` để đấu LED và chạy Serial.
5. Tiếp tục M2: Device Registry + Zone Manager CRUD, giữ tương thích engine và tests hiện tại.

## Tài liệu
| File | Nội dung |
|---|---|
| AGENTS.md | Quy tắc làm việc, điểm bắt đầu cho agent |
| docs/PRODUCT.md | Bối cảnh, phạm vi, yêu cầu |
| docs/ARCHITECTURE.md | Kiến trúc và storage |
| docs/DATA_MODEL.md | Entity, CRUD, ràng buộc |
| docs/AUTOMATION_ENGINE.md | FSM, lịch, queue, an toàn |
| docs/API_SPEC.md | REST API contract |
| docs/HARDWARE.md | GPIO, nguồn, van, BOM, điều kiện thi công |
| docs/UI_UX.md | Operator/Admin, dashboard |
| docs/TEST_PLAN.md | Kiểm thử và gate triển khai |
| docs/ROADMAP.md | Trạng thái hiện tại và các milestone |
| docs/SPRINT_01.md | README gốc, hướng dẫn firmware LED |
| TEST_RESULTS.txt | Kết quả unit test của source hiện tại |

## Cảnh báo
Chưa build firmware ESP32 trong môi trường bàn giao nếu không có PlatformIO; chưa thử board thật. Chưa được sử dụng với van thật. Chưa biết model DevKit, áp suất/lưu lượng, dung tích bồn và nhu cầu nước. Máy bơm giếng vẫn bật thủ công; quản lý bồn hoãn vì địa hình khó. Không thể đảm bảo dự trữ nước sinh hoạt khi tưới tự động chưa có cơ chế bảo vệ. Không dùng thời lượng ví dụ như khuyến cáo chăm cây.

## Verification commands
- Host: `sh tests/run.sh`
- Firmware build: `pio run`
- Virtual lab (Velxio via Docker, no token): `sh simulation/run.sh` — see docs/SIMULATION.md, wiring in docs/wiring/
