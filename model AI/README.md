# Hệ thống chấm công khuôn mặt ESP32-S3 (`v0.2.0-Full`)

> **Phần cứng yêu cầu:** Board **ESP32-S3** có **16MB Flash + 8MB PSRAM + camera OV2640** (mặc định: Freenove ESP32-S3-WROOM CAM / ESP32-S3-EYE). **Không chạy được trên ESP32 thường.**

## Có gì trong thư mục này?
- **`database_images/`**: Ảnh người **có trong danh sách chấm công** (tên ảnh = tên người, ví dụ `Dang Khoa.jpg`).
- **`input_images/`**: Ảnh **đầu vào** để test nhận diện nhanh trên PC.
- **`prebuilt_bin/`**: Firmware ESP32-S3 đã build sẵn (kèm model mới `v0.2.0-Full`, tối ưu `face_align.hpp` nhanh 8×, đã nạp sẵn `Dang Khoa`) — **cắm mạch là nạp được ngay**.
- **`main/`**: Mã nguồn C++ ESP32-S3 + model `models/face.espdl` (`1.76 MiB`, INT8, `307.4M MACs`, độ chính xác `99.63%`).
- **`tools/attendance_tool.py`**: Script đồng bộ `database_images/` sang ESP32-S3 và chấm công thử `input_images/` trên PC.
- **`HUONG_DAN_SU_DUNG.md`**: Hướng dẫn ngắn gọn cách nạp và chạy.
- **`BAO_CAO_PHUONG_PHAP_TINYML_ESP32S3.md`**: Báo cáo chi tiết phương pháp nén model `v0.2.0-Full`.

## Chạy nhanh
- **Test / thêm người trên PC:** `python tools/attendance_tool.py`
- **Nạp ngay lên ESP32-S3 (xem chi tiết ở `HUONG_DAN_SU_DUNG.md`):**
  ```powershell
  python -m esptool --chip esp32s3 -p <COM_PORT> -b 460800 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x0 prebuilt_bin\bootloader.bin 0x8000 prebuilt_bin\partition-table.bin 0x10000 prebuilt_bin\esp32s3_face_attendance.bin
  ```
