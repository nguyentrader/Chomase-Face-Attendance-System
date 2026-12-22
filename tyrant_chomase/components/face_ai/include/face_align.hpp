#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace face_s3 {

// ArcFace 112x112 canonical 5-point landmarks (image coords, viewer left -> right):
// 0: left_eye, 1: right_eye, 2: nose, 3: left_mouth, 4: right_mouth
static constexpr float ARCFACE_DST_112[5][2] = {
    {38.2946f, 51.6963f},
    {73.5318f, 51.5014f},
    {56.0252f, 71.7366f},
    {41.5493f, 92.3655f},
    {70.7299f, 92.2041f},
};

// Closed-form 2D similarity transform (Umeyama) mapping src (5,2) -> dst (5,2):
// M = [[a, -b, tx], [b, a, ty]]
inline bool estimate_similarity_transform(const float src[5][2], float M[6]) {
    double msx = 0.0, msy = 0.0, mdx = 0.0, mdy = 0.0;
    for (int i = 0; i < 5; ++i) {
        msx += src[i][0];
        msy += src[i][1];
        mdx += ARCFACE_DST_112[i][0];
        mdy += ARCFACE_DST_112[i][1];
    }
    msx *= 0.2;
    msy *= 0.2;
    mdx *= 0.2;
    mdy *= 0.2;

    double var_s = 0.0, num_a = 0.0, num_b = 0.0;
    for (int i = 0; i < 5; ++i) {
        double sx = src[i][0] - msx;
        double sy = src[i][1] - msy;
        double dx = ARCFACE_DST_112[i][0] - mdx;
        double dy = ARCFACE_DST_112[i][1] - mdy;
        var_s += sx * sx + sy * sy;
        num_a += sx * dx + sy * dy;
        num_b += sx * dy - sy * dx;
    }
    if (var_s < 1e-12) {
        return false;
    }

    double a = num_a / var_s;
    double b = num_b / var_s;
    double tx = mdx - (a * msx - b * msy);
    double ty = mdy - (b * msx + a * msy);

    M[0] = static_cast<float>(a);
    M[1] = static_cast<float>(-b);
    M[2] = static_cast<float>(tx);
    M[3] = static_cast<float>(b);
    M[4] = static_cast<float>(a);
    M[5] = static_cast<float>(ty);
    return true;
}

inline int8_t quantize_pixel_to_int8(float pixel_rgb, int input_exponent = -7) {
    // x_float = (pixel - 127.5) / 127.5
    // q = clip(round(x_float / 2^exp), -128, 127)
    const float inv_scale = std::ldexp(1.0f, -input_exponent);  // 2^(-(-7)) = 128.0f
    float val = ((pixel_rgb - 127.5f) / 127.5f) * inv_scale;
    int q = static_cast<int>(std::lroundf(val));
    if (q < -128) q = -128;
    if (q > 127) q = 127;
    return static_cast<int8_t>(q);
}

