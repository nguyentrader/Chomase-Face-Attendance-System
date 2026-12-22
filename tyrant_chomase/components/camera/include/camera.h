#ifndef CAMERA_H
#define CAMERA_H

#include <stdbool.h>

#include "esp_err.h"
#include "esp_camera.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize OV3660/OV2640 camera on ESP32-S3 N16R8.
 *
 * Configuration:
 * - DVP 8-bit (Freenove ESP32-S3 CAM pinout)
 * - QVGA 320x240 RGB565 (optimal for Face Detection + LCD preview)
 * - 2 framebuffers in Octal PSRAM (CAMERA_GRAB_LATEST)
 * - OV3660 orientation: vflip=1, hmirror=1 (selfie/mirror view)
 */
esp_err_t camera_init(void);

/**
 * @brief Capture one camera frame.
 *
 * @param frame Output pointer to the captured frame.
 *              The caller must release it using camera_release_frame().
 */
esp_err_t camera_capture(camera_fb_t **frame);

/**
 * @brief Return a captured frame to the camera driver.
 *
 * @param frame Frame returned by camera_capture().
 */
void camera_release_frame(camera_fb_t *frame);

/**
 * @brief Check whether camera initialization succeeded.
 */
bool camera_is_initialized(void);

#ifdef __cplusplus
}
#endif

#endif
