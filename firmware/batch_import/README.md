# Hướng dẫn Nạp Hàng Loạt Nhân viên & Ảnh Khuôn mặt

Bạn chuẩn bị dữ liệu trong chính thư mục `batch_import/` này theo 1 trong 2 cách (có thể trộn lẫn cả 2):

```text
batch_import/
├── employees.csv        # Thông tin đầy đủ: employee_id,name,department
├── NV01/                # Cách A: Nhiều ảnh (1–3 ảnh) cho 1 người (tên thư mục = employee_id)
│   ├── 1.jpg
│   ├── 2.jpg
│   └── 3.jpg
└── NV02.jpg             # Cách B: 1 ảnh duy nhất (tên file = employee_id)
```

## Cách 1: Nạp trực tiếp trên trình duyệt Web (Không cần cài Python!)
1. Mở trang Web của ESP32-S3 (`http://<IP_TREN_LCD>/`).
2. Ở khung **Đăng ký Nhân viên & Khuôn mặt**, chọn radio **"Nạp hàng loạt từ thư mục"**.
3. Chọn thư mục `batch_import/` → bấm **"Bắt đầu Nạp Hàng Loạt lên ESP32-S3"**.
4. Trình duyệt sẽ tự đọc `employees.csv`, thu gọn từng ảnh về `320×240 RGB565` và gửi lần lượt sang ESP32-S3 để trích đặc trưng AI (`v0.2.0-Full` INT8) và lưu thẳng vào Flash SPIFFS!

## Cách 2: Nạp bằng dòng lệnh Python (nếu muốn tự động hóa)
```powershell
python tools/batch_upload.py --ip 192.168.1.100 --dir batch_import
```
*(Hỗ trợ dùng sẵn `Pillow` hoặc `opencv-python` để resize ảnh, gửi trực tiếp qua Wi-Fi vào API `/api/enroll_photo` của ESP32-S3.)*
