#ifndef CAMERA_H
#define CAMERA_H

#include <stdbool.h>

#include "esp_err.h"
#include "esp_camera.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize OV3660 camera.
 *
 * Configuration:
 * - DVP 8-bit
 * - QVGA 320x240
 * - RGB565
 * - One framebuffer in PSRAM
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
