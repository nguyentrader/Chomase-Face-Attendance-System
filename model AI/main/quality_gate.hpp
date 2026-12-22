#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace face_s3 {

struct QualityGateConfig {
    int min_face_px = 48;            // Minimum face width/height in pixels
    float min_brightness = 35.0f;    // Mean luma [0..255] lower bound
    float max_brightness = 230.0f;   // Mean luma [0..255] upper bound
    float min_laplacian_var = 25.0f; // Blur threshold (higher = sharper)
    float max_yaw_ratio = 2.6f;      // Max ratio between left/right eye-to-nose horizontal distance
};

struct QualityGateResult {
    bool passed;
    const char *reject_reason;  // "" | "too_small" | "extreme_pose" | "too_dark" | "too_bright" | "too_blurry"
    float brightness;
    float laplacian_var;
    float yaw_ratio;
};

// Early-Exit Frame Quality Gate (zero heap allocations).
// Runs in < 1 ms on ESP32-S3 before invoking face.espdl to skip blurry/dark/extreme-pose frames.
inline QualityGateResult check_face_quality(
    const uint8_t *rgb888,
    int img_w,
    int img_h,
    int x1,
    int y1,
    int x2,
    int y2,
    const float landmarks[5][2],
    const QualityGateConfig &cfg = QualityGateConfig{}
) {
    x1 = std::max(0, std::min(x1, img_w - 1));
    y1 = std::max(0, std::min(y1, img_h - 1));
    x2 = std::max(x1 + 1, std::min(x2, img_w));
    y2 = std::max(y1 + 1, std::min(y2, img_h));

    int fw = x2 - x1;
    int fh = y2 - y1;
    if (fw < cfg.min_face_px || fh < cfg.min_face_px) {
        return {false, "too_small", 0.0f, 0.0f, 0.0f};
    }

    // Pose symmetry check using 5-point landmarks: left_eye(0), right_eye(1), nose(2)
    float dl = std::fabs(landmarks[2][0] - landmarks[0][0]);
    float dr = std::fabs(landmarks[1][0] - landmarks[2][0]);
    float dmin = std::max(1.0f, std::min(dl, dr));
    float dmax = std::max(dl, dr);
    float yaw_ratio = dmax / dmin;
    if (yaw_ratio > cfg.max_yaw_ratio) {
        return {false, "extreme_pose", 0.0f, 0.0f, yaw_ratio};
    }

    // Subsampled (stride=2) luma brightness & 4-neighbor Laplacian variance inside face ROI
    auto luma_at = [&](int x, int y) -> float {
        const uint8_t *p = rgb888 + (y * img_w + x) * 3;
        return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
    };

    double sum_y = 0.0;
    double sum_lap = 0.0;
    double sum_lap_sq = 0.0;
    int count = 0;

    for (int y = y1 + 1; y < y2 - 1; y += 2) {
        for (int x = x1 + 1; x < x2 - 1; x += 2) {
            float c = luma_at(x, y);
            float lap = -4.0f * c + luma_at(x - 1, y) + luma_at(x + 1, y) +
                        luma_at(x, y - 1) + luma_at(x, y + 1);
            sum_y += c;
            sum_lap += lap;
            sum_lap_sq += static_cast<double>(lap) * static_cast<double>(lap);
            ++count;
        }
    }

    if (count < 16) {
        return {false, "too_small", 0.0f, 0.0f, yaw_ratio};
    }

    float brightness = static_cast<float>(sum_y / count);
    float lap_var = static_cast<float>(sum_lap_sq / count);

    if (brightness < cfg.min_brightness) {
        return {false, "too_dark", brightness, lap_var, yaw_ratio};
    }
    if (brightness > cfg.max_brightness) {
        return {false, "too_bright", brightness, lap_var, yaw_ratio};
    }
    if (lap_var < cfg.min_laplacian_var) {
        return {false, "too_blurry", brightness, lap_var, yaw_ratio};
    }

    return {true, "", brightness, lap_var, yaw_ratio};
}

}  // namespace face_s3
