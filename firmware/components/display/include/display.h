#ifndef DISPLAY_H
#define DISPLAY_H

#include <stdint.h>
#include "esp_err.h"

#define DISPLAY_WIDTH       240
#define DISPLAY_HEIGHT      320

/* RGB565 */
#define DISPLAY_BLACK       0x0000
#define DISPLAY_WHITE       0xFFFF
#define DISPLAY_RED         0xF800
#define DISPLAY_GREEN       0x07E0
#define DISPLAY_BLUE        0x001F
#define DISPLAY_YELLOW      0xFFE0
#define DISPLAY_CYAN        0x07FF
#define DISPLAY_MAGENTA     0xF81F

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
 * @brief Draw an RGB565 image and scale it to the destination size.
 *
 * @param pixels       Source RGB565 image buffer.
 * @param src_width    Source image width.
 * @param src_height   Source image height.
 * @param x            Destination X coordinate.
 * @param y            Destination Y coordinate.
 * @param dst_width    Destination width.
 * @param dst_height   Destination height.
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

esp_err_t display_color_test(uint32_t duration_ms);

esp_err_t display_show_test_screen(void);

#endif
