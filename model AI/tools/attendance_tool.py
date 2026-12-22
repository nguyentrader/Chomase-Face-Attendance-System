"""Công cụ chấm công & đồng bộ 2 thư mục (độc lập, không cần module ngoài).

Hai thư mục chính trong dự án:
  1. database_images/ : Lưu ảnh người CÓ TRONG DANH SÁCH chấm công.
                        - Đặt trực tiếp: database_images/Dang Khoa.jpg
                        - Hoặc nhiều ảnh: database_images/Dang Khoa/1.jpg, 2.jpg
  2. input_images/    : Lưu ảnh ĐẦU VÀO cần chấm công / nhận diện thử trên PC.

Chạy 1 lệnh duy nhất:
  python tools/attendance_tool.py

Tự động thực hiện:
  - Tải model InsightFace buffalo_s (det_500m.onnx + w600k_mbf.onnx) nếu chưa có.
  - Đọc database_images/ -> sinh main/enrolled_db_init.hpp cho firmware ESP32-S3.
  - Chấm công toàn bộ ảnh trong input_images/ so với database_images/ và xuất
    báo cáo ra màn hình + attendance_results.csv.
"""

from __future__ import annotations

import argparse
import csv
import io
import urllib.request
import zipfile
from pathlib import Path

import cv2
import numpy as np
import onnxruntime as ort

PROJ_DIR = Path(__file__).resolve().parent.parent

# === 2 THƯ MỤC CHÍNH ===
DATABASE_DIR = PROJ_DIR / "database_images"  # Folder 1: Ảnh người trong database (tên file = tên người)
INPUT_DIR = PROJ_DIR / "input_images"        # Folder 2: Ảnh đầu vào cần chấm công

MODELS_DIR = PROJ_DIR / "tools" / "models"
OUT_HPP_DEFAULT = PROJ_DIR / "main" / "enrolled_db_init.hpp"
OUT_CSV_DEFAULT = PROJ_DIR / "attendance_results.csv"

BUFFALO_S_URL = "https://github.com/deepinsight/insightface/releases/download/v0.7/buffalo_s.zip"
IMAGE_EXTS = {".jpg", ".jpeg", ".png", ".bmp", ".webp"}
UNKNOWN_TEXT = "Khong co trong danh sach"
TIE_EPS = 1e-7

# ArcFace 112x112 canonical 5-point landmarks (khớp chính xác main/face_align.hpp)
ARCFACE_DST_112 = np.array(
    [
        [38.2946, 51.6963],
        [73.5318, 51.5014],
        [56.0252, 71.7366],
        [41.5493, 92.3655],
        [70.7299, 92.2041],
    ],
    dtype=np.float32,
)


def ensure_models(models_dir: Path = MODELS_DIR) -> tuple[Path, Path]:
    """Tải det_500m.onnx và w600k_mbf.onnx từ InsightFace buffalo_s nếu chưa có."""
    models_dir.mkdir(parents=True, exist_ok=True)
    det_path = models_dir / "det_500m.onnx"
    rec_path = models_dir / "w600k_mbf.onnx"
    if det_path.exists() and rec_path.exists():
        return det_path, rec_path

    print(f"[MODEL] Đang tải InsightFace buffalo_s từ {BUFFALO_S_URL} ...")
    with urllib.request.urlopen(BUFFALO_S_URL, timeout=120) as resp:
        data = resp.read()

    with zipfile.ZipFile(io.BytesIO(data)) as zf:
        for member in zf.namelist():
            fname = Path(member).name
            if fname in ("det_500m.onnx", "w600k_mbf.onnx"):
                (models_dir / fname).write_bytes(zf.read(member))
                print(f"[MODEL] Đã giải nén {models_dir / fname}")

    if not (det_path.exists() and rec_path.exists()):
        raise RuntimeError("Không tìm thấy det_500m.onnx / w600k_mbf.onnx trong buffalo_s.zip")
    return det_path, rec_path


def estimate_similarity_transform(src: np.ndarray) -> np.ndarray | None:
    """Umeyama 2D similarity transform (khớp chính xác main/face_align.hpp)."""
    src64 = src.astype(np.float64)
    dst64 = ARCFACE_DST_112.astype(np.float64)
    ms = src64.mean(axis=0)
    md = dst64.mean(axis=0)
    sc = src64 - ms
    dc = dst64 - md
    var_s = float(np.sum(sc[:, 0] ** 2 + sc[:, 1] ** 2))
    if var_s < 1e-12:
        return None
    a = float(np.sum(sc[:, 0] * dc[:, 0] + sc[:, 1] * dc[:, 1])) / var_s
    b = float(np.sum(sc[:, 0] * dc[:, 1] - sc[:, 1] * dc[:, 0])) / var_s
    tx = md[0] - (a * ms[0] - b * ms[1])
    ty = md[1] - (b * ms[0] + a * ms[1])
    return np.array([[a, -b, tx], [b, a, ty]], dtype=np.float32)


