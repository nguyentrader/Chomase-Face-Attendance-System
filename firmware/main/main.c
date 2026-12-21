#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>

#include "esp_log.h"
#include "esp_err.h"
#include "esp_timer.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_camera.h"

#include "camera.h"
#include "display.h"
#include "display_ui.h"

/* =========================================================
 * LOG
 * ========================================================= */

static const char *TAG = "CHOMASE_MAIN";

/* =========================================================
 * CAMERA PREVIEW CONFIGURATION
 * ========================================================= */

#define CAMERA_PREVIEW_X          17
#define CAMERA_PREVIEW_Y          89
#define CAMERA_PREVIEW_WIDTH      206
#define CAMERA_PREVIEW_HEIGHT     136

#define CAMERA_FRAME_INTERVAL_MS  1

/* =========================================================
 * FPS CONFIGURATION
 * ========================================================= */

#define FPS_LOG_INTERVAL_MS       5000

/* =========================================================
 * APPLICATION
 * ========================================================= */

void app_main(void)
{
    esp_err_t ret;

    ESP_LOGI(TAG, "================================");
    ESP_LOGI(TAG, "CHOMASE SYSTEM STARTING");
    ESP_LOGI(TAG, "================================");

    /* -----------------------------------------------------
     * 1. INITIALIZE DISPLAY
     * ----------------------------------------------------- */

    ESP_LOGI(TAG, "Initializing display...");

    ret = display_init();

    if (ret != ESP_OK) {
        ESP_LOGE(TAG,
                 "Display initialization failed: %s",
                 esp_err_to_name(ret));
        return;
    }

    ESP_LOGI(TAG, "Display initialized successfully");

    /* -----------------------------------------------------
     * 2. INITIALIZE HOME UI
     * ----------------------------------------------------- */

    ESP_LOGI(TAG, "Initializing home UI...");

    display_ui_show_home();

    /* -----------------------------------------------------
     * 3. INITIALIZE CAMERA
     * ----------------------------------------------------- */

    ESP_LOGI(TAG, "Initializing camera...");

    ret = camera_init();

    if (ret != ESP_OK) {
        ESP_LOGE(TAG,
                 "Camera initialization failed: %s",
                 esp_err_to_name(ret));
        return;
    }

    ESP_LOGI(TAG, "Camera initialized successfully");

    /* -----------------------------------------------------
     * 4. FPS VARIABLES
     * ----------------------------------------------------- */

    uint32_t frame_count = 0;

    int64_t fps_start_time = esp_timer_get_time();

    /* -----------------------------------------------------
     * 5. CAMERA PREVIEW LOOP
     * ----------------------------------------------------- */

    while (true) {

        camera_fb_t *frame = NULL;

        int64_t total_start_time = esp_timer_get_time();

        /* ---------------------------------------------
         * CAPTURE FRAME
         * --------------------------------------------- */

        ret = camera_capture(&frame);

        int64_t capture_end_time = esp_timer_get_time();

        if (ret != ESP_OK || frame == NULL) {

            ESP_LOGW(TAG, "Camera capture failed");

            vTaskDelay(pdMS_TO_TICKS(10));

            continue;
        }

        /* ---------------------------------------------
         * CHECK PIXEL FORMAT
         * --------------------------------------------- */

        if (frame->format != PIXFORMAT_RGB565) {

            ESP_LOGE(TAG,
                     "Unsupported pixel format: %d",
                     frame->format);

            camera_release_frame(frame);

            vTaskDelay(pdMS_TO_TICKS(10));

            continue;
        }

        /* ---------------------------------------------
         * DISPLAY CAMERA FRAME
         * --------------------------------------------- */

        ret = display_draw_rgb565(
            (const uint16_t *)frame->buf,
            frame->width,
            frame->height,
            CAMERA_PREVIEW_X,
            CAMERA_PREVIEW_Y,
            CAMERA_PREVIEW_WIDTH,
            CAMERA_PREVIEW_HEIGHT
        );

        int64_t display_end_time = esp_timer_get_time();

        /* ---------------------------------------------
         * RELEASE CAMERA FRAME
         * --------------------------------------------- */

        camera_release_frame(frame);

        /* ---------------------------------------------
         * CALCULATE PROCESSING TIME
         * --------------------------------------------- */

        int64_t capture_time =
            capture_end_time - total_start_time;

        int64_t display_time =
            display_end_time - capture_end_time;

        int64_t total_time =
            display_end_time - total_start_time;

        if (ret != ESP_OK) {
            ESP_LOGE(TAG,
                     "Display frame failed: %s",
                     esp_err_to_name(ret));
        }

        /* ---------------------------------------------
         * FPS COUNTER
         * --------------------------------------------- */

        frame_count++;

        int64_t current_time = esp_timer_get_time();

        int64_t fps_elapsed =
            current_time - fps_start_time;

        if (fps_elapsed >=
            (int64_t)FPS_LOG_INTERVAL_MS * 1000) {

            float fps =
                (float)frame_count * 1000000.0f /
                (float)fps_elapsed;

            ESP_LOGI(TAG,
                     "FPS: %.2f | Capture: %lld ms | "
                     "Display: %lld ms | Total: %lld ms",
                     fps,
                     (long long)(capture_time / 1000),
                     (long long)(display_time / 1000),
                     (long long)(total_time / 1000));

            frame_count = 0;
            fps_start_time = current_time;
        }

        /* ---------------------------------------------
         * FRAME INTERVAL
         * --------------------------------------------- */

        if (CAMERA_FRAME_INTERVAL_MS > 0) {
            vTaskDelay(
                pdMS_TO_TICKS(CAMERA_FRAME_INTERVAL_MS)
            );
        }
    }
}
