# CHOMASE Firmware — Hệ thống Chấm công Khuôn mặt AIoT (ESP32-S3)

Hệ thống chấm công nhận diện khuôn mặt chạy trực tiếp trên vi điều khiển **ESP32-S3 N16R8** (`16MB Flash + 8MB Octal PSRAM + Camera OV3660/OV2640 + LCD ST7789 240×320`), tích hợp giao diện Web quản trị và đồng bộ Webhook.

## Kiến trúc 10 Components
1. `common/`: Kiểu dữ liệu dùng chung (`employee_t`, `attendance_record_t`, cấu hình `UTC+7`).
2. `storage/`: Lưu trữ bền vững trên Flash SPIFFS (`/spiffs/employees.bin`, `/spiffs/attendance.bin`) với bộ đệm trong **PSRAM**.
3. `rtc/`: Đồng hồ thời gian thực `UTC+7` (tự cập nhật qua Internet SNTP + chạy ổn định cả khi offline).
4. `employee/`: Quản lý hồ sơ nhân viên (`ID`, `Họ tên`, `Phòng ban`, `is_active`).
5. `attendance/`: Nghiệp vụ chấm công tự động đảo chiều **`CHECK-IN` / `CHECK-OUT`**.
6. `network/`: Kết nối Wi-Fi 2.4 GHz (lưu cấu hình vào NVS qua Serial CLI) + chế độ tự phát SoftAP (`CHOMASE_AP`).
7. `sync/`:
   - Đồng bộ giờ Việt Nam qua `SNTP`.
   - **Web Dashboard tích hợp (`http://<ESP32_IP>/`)**: xem bảng chấm công trực tiếp, tải **Excel (`.csv`)**, chỉnh sửa/khóa/xóa nhân viên, đăng ký khuôn mặt bằng **Camera 3 ảnh**, **tải 1–3 ảnh từ máy**, hoặc **nạp hàng loạt từ thư mục** (không cần training lại AI).
   - **Đồng bộ Webhook HTTP POST JSON** lên Web Server ngoài.
8. `camera/`: Driver OV3660/OV2640 (`QVGA 320×240 RGB565`, Internal SRAM DMA chống xé hình).
9. `display/`: Driver LCD ST7789 `240×320` vẽ khung mặt không nhấp nháy, đồng hồ sống, trạng thái `IN / OUT` và địa chỉ IP Web.
10. `face_ai/`: `HumanFaceDetect` (MSR+MNP) + `QualityGate` + `Umeyama 112×112` + `face.espdl` (`v0.2.0-Full` INT8, ~455 ms/lượt).

## Yêu cầu phần cứng & Sơ đồ chân
- **Board:** ESP32-S3 N16R8 (`16MB Flash DIO + 8MB Octal PSRAM`).
- **Camera DVP (Freenove ESP32-S3 CAM):** `XCLK=15, SIOD=4, SIOC=5, VSYNC=6, HREF=7, PCLK=13, D0..D7=11,9,8,10,12,18,17,16`.
- **LCD ST7789 SPI (240×320):** `SCK=21, MOSI=47, MISO=14, CS=41, DC=42, RST=1, BL=2`.

## Build & Nạp (ESP-IDF >= v5.3)
```powershell
idf.py set-target esp32s3
idf.py build
idf.py -p <COM_PORT> flash monitor
```

## Lệnh Serial Monitor (`115200 baud`)
- `scan` : Quét danh sách Wi-Fi 2.4 GHz xung quanh.
- `wifi <SSID> <Password>` *(hoặc `wifi <SSID>|<Password>` nếu tên Wi-Fi có dấu cách)* : Kết nối & lưu Wi-Fi vào NVS.
- `wifi ap` : Tự phát Wi-Fi `CHOMASE_AP` (mật khẩu `12345678`) → mở `http://192.168.4.1/`.
- `enroll <ID>|<Ho Ten>|<Phong Ban>` *(hoặc `enroll <ID>`)* : Đăng ký nhân viên & chụp 3 ảnh mặt không cần train lại.
- `logs` : Xem 10 lượt chấm công `IN/OUT` gần nhất.
- `server <http://...>` : Cấu hình URL Webhook ngoài (`server off` để tắt).
- `sync` / `list` / `delete <ID>` / `clear` / `profile` / `mem`.

## Nạp hàng loạt ảnh nhân viên
Xem hướng dẫn trong `batch_import/README.md` (hỗ trợ chọn nguyên thư mục ngay trên Web Dashboard hoặc chạy `python tools/batch_upload.py --ip <ESP32_IP> --dir batch_import`).

## Lưu ý bản quyền mô hình AI
Mô hình trích đặc trưng `components/face_ai/models/face.espdl` được nén từ trọng số nền MobileFaceNet (InsightFace `buffalo_s`), chỉ sử dụng cho mục đích học tập và nghiên cứu phi thương mại.