def align_face_112(img_bgr: np.ndarray, kps: np.ndarray) -> np.ndarray | None:
    """Căn chỉnh khuôn mặt 112x112 RGB giống hệt ESP32-S3."""
    M = estimate_similarity_transform(kps)
    if M is None:
        return None
    img_rgb = cv2.cvtColor(img_bgr, cv2.COLOR_BGR2RGB)
    return cv2.warpAffine(
        img_rgb,
        M,
        (112, 112),
        flags=cv2.INTER_LINEAR,
        borderMode=cv2.BORDER_CONSTANT,
        borderValue=(0, 0, 0),
    )


def nms_boxes(boxes: np.ndarray, scores: np.ndarray, iou_thr: float = 0.4) -> list[int]:
    x1, y1, x2, y2 = boxes[:, 0], boxes[:, 1], boxes[:, 2], boxes[:, 3]
    areas = np.maximum(0.0, x2 - x1 + 1.0) * np.maximum(0.0, y2 - y1 + 1.0)
    order = scores.argsort()[::-1]
    keep: list[int] = []
    while order.size > 0:
        i = int(order[0])
        keep.append(i)
        xx1 = np.maximum(x1[i], x1[order[1:]])
        yy1 = np.maximum(y1[i], y1[order[1:]])
        xx2 = np.minimum(x2[i], x2[order[1:]])
        yy2 = np.minimum(y2[i], y2[order[1:]])
        w = np.maximum(0.0, xx2 - xx1 + 1.0)
        h = np.maximum(0.0, yy2 - yy1 + 1.0)
        inter = w * h
        ovr = inter / np.maximum(areas[i] + areas[order[1:]] - inter, 1e-6)
        order = order[np.where(ovr <= iou_thr)[0] + 1]
    return keep


class FaceEngine:
    """Engine phát hiện mặt (SCRFD det_500m) + trích xuất vector 512 chiều (w600k_mbf)."""

    def __init__(self, models_dir: Path = MODELS_DIR) -> None:
        det_path, rec_path = ensure_models(models_dir)
        providers = ["CPUExecutionProvider"]
        self.det_sess = ort.InferenceSession(str(det_path), providers=providers)
        self.rec_sess = ort.InferenceSession(str(rec_path), providers=providers)
        self.det_input = self.det_sess.get_inputs()[0].name
        self.rec_input = self.rec_sess.get_inputs()[0].name
        self.det_size = (640, 640)

    def detect(self, img_bgr: np.ndarray, det_thresh: float = 0.5) -> list[tuple[np.ndarray, float, np.ndarray]]:
        h, w = img_bgr.shape[:2]
        in_w, in_h = self.det_size
        scale = min(in_w / float(w), in_h / float(h))
        new_w, new_h = int(round(w * scale)), int(round(h * scale))
        resized = cv2.resize(img_bgr, (new_w, new_h), interpolation=cv2.INTER_LINEAR)
        canvas = np.zeros((in_h, in_w, 3), dtype=np.uint8)
        canvas[:new_h, :new_w] = resized

        blob = cv2.cvtColor(canvas, cv2.COLOR_BGR2RGB).astype(np.float32)
        blob = (blob - 127.5) / 128.0
        blob = np.transpose(blob, (2, 0, 1))[None, ...]

        outputs = self.det_sess.run(None, {self.det_input: blob})
        fmc = 3
        strides = [8, 16, 32]
        num_anchors = 2

        all_boxes, all_scores, all_kps = [], [], []
        for idx, stride in enumerate(strides):
            scores = outputs[idx].reshape(-1)
            bbox_preds = outputs[idx + fmc].reshape(-1, 4) * stride
            kps_preds = outputs[idx + fmc * 2].reshape(-1, 10) * stride

            fh, fw = in_h // stride, in_w // stride
            gy, gx = np.mgrid[:fh, :fw]
            centers = np.stack([gx, gy], axis=-1).reshape(-1, 2).astype(np.float32) * stride
            centers = np.repeat(centers, num_anchors, axis=0)

            keep_idx = np.where(scores >= det_thresh)[0]
            if keep_idx.size == 0:
                continue

            c = centers[keep_idx]
            b = bbox_preds[keep_idx]
            k = kps_preds[keep_idx]

            x1 = c[:, 0] - b[:, 0]
            y1 = c[:, 1] - b[:, 1]
            x2 = c[:, 0] + b[:, 2]
            y2 = c[:, 1] + b[:, 3]
            boxes = np.stack([x1, y1, x2, y2], axis=-1) / scale

            kps = np.empty((keep_idx.size, 5, 2), dtype=np.float32)
            for j in range(5):
                kps[:, j, 0] = (c[:, 0] + k[:, 2 * j]) / scale
                kps[:, j, 1] = (c[:, 1] + k[:, 2 * j + 1]) / scale

            all_boxes.append(boxes)
            all_scores.append(scores[keep_idx])
            all_kps.append(kps)

        if not all_boxes:
            return []

        boxes_cat = np.concatenate(all_boxes, axis=0)
        scores_cat = np.concatenate(all_scores, axis=0)
        kps_cat = np.concatenate(all_kps, axis=0)

        keep = nms_boxes(boxes_cat, scores_cat, iou_thr=0.4)
        return [(boxes_cat[i], float(scores_cat[i]), kps_cat[i]) for i in keep]

    def extract_largest_face(
        self, img_bgr: np.ndarray, det_thresh: float = 0.5
    ) -> tuple[np.ndarray, np.ndarray, np.ndarray] | None:
        dets = self.detect(img_bgr, det_thresh=det_thresh)
        if not dets:
            return None
        dets.sort(key=lambda item: (item[0][2] - item[0][0]) * (item[0][3] - item[0][1]), reverse=True)
        box, _score, kps = dets[0]
        aligned_rgb = align_face_112(img_bgr, kps)
        if aligned_rgb is None:
            return None

        inp = ((aligned_rgb.astype(np.float32) - 127.5) / 127.5).transpose(2, 0, 1)[None, ...]
        emb = self.rec_sess.run(None, {self.rec_input: inp})[0].reshape(-1).astype(np.float32)
        norm = float(np.linalg.norm(emb))
        if not np.isfinite(norm) or norm <= 1e-12:
            return None
        emb = emb / norm
        return box, kps, emb


