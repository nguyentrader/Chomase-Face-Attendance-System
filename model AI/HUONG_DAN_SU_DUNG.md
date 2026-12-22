# HƯỚNG DẪN SỬ DỤNG (NGẮN GỌN)

> **Cần có:** Board **ESP32-S3** (16MB Flash + 8MB PSRAM + camera OV2640).

---

## 1. Nạp chạy ngay (không cần cài ESP-IDF)

Nếu dùng **Freenove ESP32-S3-WROOM CAM** hoặc **ESP32-S3-EYE**, cắm USB vào máy tính rồi chạy đúng 1 lệnh:

```powershell
python -m esptool --chip esp32s3 -p <COM_PORT> -b 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x0 prebuilt_bin\bootloader.bin 0x8000 prebuilt_bin\partition-table.bin 0x10000 prebuilt_bin\esp32s3_face_attendance.bin
```
*(Thay `<COM_PORT>` bằng cổng COM thật, ví dụ `COM7`.)*

Sau đó mở Serial Monitor ở tốc độ **`115200 baud`** là camera tự nhận diện và in kết quả chấm công.

---

## 2. Đổi chân camera (nếu dùng board ESP32-S3 khác)

1. Mở `main/camera_pins.h`, giữ đúng 1 dòng `#define BOARD_...` khớp với board của bạn.
2. Nếu board dùng **Quad PSRAM** (không phải Octal), mở `sdkconfig.defaults` và đổi `CONFIG_SPIRAM_MODE_OCT=y` thành `CONFIG_SPIRAM_MODE_QUAD=y`.
3. Build và nạp bằng ESP-IDF (>= v5.3):
   ```powershell
   idf.py set-target esp32s3
   idf.py -p <COM_PORT> build flash monitor
   ```

---

## 3. Quản lý người trong danh sách

- **Cách 1 — Trực tiếp bằng camera (gõ vào Serial Monitor `115200 baud`):**
  - `enroll Nguyen Van A` : chụp 3 khung hình lưu vào Flash SPIFFS.
  - `list` : xem danh sách.
  - `delete Nguyen Van A` : xóa 1 người.
  - `clear` : xóa toàn bộ.
  - `profile` : xem RAM và tốc độ từng lớp AI.

- **Cách 2 — Từ ảnh trên PC (2 thư mục rõ ràng):**
  - Bỏ ảnh `<Tên người>.jpg` vào **`database_images/`**.
  - Bỏ ảnh cần test vào **`input_images/`**.
  - Chạy `python tools/attendance_tool.py` để test trên PC và cập nhật sẵn `main/enrolled_db_init.hpp` (sau đó `idf.py build flash`).
