"""Nạp hàng loạt nhân viên + ảnh khuôn mặt từ thư mục sang ESP32-S3 qua Wi-Fi.

Không cần train lại model AI, không cần build lại firmware!
Chính ESP32-S3 sẽ trích vector INT8 bằng face.espdl (v0.2.0-Full) và lưu vào Flash SPIFFS.

Cách dùng:
    python tools/batch_upload.py --ip 192.168.1.100 --dir batch_import
"""

from __future__ import annotations

import argparse
import csv
import json
import sys
import urllib.parse
import urllib.request
from pathlib import Path

IMAGE_EXTS = {".jpg", ".jpeg", ".png", ".webp", ".bmp"}


def load_image_as_rgb565_be(path: Path, width: int = 320, height: int = 240) -> bytes:
    """Đọc ảnh (hỗ trợ tên file tiếng Việt) -> letterbox 320x240 -> RGB565 big-endian."""
    try:
        from PIL import Image, ImageOps
        import numpy as np

        with Image.open(path) as im:
            im = ImageOps.exif_transpose(im).convert("RGB")
            scale = min(width / im.width, height / im.height)
            nw, nh = max(1, round(im.width * scale)), max(1, round(im.height * scale))
            resized = im.resize((nw, nh), Image.Resampling.BILINEAR)
            canvas = Image.new("RGB", (width, height), (0, 0, 0))
            canvas.paste(resized, ((width - nw) // 2, (height - nh) // 2))
            arr = np.asarray(canvas, dtype=np.uint16)
    except ImportError:
        import cv2
        import numpy as np

        raw = np.fromfile(str(path), dtype=np.uint8)
        bgr = cv2.imdecode(raw, cv2.IMREAD_COLOR)
        if bgr is None:
            raise RuntimeError(f"Không đọc được ảnh {path}")
        rgb = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)
        ih, iw = rgb.shape[:2]
        scale = min(width / iw, height / ih)
        nw, nh = max(1, round(iw * scale)), max(1, round(ih * scale))
        resized = cv2.resize(rgb, (nw, nh), interpolation=cv2.INTER_LINEAR)
        canvas = np.zeros((height, width, 3), dtype=np.uint8)
        y0, x0 = (height - nh) // 2, (width - nw) // 2
        canvas[y0 : y0 + nh, x0 : x0 + nw] = resized
        arr = canvas.astype(np.uint16)

    rgb565 = ((arr[:, :, 0] & 0xF8) << 8) | ((arr[:, :, 1] & 0xFC) << 3) | (arr[:, :, 2] >> 3)
    return rgb565.astype(">u2").tobytes()


def load_csv_metadata(csv_path: Path) -> dict[str, tuple[str, str]]:
    meta: dict[str, tuple[str, str]] = {}
    if not csv_path.exists():
        return meta
    with csv_path.open("r", encoding="utf-8-sig", newline="") as f:
        for row in csv.reader(f):
            if not row or not row[0].strip():
                continue
            eid = row[0].strip()
            if eid.lower() in ("employee_id", "id"):
                continue
            name = row[1].strip() if len(row) > 1 and row[1].strip() else eid
            dept = row[2].strip() if len(row) > 2 and row[2].strip() else "General"
            meta[eid] = (name, dept)
    return meta


def collect_people_photos(root_dir: Path) -> dict[str, list[Path]]:
    grouped: dict[str, list[Path]] = {}
    for item in sorted(root_dir.iterdir()):
        if item.is_file() and item.suffix.lower() in IMAGE_EXTS:
            grouped.setdefault(item.stem.strip(), []).append(item)
        elif item.is_dir():
            imgs = sorted(p for p in item.iterdir() if p.is_file() and p.suffix.lower() in IMAGE_EXTS)
            if imgs:
                grouped.setdefault(item.name.strip(), []).extend(imgs[:3])
    return grouped


def main() -> None:
    parser = argparse.ArgumentParser(description="Nạp hàng loạt ảnh nhân viên sang ESP32-S3 qua Wi-Fi.")
    parser.add_argument("--ip", required=True, help="Địa chỉ IP của ESP32-S3 (ví dụ: 192.168.1.100)")
    parser.add_argument("--dir", default="batch_import", help="Thư mục chứa ảnh và employees.csv")
    args = parser.parse_args()

    root = Path(args.dir)
    if not root.exists():
        print(f"[LỖI] Không tìm thấy thư mục: {root}")
        sys.exit(1)

    meta = load_csv_metadata(root / "employees.csv")
    grouped = collect_people_photos(root)
    if not grouped:
        print(f"[LỖI] Không tìm thấy ảnh (.jpg/.png) nào trong {root}")
        sys.exit(1)

    print(f"=== Bắt đầu nạp {len(grouped)} nhân viên sang http://{args.ip}/ ===")
    ok_people = 0
    for eid, photos in grouped.items():
        photos = photos[:3]
        name, dept = meta.get(eid, (eid, "General"))
        person_ok = False
        for idx, p in enumerate(photos):
            try:
                raw = load_image_as_rgb565_be(p)
                qs = urllib.parse.urlencode({
                    "id": eid,
                    "name": name,
                    "dept": dept,
                    "idx": str(idx),
                    "total": str(len(photos)),
                })
                url = f"http://{args.ip}/api/enroll_photo?{qs}"
                req = urllib.request.Request(
                    url,
                    data=raw,
                    method="POST",
                    headers={"Content-Type": "application/octet-stream"},
                )
                with urllib.request.urlopen(req, timeout=15) as resp:
                    result = json.loads(resp.read().decode("utf-8"))
                status = "OK" if result.get("ok") else "FAIL"
                print(f"  [{status}] {eid} ({name}) <- {p.name}: {result.get('message')}")
                if result.get("ok"):
                    person_ok = True
            except Exception as exc:
                print(f"  [ERR]  {eid} <- {p.name}: {exc}")
        if person_ok:
            ok_people += 1

    print(f"=== Hoàn tất: {ok_people}/{len(grouped)} nhân viên đã lưu vào ESP32-S3! ===")


if __name__ == "__main__":
    main()
