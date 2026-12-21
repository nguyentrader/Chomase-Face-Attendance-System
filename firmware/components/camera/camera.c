#include <stdbool.h>
#include <stddef.h>

#include "esp_log.h"
#include "esp_err.h"

#include "camera.h"

/* Log tag for camera module */
static const char *TAG = "CAMERA";

/* Camera initialization status */
static bool s_camera_initialized = false;

/* =========================================================
 * OV3660 PIN CONFIGURATION - ESP32-S3 N16R8
 *
 * DVP camera interface pin mapping.
 * PWDN and RESET pins are not controlled by GPIO.
 * ========================================================= */

#define CAM_PIN_XCLK       15

#define CAM_PIN_SIOD        4
#define CAM_PIN_SIOC        5

#define CAM_PIN_VSYNC       6
#define CAM_PIN_HREF        7
#define CAM_PIN_PCLK       13

#define CAM_PIN_D0         11
#define CAM_PIN_D1          9
#define CAM_PIN_D2          8
#define CAM_PIN_D3         10
#define CAM_PIN_D4         12
#define CAM_PIN_D5         18
#define CAM_PIN_D6         17
#define CAM_PIN_D7         16

#define CAM_PIN_PWDN       -1
#define CAM_PIN_RESET      -1

/* =========================================================
 * CAMERA CONFIGURATION
 * ========================================================= */

static const camera_config_t s_camera_config = {
    /* Camera power-down and reset control */
    .pin_pwdn       = CAM_PIN_PWDN,
    .pin_reset      = CAM_PIN_RESET,

    /* External clock output to camera sensor */
    .pin_xclk       = CAM_PIN_XCLK,

    /* SCCB interface for sensor configuration */
    .pin_sccb_sda   = CAM_PIN_SIOD,
    .pin_sccb_scl   = CAM_PIN_SIOC,

    /* 8-bit DVP image data bus */
    .pin_d0         = CAM_PIN_D0,
    .pin_d1         = CAM_PIN_D1,
    .pin_d2         = CAM_PIN_D2,
    .pin_d3         = CAM_PIN_D3,
    .pin_d4         = CAM_PIN_D4,
    .pin_d5         = CAM_PIN_D5,
    .pin_d6         = CAM_PIN_D6,
    .pin_d7         = CAM_PIN_D7,

    /* Image synchronization signals */
    .pin_vsync      = CAM_PIN_VSYNC,
    .pin_href       = CAM_PIN_HREF,
    .pin_pclk       = CAM_PIN_PCLK,

    /* Camera sensor clock frequency: 20 MHz */
    .xclk_freq_hz   = 20000000,

    /* LEDC timer and channel used to generate XCLK */
    .ledc_timer     = LEDC_TIMER_0,
    .ledc_channel   = LEDC_CHANNEL_0,

    /* RGB565 pixel format and HQVGA resolution (240x176) */
    .pixel_format   = PIXFORMAT_RGB565,
    .frame_size     = FRAMESIZE_HQVGA,

    /* JPEG quality setting; only applicable to JPEG format */
    .jpeg_quality   = 12,

    /* Use two framebuffers allocated in PSRAM */
    .fb_count       = 2,
    .fb_location    = CAMERA_FB_IN_PSRAM,

    /* Always acquire the latest available frame */
    .grab_mode      = CAMERA_GRAB_LATEST,

    /* I2C port used by the SCCB interface */
    .sccb_i2c_port  = 0,

    /* No additional JPEG buffer required for RGB565 */
    .jpeg_buffer_size = 0
};

/* =========================================================
 * CAMERA INITIALIZATION
 * ========================================================= */

/**
 * @brief Initialize the OV3660 camera sensor.
 *
 * Configures camera pins, resolution, pixel format,
 * and framebuffer settings using camera_config_t.
 *
 * @return ESP_OK if initialization succeeds.
 */
esp_err_t camera_init(void)
{
    /* Prevent multiple initialization */
    if (s_camera_initialized) {
        ESP_LOGW(TAG, "Camera already initialized");
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Initializing OV3660...");

    esp_err_t ret = esp_camera_init(&s_camera_config);

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Camera initialization failed: %s",
                 esp_err_to_name(ret));
        return ret;
    }

    /* Get camera sensor information and configuration interface */
    sensor_t *sensor = esp_camera_sensor_get();

    if (sensor == NULL) {
        ESP_LOGE(TAG, "Cannot get camera sensor information");

        esp_camera_deinit();
        return ESP_FAIL;
    }

    /*
     * Adjust image orientation:
     * V-Flip = 1: flip image vertically.
     * H-Mirror = 0: disable horizontal mirroring.
     */
    sensor->set_vflip(sensor, 1);
    sensor->set_hmirror(sensor, 0);

    ESP_LOGI(TAG, "Sensor PID: 0x%04X", sensor->id.PID);
    ESP_LOGI(TAG, "OV3660 initialized successfully");

    s_camera_initialized = true;

    return ESP_OK;
}

/* =========================================================
 * FRAME CAPTURE
 * ========================================================= */

/**
 * @brief Acquire an image frame from the camera.
 *
 * The framebuffer is managed by the esp32-camera driver.
 * Call camera_release_frame() after processing the frame
 * to return the buffer to the driver.
 *
 * @param frame Pointer to the framebuffer output.
 *
 * @return ESP_OK if frame acquisition succeeds.
 */
esp_err_t camera_capture(camera_fb_t **frame)
{
    /* Validate input parameter */
    if (frame == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *frame = NULL;

    /* Check camera initialization status */
    if (!s_camera_initialized) {
        ESP_LOGE(TAG, "Camera is not initialized");
        return ESP_ERR_INVALID_STATE;
    }

    /* Acquire the latest available framebuffer */
    camera_fb_t *fb = esp_camera_fb_get();

    if (fb == NULL) {
        ESP_LOGE(TAG, "Failed to acquire camera frame");
        return ESP_FAIL;
    }

    /* Pass the framebuffer to the application */
    *frame = fb;

    return ESP_OK;
}

/* =========================================================
 * FRAME RELEASE
 * ========================================================= */

/**
 * @brief Return the framebuffer to the camera driver.
 *
 * Call this function after image processing is complete
 * so that the framebuffer can be reused by the driver.
 *
 * @param frame Framebuffer to be released.
 */
void camera_release_frame(camera_fb_t *frame)
{
    if (frame != NULL) {
        esp_camera_fb_return(frame);
    }
}

/* =========================================================
 * CAMERA STATUS
 * ========================================================= */

/**
 * @brief Check whether the camera has been initialized.
 *
 * @return true if camera initialization succeeded.
 */
bool camera_is_initialized(void)
{
    return s_camera_initialized;
}