def imread_unicode(path: Path) -> np.ndarray | None:
    """Đọc ảnh hỗ trợ tên file tiếng Việt có dấu trên Windows."""
    raw = np.fromfile(str(path), dtype=np.uint8)
    if raw.size == 0:
        return None
    return cv2.imdecode(raw, cv2.IMREAD_COLOR)


def collect_database_images(db_dir: Path) -> dict[str, list[Path]]:
    """Gom ảnh trong database_images/ theo tên người (tên file hoặc tên thư mục con)."""
    grouped: dict[str, list[Path]] = {}
    if not db_dir.exists():
        return grouped

    for item in sorted(db_dir.iterdir()):
        if item.is_file() and item.suffix.lower() in IMAGE_EXTS:
            grouped.setdefault(item.stem, []).append(item)
        elif item.is_dir():
            imgs = sorted(p for p in item.iterdir() if p.is_file() and p.suffix.lower() in IMAGE_EXTS)
            if imgs:
                grouped.setdefault(item.name, []).extend(imgs)
    return grouped


def write_enrolled_header(out_hpp: Path, people_templates: list[tuple[str, np.ndarray]]) -> None:
    lines = [
        "#pragma once",
        "",
        "// Tự động sinh bởi tools/attendance_tool.py từ thư mục database_images/.",
        '#include "face_db_flash.hpp"',
        "",
        "namespace face_s3 {",
        "",
        "struct PreloadedPerson {",
        "    const char *name;",
        "    float embedding[EMBEDDING_DIM];",
        "};",
        "",
        f"static constexpr int PRELOADED_COUNT = {len(people_templates)};",
    ]
    if not people_templates:
        lines.append('static const PreloadedPerson PRELOADED_PEOPLE[1] = {{"", {0.0f}}};')
    else:
        lines.append(f"static const PreloadedPerson PRELOADED_PEOPLE[{len(people_templates)}] = {{")
        for name, emb in people_templates:
            safe_name = name.replace("\\", "\\\\").replace('"', '\\"')
            vals = ", ".join(f"{float(v):.6f}f" for v in emb.tolist())
            lines.append(f'    {{"{safe_name}", {{{vals}}}}},')
        lines.append("};")

    lines.extend(
        [
            "",
            "inline void load_preloaded_people(FaceGallery &gallery) {",
            "    for (int i = 0; i < PRELOADED_COUNT; ++i) {",
            "        gallery.upsert(PRELOADED_PEOPLE[i].name, PRELOADED_PEOPLE[i].embedding);",
            "    }",
            "}",
            "",
            "}  // namespace face_s3",
            "",
        ]
    )
    out_hpp.write_text("\n".join(lines), encoding="utf-8")