// Fast fixed-point (Q16 coords + Q8 bilinear weights + 256-entry quantization LUT)
// Warp an RGB888 frame (src_w x src_h) using 5 landmarks directly into
// an aligned 112x112x3 NHWC int8 tensor (37,632 bytes) ready for face.espdl.
// Uses bilinear interpolation and constant-0 border (matching cv2.warpAffine).
inline bool align_rgb888_to_nhwc_int8(
    const uint8_t *src_rgb,
    int src_w,
    int src_h,
    const float landmarks[5][2],
    int8_t *dst_nhwc_int8,
    int input_exponent = -7
) {
    float M[6];
    if (!estimate_similarity_transform(landmarks, M)) {
        return false;
    }

    // Invert M = [[a, -b, tx], [b, a, ty]]
    const double a = M[0];
    const double b = M[3];
    const double tx = M[2];
    const double ty = M[5];
    const double det = a * a + b * b;
    if (det < 1e-12) {
        return false;
    }

    // Precompute 256-entry uint8 -> int8 quantization LUT once per frame
    int8_t quant_lut[256];
    const float inv_scale = std::ldexp(1.0f, -input_exponent);  // 2^(-(-7)) = 128.0f
    const float k = inv_scale / 127.5f;
    for (int v = 0; v < 256; ++v) {
        int q = static_cast<int>(std::lroundf((static_cast<float>(v) - 127.5f) * k));
        if (q < -128) q = -128;
        if (q > 127) q = 127;
        quant_lut[v] = static_cast<int8_t>(q);
    }

    // Q16 fixed-point affine inverse increments
    constexpr int FP_SHIFT = 16;
    constexpr int FP_ONE = 1 << FP_SHIFT;
    constexpr int FP_MASK = FP_ONE - 1;
    const double scale_fp = static_cast<double>(FP_ONE) / det;

    const int32_t du_x = static_cast<int32_t>(std::llround(a * scale_fp));
    const int32_t du_y = static_cast<int32_t>(std::llround(-b * scale_fp));
    const int32_t dv_x = static_cast<int32_t>(std::llround(b * scale_fp));
    const int32_t dv_y = static_cast<int32_t>(std::llround(a * scale_fp));

    int32_t row_sx = static_cast<int32_t>(std::llround((-tx * a - ty * b) * scale_fp));
    int32_t row_sy = static_cast<int32_t>(std::llround((tx * b - ty * a) * scale_fp));

    const int src_stride = src_w * 3;
    const int max_x = src_w - 2;
    const int max_y = src_h - 2;
    const int8_t border_q = quant_lut[0];

    constexpr int OUT_W = 112;
    constexpr int OUT_H = 112;
    int8_t *out_px = dst_nhwc_int8;

    for (int dy = 0; dy < OUT_H; ++dy) {
        int32_t sx = row_sx;
        int32_t sy = row_sy;
        row_sx += dv_x;
        row_sy += dv_y;

        for (int dx = 0; dx < OUT_W; ++dx) {
            const int x0 = sx >> FP_SHIFT;
            const int y0 = sy >> FP_SHIFT;
            const int32_t fx8 = (sx & FP_MASK) >> 8;  // [0..255]
            const int32_t fy8 = (sy & FP_MASK) >> 8;  // [0..255]
            sx += du_x;
            sy += du_y;

            if (x0 >= 0 && y0 >= 0 && x0 <= max_x && y0 <= max_y) {
                const int32_t ifx8 = 256 - fx8;
                const int32_t ify8 = 256 - fy8;
                const int32_t w00 = ifx8 * ify8;
                const int32_t w10 = fx8 * ify8;
                const int32_t w01 = ifx8 * fy8;
                const int32_t w11 = fx8 * fy8;

                const uint8_t *p00 = src_rgb + y0 * src_stride + x0 * 3;
                const uint8_t *p01 = p00 + src_stride;

                int r = (p00[0] * w00 + p00[3] * w10 + p01[0] * w01 + p01[3] * w11 + 32768) >> 16;
                int g = (p00[1] * w00 + p00[4] * w10 + p01[1] * w01 + p01[4] * w11 + 32768) >> 16;
                int bl = (p00[2] * w00 + p00[5] * w10 + p01[2] * w01 + p01[5] * w11 + 32768) >> 16;
                out_px[0] = quant_lut[r];
                out_px[1] = quant_lut[g];
                out_px[2] = quant_lut[bl];
            } else if (x0 < -1 || y0 < -1 || x0 >= src_w || y0 >= src_h) {
                out_px[0] = border_q;
                out_px[1] = border_q;
                out_px[2] = border_q;
            } else {
                const int32_t ifx8 = 256 - fx8;
                const int32_t ify8 = 256 - fy8;
                const int32_t w00 = ifx8 * ify8;
                const int32_t w10 = fx8 * ify8;
                const int32_t w01 = ifx8 * fy8;
                const int32_t w11 = fx8 * fy8;
                const int x1 = x0 + 1;
                const int y1 = y0 + 1;
                const bool ok_x0 = (x0 >= 0 && x0 < src_w);
                const bool ok_x1 = (x1 >= 0 && x1 < src_w);
                const bool ok_y0 = (y0 >= 0 && y0 < src_h);
                const bool ok_y1 = (y1 >= 0 && y1 < src_h);
                for (int c = 0; c < 3; ++c) {
                    int v00 = (ok_x0 && ok_y0) ? src_rgb[y0 * src_stride + x0 * 3 + c] : 0;
                    int v10 = (ok_x1 && ok_y0) ? src_rgb[y0 * src_stride + x1 * 3 + c] : 0;
                    int v01 = (ok_x0 && ok_y1) ? src_rgb[y1 * src_stride + x0 * 3 + c] : 0;
                    int v11 = (ok_x1 && ok_y1) ? src_rgb[y1 * src_stride + x1 * 3 + c] : 0;
                    int v = (v00 * w00 + v10 * w10 + v01 * w01 + v11 * w11 + 32768) >> 16;
                    out_px[c] = quant_lut[v];
                }
            }
            out_px += 3;
        }
    }
    return true;
}

