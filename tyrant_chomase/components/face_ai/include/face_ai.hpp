#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "face_db_flash.hpp"
#include "quality_gate.hpp"

namespace dl {
class Model;
}
class HumanFaceDetect;

namespace tyrant_ai {

struct FaceAiResult {
    bool face_detected = false;
    int box_x1 = 0;
    int box_y1 = 0;
    int box_x2 = 0;
    int box_y2 = 0;

    bool quality_passed = false;
    const char *quality_reject_reason = "";

    /* Enrollment state (when enrolling a new person without retraining) */
    bool enrolling = false;
    bool enroll_completed = false;
    int enroll_progress = 0;
    int enroll_target = 0;
    std::string enroll_name;

    /* Recognition decision (when not enrolling and !detect_only) */
    bool detect_only = false;
    bool recognized = false;
    std::string label;
    float score = -1.0f;

    /* Timing metrics (ms) */
    float det_ms = 0.0f;
    float align_ms = 0.0f;
    float infer_ms = 0.0f;
    float total_ms = 0.0f;
};

/**
 * @brief Zero-copy RGB565BE Face Detection + Alignment + 16-byte aligned MobileFaceNet INT8
 *        (v0.2.0-Full) + SPIFFS Face Gallery engine for ESP32-S3.
 */
class FaceAiEngine {
public:
    FaceAiEngine() = default;
    ~FaceAiEngine();

    bool init(bool run_self_test = true);

    /**
     * @brief Run pipeline directly on an RGB565 (big-endian) camera frame.
     * @param detect_only If true, runs only HumanFaceDetect (~40ms) for smooth
     *                    bounding-box tracking during attendance cooldown, skipping face.espdl.
     */
    FaceAiResult process_rgb565_frame(
        const uint8_t *rgb565_buf,
        int width,
        int height,
        bool detect_only = false
    );

    /* Profile management (no retraining required) */
    void start_enroll(const std::string &name, int target_samples = 3);
    void cancel_enroll();
    bool is_enrolling() const { return enrolling_; }
    const std::string &enroll_name() const { return enroll_name_; }

    /**
     * @brief Extract embedding directly from an uploaded RGB565 (big-endian) photo
     *        and save to SPIFFS gallery (supports 1..N uploaded photos averaged together).
     */
    bool enroll_from_rgb565_frame(
        const std::string &name,
        const uint8_t *rgb565_buf,
        int width,
        int height,
        bool reset_samples,
        bool finalize,
        std::string &out_msg
    );

    bool delete_person(const std::string &name);
    void clear_gallery();
    void list_people() const;
    size_t gallery_size() const { return gallery_.size(); }
    std::vector<std::string> get_enrolled_names() const;

    /* Tuning & diagnostics */
    void set_threshold(float thr) { threshold_ = thr; }
    float threshold() const { return threshold_; }
    void set_quality_config(const face_s3::QualityGateConfig &cfg) { quality_cfg_ = cfg; }
    const face_s3::QualityGateConfig &quality_config() const { return quality_cfg_; }

    void profile() const;
    static void print_memory_usage();

private:
    bool init_spiffs();
    bool run_embedding_rgb565_be(
        const uint8_t *frame_rgb565_be,
        int width,
        int height,
        const float landmarks[5][2],
        float out_emb[face_s3::EMBEDDING_DIM],
        int64_t *align_us_out,
        int64_t *infer_us_out
    );

    dl::Model *model_ = nullptr;
    HumanFaceDetect *detector_ = nullptr;

    face_s3::FaceGallery gallery_;
    face_s3::QualityGateConfig quality_cfg_{};
    float threshold_ = face_s3::DEFAULT_INT8_THRESHOLD;  // 0.3830f

    bool spiffs_ready_ = false;
    bool initialized_ = false;

    bool enrolling_ = false;
    int enroll_target_ = 3;
    std::string enroll_name_;
    std::vector<std::vector<float>> enroll_samples_;
    std::vector<std::vector<float>> upload_samples_;
};

}  // namespace tyrant_ai