def match_embedding(
    query_emb: np.ndarray, templates: list[tuple[str, np.ndarray]], threshold: float
) -> tuple[bool, str, float, str]:
    if not templates:
        return False, UNKNOWN_TEXT, -1.0, "empty_gallery"

    scores = [float(np.dot(query_emb, emb)) for _, emb in templates]
    order = np.argsort(scores)[::-1]
    best_idx = int(order[0])
    best_score = scores[best_idx]
    second_score = scores[int(order[1])] if len(scores) > 1 else -2.0

    if len(scores) > 1 and abs(best_score - second_score) <= TIE_EPS:
        return False, UNKNOWN_TEXT, best_score, "tie"
    if best_score < threshold:
        return False, UNKNOWN_TEXT, best_score, "below_threshold"
    return True, templates[best_idx][0], best_score, ""


def main() -> None:
    parser = argparse.ArgumentParser(
        description="Đồng bộ database_images/ sang ESP32-S3 và chấm công ảnh trong input_images/."
    )
    parser.add_argument("--db-dir", type=str, default=str(DATABASE_DIR), help="Folder 1: ảnh database (tên ảnh = tên người)")
    parser.add_argument("--input-dir", type=str, default=str(INPUT_DIR), help="Folder 2: ảnh đầu vào cần chấm công")
    parser.add_argument("--out-hpp", type=str, default=str(OUT_HPP_DEFAULT), help="File header sinh cho ESP32-S3")
    parser.add_argument("--out-csv", type=str, default=str(OUT_CSV_DEFAULT), help="File CSV lưu kết quả chấm công")
    parser.add_argument("--threshold", type=float, default=0.465, help="Ngưỡng cosine FP32 trên PC (mặc định 0.465)")
    parser.add_argument("--det-thresh", type=float, default=0.5, help="Ngưỡng phát hiện mặt")
    args = parser.parse_args()

    db_dir = Path(args.db_dir)
    input_dir = Path(args.input_dir)
    db_dir.mkdir(parents=True, exist_ok=True)
    input_dir.mkdir(parents=True, exist_ok=True)

    engine = FaceEngine()

    # 1. Đọc Folder 1: database_images/
    print(f"\n=== [1/2] ĐỌC DATABASE TỪ: {db_dir} ===")
    grouped = collect_database_images(db_dir)
    templates: list[tuple[str, np.ndarray]] = []

    for name, paths in grouped.items():
        embs = []
        for p in paths:
            img = imread_unicode(p)
            if img is None:
                print(f"  [LOI DOC ANH] {p.name}")
                continue
            res = engine.extract_largest_face(img, det_thresh=args.det_thresh)
            if res is None:
                print(f"  [BO QUA] Khong thay mat trong {p.name}")
                continue
            embs.append(res[2])
            print(f"  [OK] '{name}' <- {p.name}")
        if embs:
            mean_v = np.mean(np.stack(embs, axis=0), axis=0)
            norm = float(np.linalg.norm(mean_v))
            if norm > 1e-12:
                templates.append((name, (mean_v / norm).astype(np.float32)))

    out_hpp = Path(args.out_hpp)
    write_enrolled_header(out_hpp, templates)
    print(f"--> Da dong bo {len(templates)} nguoi vao {out_hpp}")

    # 2. Đọc Folder 2: input_images/
    print(f"\n=== [2/2] CHAM CONG ANH DAU VAO TU: {input_dir} (threshold={args.threshold:.3f}) ===")
    input_files = sorted(p for p in input_dir.iterdir() if p.is_file() and p.suffix.lower() in IMAGE_EXTS)
    rows = []

    if not input_files:
        print("  (Chua co anh nao trong input_images/)")
    for p in input_files:
        img = imread_unicode(p)
        if img is None:
            print(f"  [LOI] {p.name} -> Khong doc duoc anh")
            rows.append([p.name, "ERROR", "", "0.0000", "read_failed"])
            continue
        res = engine.extract_largest_face(img, det_thresh=args.det_thresh)
        if res is None:
            print(f"  [CHAM CONG] {p.name} -> Khong phat hien khuon mat")
            rows.append([p.name, "NO_FACE", UNKNOWN_TEXT, "0.0000", "no_face"])
            continue
        ok, label, score, reason = match_embedding(res[2], templates, args.threshold)
        status = "MATCH" if ok else "UNKNOWN"
        print(f"  [CHAM CONG] {p.name} -> {label} | cosine={score:.4f} | status={status}")
        rows.append([p.name, status, label, f"{score:.4f}", reason])

    out_csv = Path(args.out_csv)
    with out_csv.open("w", newline="", encoding="utf-8-sig") as f:
        writer = csv.writer(f)
        writer.writerow(["input_file", "status", "matched_name", "cosine_score", "reason"])
        writer.writerows(rows)
    print(f"--> Da luu bao cao vao {out_csv}")


if __name__ == "__main__":
    main()