// Fast branchless bit-shift RGB565 (big-endian OV2640/OV3660) -> RGB888 (zero divisions).
inline void rgb565_be_to_rgb888(const uint8_t *src_565, uint8_t *dst_888, int num_pixels) {
    for (int i = 0; i < num_pixels; ++i) {
        uint32_t p = (static_cast<uint32_t>(src_565[2 * i]) << 8) | src_565[2 * i + 1];
        uint32_t r5 = (p >> 11) & 0x1F;
        uint32_t g6 = (p >> 5) & 0x3F;
        uint32_t b5 = p & 0x1F;
        dst_888[3 * i + 0] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
        dst_888[3 * i + 1] = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
        dst_888[3 * i + 2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
    }
}

inline void unpack_rgb565_be_pixel(const uint8_t *px_be, int &r, int &g, int &b) {
    uint32_t p = (static_cast<uint32_t>(px_be[0]) << 8) | px_be[1];
    uint32_t r5 = (p >> 11) & 0x1F;
    uint32_t g6 = (p >> 5) & 0x3F;
    uint32_t b5 = p & 0x1F;
    r = static_cast<int>((r5 << 3) | (r5 >> 2));
    g = static_cast<int>((g6 << 2) | (g6 >> 4));
    b = static_cast<int>((b5 << 3) | (b5 >> 2));
}

// Direct zero-buffer RGB565BE (src_w x src_h) -> 112x112x3 NHWC INT8 alignment.
// Eliminates full-frame RGB565->RGB888 conversion (~15 ms & 230 KB PSRAM saved).
inline bool align_rgb565_be_to_nhwc_int8(
    const uint8_t *src_565,
    int src_w,
    int src_h,
    const float landmarks[5][2],
    int8_t *dst_nhwc_int8,
    int input_exponent = -7
) {
    float M[6];
    if (!estimate_similarity_transform(landmarks, M)) {
        return false;
    }

    const double a = M[0];
    const double b = M[3];
    const double tx = M[2];
    const double ty = M[5];
    const double det = a * a + b * b;
    if (det < 1e-12) {
        return false;
    }

    int8_t quant_lut[256];
    const float inv_scale = std::ldexp(1.0f, -input_exponent);
    const float k = inv_scale / 127.5f;
    for (int v = 0; v < 256; ++v) {
        int q = static_cast<int>(std::lroundf((static_cast<float>(v) - 127.5f) * k));
        if (q < -128) q = -128;
        if (q > 127) q = 127;
        quant_lut[v] = static_cast<int8_t>(q);
    }

    constexpr int FP_SHIFT = 16;
    constexpr int FP_ONE = 1 << FP_SHIFT;
    constexpr int FP_MASK = FP_ONE - 1;
    const double scale_fp = static_cast<double>(FP_ONE) / det;

    const int32_t du_x = static_cast<int32_t>(std::llround(a * scale_fp));
    const int32_t du_y = static_cast<int32_t>(std::llround(-b * scale_fp));
    const int32_t dv_x = static_cast<int32_t>(std::llround(b * scale_fp));
    const int32_t dv_y = static_cast<int32_t>(std::llround(a * scale_fp));

    int32_t row_sx = static_cast<int32_t>(std::llround((-tx * a - ty * b) * scale_fp));
    int32_t row_sy = static_cast<int32_t>(std::llround((tx * b - ty * a) * scale_fp));

    const int src_stride = src_w * 2;
    const int max_x = src_w - 2;
    const int max_y = src_h - 2;
    const int8_t border_q = quant_lut[0];

    constexpr int OUT_W = 112;
    constexpr int OUT_H = 112;
    int8_t *out_px = dst_nhwc_int8;

    for (int dy = 0; dy < OUT_H; ++dy) {
        int32_t sx = row_sx;
        int32_t sy = row_sy;
        row_sx += dv_x;
        row_sy += dv_y;

        for (int dx = 0; dx < OUT_W; ++dx) {
            const int x0 = sx >> FP_SHIFT;
            const int y0 = sy >> FP_SHIFT;
            const int32_t fx8 = (sx & FP_MASK) >> 8;
            const int32_t fy8 = (sy & FP_MASK) >> 8;
            sx += du_x;
            sy += du_y;

            if (x0 >= 0 && y0 >= 0 && x0 <= max_x && y0 <= max_y) {
                const int32_t ifx8 = 256 - fx8;
                const int32_t ify8 = 256 - fy8;
                const int32_t w00 = ifx8 * ify8;
                const int32_t w10 = fx8 * ify8;
                const int32_t w01 = ifx8 * fy8;
                const int32_t w11 = fx8 * fy8;

                const uint8_t *p00 = src_565 + y0 * src_stride + x0 * 2;
                const uint8_t *p01 = p00 + src_stride;

                int r00, g00, b00, r10, g10, b10, r01, g01, b01, r11, g11, b11;
                unpack_rgb565_be_pixel(p00,     r00, g00, b00);
                unpack_rgb565_be_pixel(p00 + 2, r10, g10, b10);
                unpack_rgb565_be_pixel(p01,     r01, g01, b01);
                unpack_rgb565_be_pixel(p01 + 2, r11, g11, b11);

                int r = (r00 * w00 + r10 * w10 + r01 * w01 + r11 * w11 + 32768) >> 16;
                int g = (g00 * w00 + g10 * w10 + g01 * w01 + g11 * w11 + 32768) >> 16;
                int bl = (b00 * w00 + b10 * w10 + b01 * w01 + b11 * w11 + 32768) >> 16;
                out_px[0] = quant_lut[r];
                out_px[1] = quant_lut[g];
                out_px[2] = quant_lut[bl];
            } else if (x0 < -1 || y0 < -1 || x0 >= src_w || y0 >= src_h) {
                out_px[0] = border_q;
                out_px[1] = border_q;
                out_px[2] = border_q;
            } else {
                const int32_t ifx8 = 256 - fx8;
                const int32_t ify8 = 256 - fy8;
                const int32_t w00 = ifx8 * ify8;
                const int32_t w10 = fx8 * ify8;
                const int32_t w01 = ifx8 * fy8;
                const int32_t w11 = fx8 * fy8;
                const int x1 = x0 + 1;
                const int y1 = y0 + 1;
                const bool ok_x0 = (x0 >= 0 && x0 < src_w);
                const bool ok_x1 = (x1 >= 0 && x1 < src_w);
                const bool ok_y0 = (y0 >= 0 && y0 < src_h);
                const bool ok_y1 = (y1 >= 0 && y1 < src_h);

                int r00 = 0, g00 = 0, b00 = 0;
                int r10 = 0, g10 = 0, b10 = 0;
                int r01 = 0, g01 = 0, b01 = 0;
                int r11 = 0, g11 = 0, b11 = 0;
                if (ok_x0 && ok_y0) unpack_rgb565_be_pixel(src_565 + y0 * src_stride + x0 * 2, r00, g00, b00);
                if (ok_x1 && ok_y0) unpack_rgb565_be_pixel(src_565 + y0 * src_stride + x1 * 2, r10, g10, b10);
                if (ok_x0 && ok_y1) unpack_rgb565_be_pixel(src_565 + y1 * src_stride + x0 * 2, r01, g01, b01);
                if (ok_x1 && ok_y1) unpack_rgb565_be_pixel(src_565 + y1 * src_stride + x1 * 2, r11, g11, b11);

                out_px[0] = quant_lut[(r00 * w00 + r10 * w10 + r01 * w01 + r11 * w11 + 32768) >> 16];
                out_px[1] = quant_lut[(g00 * w00 + g10 * w10 + g01 * w01 + g11 * w11 + 32768) >> 16];
                out_px[2] = quant_lut[(b00 * w00 + b10 * w10 + b01 * w01 + b11 * w11 + 32768) >> 16];
            }
            out_px += 3;
        }
    }
    return true;
}

}  // namespace face_s3
