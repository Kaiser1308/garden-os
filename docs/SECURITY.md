# Security and provisioning decisions (approved by the owner, 2026-12-02)

Scope: M6b-2 (crypto adapters) and the decisions that bind later milestones (Wi-Fi, provisioning, HTTP). Only the crypto adapters exist in firmware today; none of the network items below are implemented yet.

## Cryptography (implemented in M6b-2)
- Password hashing: **PBKDF2-HMAC-SHA256 via mbedTLS** (`mbedtls_pkcs5_pbkdf2_hmac_ext`); no hand-written primitives. Unique 16-byte salt per account, 32-byte output, a **hash version (1)** and the **iteration count stored per account** so it can be raised later. Bounds enforced: 1 000 <= iterations <= 200 000.
- **Iteration count is provisional (10 000): it has NOT been benchmarked on real ESP32 hardware.** Use the serial command `cryptobench N` on the board (needs an owner-approved upload) and record the result in docs/ROADMAP.md before relying on it. Emulator timings are not representative (20 000 iterations took ~25 s under QEMU).
- `PasswordHasher::hash` returns `CryptoResult {Ok, Busy, Failed}`. A failed or busy hash is never treated as accepted or as a wrong password: no account is created, no session is issued, no failed-login counter is incremented.
- Randomness: `ConditionedRandom` = health-checked hardware noise -> mbedTLS CTR_DRBG. It **fails closed** when no true-entropy source is active, when the stuck-source tests trip (repetition count, per-window histogram; sticky until reboot), or when the DRBG errors. Output buffers are zeroed on failure.
- Espressif's RNG is a true RNG only while an entropy source is active (RF subsystem, or `bootloader_random`). Wi-Fi is not running yet, so `bootloader_random_enable()` is used; call `EspRawEntropy::rfStarting()` immediately before Wi-Fi/BT/ADC start and `rfStopped()` after.
- Session tokens: 16 random bytes (128 bit) as 32 hex characters, compared in constant time.
- The health tests only detect a dead or stuck source. They are **not** an entropy certification. The emulator's RNG says nothing about the physical entropy of a real ESP32.

## Isolation from the safety path
- Hashing runs on a dedicated FreeRTOS worker pinned to core 0 at priority 1 (the Arduino loop runs on core 1): one job at a time, **no queue**; a second request is answered Busy. The hasher **refuses (Failed) when called from the loop task**, so expensive verification can never delay irrigation deadlines, emergency STOP or the watchdog feed.
- A timed-out job keeps the worker marked busy until it really finishes; its result is discarded and the password copy is wiped.
- Requirement for M6c: the HTTP server must run in its own task, and every call into `ApiService`/`ConfigManager`/`TaskManager` from that task must be serialized with the loop (message queue or mutex). `ConditionedRandom` and `ApiService` are not thread-safe today.
- Verified in simulation only: scenario 10 shows STOP closing the valve while a PBKDF2 job runs on the worker.

## Wi-Fi and provisioning (decisions for later milestones; NOT implemented)
- Station mode only by default. No automatic open access point. No cloud, UPnP or public port forwarding.
- First provisioning only over physically accessed USB Serial while outputs are locked. Credentials are never echoed and never stored in logs, source code or GitHub.
- Wi-Fi configuration lives in its own NVS namespace. Application passwords are stored only as salted hashes. No default accounts or passwords.
- Reconnection must be non-blocking. The HTTP server starts only after successful initialization **and** secure provisioning.
- HTTP is plain, **unencrypted** transport: trusted LAN only, never exposed to the Internet. Anyone on that LAN can sniff tokens and passwords.
- Flash encryption and eFuse burning are not enabled and need explicit owner approval. Until then, NVS contents (including Wi-Fi credentials and password hashes) are readable from the flash chip by anyone with physical access.

## M6c implementation notes (2026-12-02)
- **One firmware lock** (FreeRTOS priority-inheriting mutex). The loop holds it for each pass; the network task takes it per request inside ApiGateway; the crypto worker takes it only for short account/RNG phases. ApiService, ConfigManager, TaskManager, the supervisor and ConditionedRandom are only touched under it.
- **Login is two-phase**: loginPrepare (locked) -> PBKDF2 on the worker with the lock RELEASED -> loginComplete (locked). A slow hash therefore never blocks the loop, STOP or the watchdog feed. Rate-limited logins are refused before hashing; hash failure/busy never counts as a wrong password.
- **Provisioning (USB serial, only while LOCKED)**: `wifi_ssid <ssid>`, `wifi_pass <passphrase>`, `wifi_save`, `wifi_clear`, `user_add <name> <admin|operator> <password>`. Nothing is echoed or logged; the command buffer is wiped after every command; staged Wi-Fi data is wiped after commit. Open Wi-Fi networks are refused (passphrase 8..63 chars). `net` prints provisioning/network state (no secrets).
- Wi-Fi settings: dedicated NVS namespace "gwifi". Accounts: salted hash + per-account iteration count in the main namespace, written durably before an account counts as created. Both unencrypted at rest (no flash encryption).
- Network task (core 0, priority 1): station only, `WiFi.persistent(false)`, non-blocking reconnect every 15 s, one HTTP connection at a time. It starts only when Wi-Fi settings + an admin account + working crypto exist. The last free slot is reserved for an admin if none exists. Legacy stores with four operators stay offline until explicit local provisioning (below). Plain HTTP, trusted LAN only.
- Known gaps: no HTTP session/connection limits beyond one connection at a time (a slow client can occupy the single slot for up to 5 s per request); no brute-force protection beyond the global 5-failure login lock; HTTP not yet reachable from the emulator (no network in the simulation), so the server has never served a real request.

### Kho cũ có bốn Operator (#5)

- Giữ thiết bị LOCKED. Dùng USB trực tiếp với terminal đã tắt echo cục bộ, ghi nhật ký và lịch sử. Không dùng ký tự `!` dành cho STOP. Chỉ khi chủ thiết bị muốn cấp quyền, dùng `user_add <tên_mới> admin <mật_khẩu_mới>`. Chờ `OK user added`. Nếu đã lưu Wi-Fi, lần khởi động tiếp theo có thể bật HTTP trên LAN tin cậy. Không thực hiện trên mạng ngoài phạm vi này.
- Không nâng quyền theo tên. Tên trùng bị từ chối. Chỉ kho bốn Operator mới được thêm Admin thứ năm. RAM được kiểm tra lại dưới khóa trước khi ghi. Nếu đang mở khóa khi băm xong, lệnh trả BUSY. Không có lệnh xóa, reset, AP hay đường cấp quyền HTTP.
- Bản ghi thông thường giữ nguyên độ dài cũ. Bản mở rộng có thêm đúng một AuthUser cuối, bắt buộc là Admin. Sau khi ghi, firmware cũ không đọc được bản mở rộng. Không hạ phiên bản. Ghi dở có CRC sai trở về bản A/B còn hợp lệ. Lỗi đọc hoặc dữ liệu sai cấu trúc với CRC đúng chặn ghi và giữ LAN tắt. Nếu mất phản hồi, kiểm tra `net` sau khởi động lại trước khi thử lại. Không xóa NVS.
