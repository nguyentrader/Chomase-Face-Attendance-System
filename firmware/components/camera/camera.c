#include <stdbool.h>
#include <stddef.h>

#include "esp_log.h"
#include "esp_err.h"

#include "camera.h"

static const char *TAG = "CAMERA";
static bool s_camera_initialized = false;

/* =========================================================
 * DVP CAMERA PIN CONFIGURATION - ESP32-S3 N16R8
 * Verified on OV3660 (PID 0x3660) & Freenove ESP32-S3 CAM.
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

static const camera_config_t s_camera_config = {
    .pin_pwdn         = CAM_PIN_PWDN,
    .pin_reset        = CAM_PIN_RESET,
    .pin_xclk         = CAM_PIN_XCLK,
    .pin_sccb_sda     = CAM_PIN_SIOD,
    .pin_sccb_scl     = CAM_PIN_SIOC,
    .pin_d0           = CAM_PIN_D0,
    .pin_d1           = CAM_PIN_D1,
    .pin_d2           = CAM_PIN_D2,
    .pin_d3           = CAM_PIN_D3,
    .pin_d4           = CAM_PIN_D4,
    .pin_d5           = CAM_PIN_D5,
    .pin_d6           = CAM_PIN_D6,
    .pin_d7           = CAM_PIN_D7,
    .pin_vsync        = CAM_PIN_VSYNC,
    .pin_href         = CAM_PIN_HREF,
    .pin_pclk         = CAM_PIN_PCLK,

    .xclk_freq_hz     = 20000000,
    .ledc_timer       = LEDC_TIMER_0,
    .ledc_channel     = LEDC_CHANNEL_0,

    /* QVGA (320x240) RGB565: shared cleanly by LCD preview and Face AI */
    .pixel_format     = PIXFORMAT_RGB565,
    .frame_size       = FRAMESIZE_QVGA,
    .jpeg_quality     = 12,

    /* 3 ring buffers in PSRAM so OV3660 never misses VSYNC while LCD draws (>=12-15 FPS) */
    .fb_count         = 3,
    .fb_location      = CAMERA_FB_IN_PSRAM,
    .grab_mode        = CAMERA_GRAB_LATEST,

    /* Use I2C port 1 so I2C port 0 remains free for future RTC/sensors */
    .sccb_i2c_port    = 1,
    .jpeg_buffer_size = 0
};

esp_err_t camera_init(void)
{
    if (s_camera_initialized) {
        ESP_LOGW(TAG, "Camera already initialized");
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Initializing camera (QVGA 320x240 RGB565)...");

    esp_err_t ret = esp_camera_init(&s_camera_config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Camera initialization failed: %s", esp_err_to_name(ret));
        return ret;
    }

    sensor_t *sensor = esp_camera_sensor_get();
    if (sensor == NULL) {
        ESP_LOGE(TAG, "Cannot get camera sensor handle");
        esp_camera_deinit();
        return ESP_FAIL;
    }

    /*
     * Orientation verified on hardware:
     * - OV3660 (PID 0x3660): vflip=1, hmirror=1 (upright + mirror/selfie view)
     * - Other sensors (e.g. OV2640): vflip=0, hmirror=1
     */
    if (sensor->id.PID == OV3660_PID) {
        sensor->set_vflip(sensor, 1);
        sensor->set_hmirror(sensor, 1);
        /* Default esp32-camera OV3660 QVGA locks SYSCLK=20MHz (11.1 FPS).
         * Raise PLL multiplier 8->10 & pclk_div 4->5: VCO=200MHz (in spec),
         * SYSCLK=25MHz (~13.9 FPS), while keeping PCLK=10MHz (zero tearing). */
        if (sensor->set_pll != NULL) {
            sensor->set_pll(sensor, 0, 10, 1, 0, 0, 2, 1, 5);
        }
    } else {
        sensor->set_vflip(sensor, 0);
        sensor->set_hmirror(sensor, 1);
    }

    ESP_LOGI(TAG, "Sensor PID: 0x%04X initialized successfully", sensor->id.PID);
    s_camera_initialized = true;
    return ESP_OK;
}

esp_err_t camera_capture(camera_fb_t **frame)
{
    if (frame == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *frame = NULL;

    if (!s_camera_initialized) {
        ESP_LOGE(TAG, "Camera is not initialized");
        return ESP_ERR_INVALID_STATE;
    }

    camera_fb_t *fb = esp_camera_fb_get();
    if (fb == NULL) {
        ESP_LOGW(TAG, "Failed to acquire camera frame");
        return ESP_FAIL;
    }

    *frame = fb;
    return ESP_OK;
}

void camera_release_frame(camera_fb_t *frame)
{
    if (frame != NULL) {
        esp_camera_fb_return(frame);
    }
}

bool camera_is_initialized(void)
{
    return s_camera_initialized;
}
