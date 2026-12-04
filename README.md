# Garden OS — Agent Handoff

Bộ bàn giao dự án tưới cây tự động cho gia đình, cập nhật 2026-12-02. Source hiện tại: v0.1.0-alpha, đã có engine, config, queue/scheduler, budget, safety, storage, API service, HTTP parser, crypto, gateway và mô phỏng Velxio (M0–M6c, xem trạng thái bên dưới); chỉ thử LED trên ESP32-WROOM (chưa thử board thật). Tài liệu V1 là thiết kế mục tiêu, không phải các chức năng đã code xong.

## Bắt đầu
1. Giải nén, mở thư mục này trong VS Code hoặc coding agent.
2. Yêu cầu agent đọc `AGENTS.md` và toàn bộ `docs/` trước khi sửa code.
3. Chạy `sh tests/run.sh` (cần shell và C++ compiler). Trên Windows có thể dùng WSL/Git Bash nếu có compiler.
4. Nếu đã cài PlatformIO: `pio run`. Chỉ upload khi chủ dự án cho phép, sau khi xác minh board. Xem `docs/SPRINT_01.md` để đấu LED và chạy Serial.
5. Chọn issue chưa bị chặn tiếp theo theo `docs/ROADMAP.md` (mục "Issue map" và thứ tự phụ thuộc). M2/M3 đã xong, không làm lại.
6. Trước khi mở PR, đi qua checklist PR trong `docs/ROADMAP.md`.

## Trạng thái hiện tại (cập nhật 2026-12-02, commit 01d4fda)

**Milestone hiện tại:** M6c xong ở mức host + build + mô phỏng (Wi-Fi/HTTP/auth đã có code nhưng chưa từng phục vụ request thật). Firmware vẫn **LED-only**, chưa thử board thật, chưa dùng van thật.

**Việc tiếp theo:** chọn issue chưa bị chặn trong bảng thứ tự phụ thuộc ở `docs/ROADMAP.md` (mục "Issue map"). Không làm lại phần đã xong; không đọc các mục "Next sprint M2" cũ trong ROADMAP như việc hiện tại.

### Ma trận kiểm thử (báo riêng từng dòng, PASS / FAIL / BLOCKED)
| Loại | Lệnh | Kết quả mới nhất (2026-12-02) | Ghi chú |
|---|---|---|---|
| Host unit | `sh tests/run.sh` | **PASS 210 case / 13 suite** (11 engine, 26 config, 33 tasks, 20 budget, 24 safety, 21 storage, 14 persist, 23 api, 7 http, 9 crypto, 6 gateway, 5 stop, 11 clock); ASan+UBSan, -Werror | Con số 122 trong issue là cũ |
| Build ESP32 | `pio run` (env `esp32dev`, 160 MHz) | **PASS**; RAM 27.7%, Flash 81.2% (1064908 / 1310720 B) | Flash còn ít chỗ |
| Mô phỏng, binary PlatformIO `esp32dev` (160 MHz, cùng artifact nạp board) | `sh simulation/run.sh` (ảnh ghim digest, loopback; exit 0/1/2 = PASS/FAIL/BLOCKED) | **PASS 15/15** (gồm STOP vật lý 12, 13 và RTC/giới hạn ngày 14, 15; mô phỏng, không phải đo phần cứng; chân UNKNOWN = FAIL) | Không mô phỏng Wi-Fi/HTTP |
| Mô phỏng, profile chẩn đoán `esp32dev_240_diag` (240 MHz) | `pio run -e esp32dev_240_diag && SIM_ENV=esp32dev_240_diag sh simulation/run.sh simulation/scenarios/01_safe_boot.test.yaml` | **FAIL (blocker tái lập, Issue #3)**: panic "Cache disabled but cached memory region accessed" ngay sau boot | Binary mô phỏng ≠ binary nạp board; xem docs/SIMULATION.md |
| Tự kiểm tra runner (emulator giả) | `node --test simulation/test/runner.test.mjs simulation/test/mcp-circuit.test.mjs` | **PASS 32/32** (số test case của hai file; gồm test âm; đã thử đột biến) | Không cần Docker |
| Trang web trong trình duyệt | `simulation/web/ui.test.mjs` (xem đầu file) | **PASS 7/7** (2026-12-04) | Lõi firmware chạy trên máy tính, van giả; chưa mở từ board thật |
| Bàn thử LED / phần cứng thật | thủ công | **CHƯA THỰC HIỆN** (cần chủ sở hữu) | Issue #14 |
| Thủy lực | thủ công | **CHƯA THỰC HIỆN** | Issue #14 |

Mô phỏng không bao giờ thay thế kiểm thử phần cứng. Không báo PASS cho thứ chưa chạy; thiếu Docker/Node/Velxio thì báo BLOCKED.

### Khuyết điểm đã biết (không được che)
STOP vật lý GPIO34 đã gắn trong firmware (chỉ bàn thử LED, fail-closed, chưa đo phần cứng). DS3231 và giới hạn tưới mỗi ngày đã gắn trong firmware (Issue #2, chưa chạy trên board thật): chưa đặt giờ thì từ chối tưới, thử LED không có RTC thì gõ `bench on`. Log sự kiện chỉ nằm RAM (Issue #8). Trang web và API lịch tưới đã có trong firmware (Issue #7, #9, #10) nhưng chưa từng mở từ board thật; xoá lỗi phải dùng cáp USB; sau khi nhấn STOP vật lý thì nhả nút rồi tắt/bật nguồn, hoặc gõ `rearm` qua USB.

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
| docs/SIMULATION.md | Velxio virtual lab, pin mapping, kịch bản |
| docs/SECURITY.md | Quyết định mật mã, provisioning, Wi-Fi |
| TEST_RESULTS.txt | Kết quả unit test của source hiện tại |

## Cảnh báo
Firmware ESP32 build được bằng PlatformIO (`pio run`); chưa thử board thật. Chưa được sử dụng với van thật. Chưa biết model DevKit, áp suất/lưu lượng, dung tích bồn và nhu cầu nước. Máy bơm giếng vẫn bật thủ công; quản lý bồn hoãn vì địa hình khó. Không thể đảm bảo dự trữ nước sinh hoạt khi tưới tự động chưa có cơ chế bảo vệ. Không dùng thời lượng ví dụ như khuyến cáo chăm cây.

## Verification commands
- Host: `sh tests/run.sh`
- Firmware build: `pio run`
- Web UI on this computer (simulated valves): `sh simulation/web/run.sh`, then open http://127.0.0.1:8090 (admin / vuon-demo)
- Virtual lab (Velxio via Docker, no token): `sh simulation/run.sh` — see docs/SIMULATION.md, wiring in docs/wiring/
- Issues: https://github.com/Kaiser1308/garden-os/issues (kiểm tra bằng `gh issue list`)
