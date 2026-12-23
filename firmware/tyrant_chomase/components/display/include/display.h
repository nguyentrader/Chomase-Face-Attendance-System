#ifndef DISPLAY_H
#define DISPLAY_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DISPLAY_WIDTH       240
#define DISPLAY_HEIGHT      320

/* RGB565 colors */
#define DISPLAY_BLACK       0x0000
#define DISPLAY_WHITE       0xFFFF
#define DISPLAY_RED         0xF800
#define DISPLAY_GREEN       0x07E0
#define DISPLAY_BLUE        0x001F
#define DISPLAY_YELLOW      0xFFE0
#define DISPLAY_CYAN        0x07FF
#define DISPLAY_MAGENTA     0xF81F

/**
 * @brief Optional face bounding box in source camera image coordinates.
 */
typedef struct {
    bool valid;
    int x1;
    int y1;
    int x2;
    int y2;
    uint16_t color;
} display_box_t;

esp_err_t display_init(void);

esp_err_t display_clear(uint16_t color);

esp_err_t display_fill_rect(
    int x,
    int y,
    int width,
    int height,
    uint16_t color
);

/**
 * @brief Draw an RGB565 camera frame scaled to the destination rectangle.
 */
esp_err_t display_draw_rgb565(
    const uint16_t *pixels,
    int src_width,
    int src_height,
    int x,
    int y,
    int dst_width,
    int dst_height
);

/**
 * @brief Draw an RGB565 camera frame with an optional flicker-free bounding box overlay.
 */
esp_err_t display_draw_rgb565_box(
    const uint16_t *pixels,
    int src_width,
    int src_height,
    int x,
    int y,
    int dst_width,
    int dst_height,
    const display_box_t *box
);

esp_err_t display_color_test(uint32_t duration_ms);

esp_err_t display_show_test_screen(void);

#ifdef __cplusplus
}
#endif

#endif
