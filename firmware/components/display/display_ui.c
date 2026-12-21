#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "display.h"
#include "display_ui.h"

/* =========================================================
 * UI COLORS - RGB565
 * ========================================================= */

#define UI_BLACK       0x0000
#define UI_WHITE       0xFFFF
#define UI_RED         0xF800
#define UI_GREEN       0x07E0
#define UI_BLUE        0x001F
#define UI_CYAN        0x07FF
#define UI_YELLOW      0xFFE0
#define UI_DARK        0x1082
#define UI_MUTED       0x7BEF

#define FONT_WIDTH     5
#define FONT_HEIGHT    7
#define FONT_SPACING   1

/* =========================================================
 * 5x7 FONT
 * Mỗi ký tự gồm 5 cột, mỗi cột 7 bit.
 * ========================================================= */

typedef struct {
    char character;
    uint8_t columns[5];
} font_entry_t;

static const font_entry_t font_table[] = {
    {'A', {0x7E, 0x11, 0x11, 0x11, 0x7E}},
    {'B', {0x7F, 0x49, 0x49, 0x49, 0x36}},
    {'C', {0x3E, 0x41, 0x41, 0x41, 0x22}},
    {'D', {0x7F, 0x41, 0x41, 0x22, 0x1C}},
    {'E', {0x7F, 0x49, 0x49, 0x49, 0x41}},
    {'F', {0x7F, 0x09, 0x09, 0x09, 0x01}},
    {'G', {0x3E, 0x41, 0x49, 0x49, 0x7A}},
    {'H', {0x7F, 0x08, 0x08, 0x08, 0x7F}},
    {'I', {0x00, 0x41, 0x7F, 0x41, 0x00}},
    {'J', {0x20, 0x40, 0x41, 0x3F, 0x01}},
    {'K', {0x7F, 0x08, 0x14, 0x22, 0x41}},
    {'L', {0x7F, 0x40, 0x40, 0x40, 0x40}},
    {'M', {0x7F, 0x02, 0x0C, 0x02, 0x7F}},
    {'N', {0x7F, 0x04, 0x08, 0x10, 0x7F}},
    {'O', {0x3E, 0x41, 0x41, 0x41, 0x3E}},
    {'P', {0x7F, 0x09, 0x09, 0x09, 0x06}},
    {'Q', {0x3E, 0x41, 0x51, 0x21, 0x5E}},
    {'R', {0x7F, 0x09, 0x19, 0x29, 0x46}},
    {'S', {0x46, 0x49, 0x49, 0x49, 0x31}},
    {'T', {0x01, 0x01, 0x7F, 0x01, 0x01}},
    {'U', {0x3F, 0x40, 0x40, 0x40, 0x3F}},
    {'V', {0x1F, 0x20, 0x40, 0x20, 0x1F}},
    {'W', {0x3F, 0x40, 0x30, 0x40, 0x3F}},
    {'X', {0x63, 0x14, 0x08, 0x14, 0x63}},
    {'Y', {0x07, 0x08, 0x70, 0x08, 0x07}},
    {'Z', {0x61, 0x51, 0x49, 0x45, 0x43}},

    {'0', {0x3E, 0x51, 0x49, 0x45, 0x3E}},
    {'1', {0x00, 0x42, 0x7F, 0x40, 0x00}},
    {'2', {0x42, 0x61, 0x51, 0x49, 0x46}},
    {'3', {0x21, 0x41, 0x45, 0x4B, 0x31}},
    {'4', {0x18, 0x14, 0x12, 0x7F, 0x10}},
    {'5', {0x27, 0x45, 0x45, 0x45, 0x39}},
    {'6', {0x3C, 0x4A, 0x49, 0x49, 0x30}},
    {'7', {0x01, 0x71, 0x09, 0x05, 0x03}},
    {'8', {0x36, 0x49, 0x49, 0x49, 0x36}},
    {'9', {0x06, 0x49, 0x49, 0x29, 0x1E}},

    {':', {0x00, 0x36, 0x36, 0x00, 0x00}},
    {'.', {0x00, 0x60, 0x60, 0x00, 0x00}},
    {'-', {0x08, 0x08, 0x08, 0x08, 0x08}},
    {'_', {0x40, 0x40, 0x40, 0x40, 0x40}},
    {'/', {0x20, 0x10, 0x08, 0x04, 0x02}},
    {'!', {0x00, 0x00, 0x5F, 0x00, 0x00}},
    {'?', {0x02, 0x01, 0x51, 0x09, 0x06}},
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00}}
};

#define FONT_TABLE_COUNT \
    (sizeof(font_table) / sizeof(font_table[0]))

/* =========================================================
 * FONT FUNCTIONS
 * ========================================================= */

static const uint8_t *get_character(char character)
{
    if (character >= 'a' && character <= 'z') {
        character -= ('a' - 'A');
    }

    for (size_t i = 0; i < FONT_TABLE_COUNT; i++) {
        if (font_table[i].character == character) {
            return font_table[i].columns;
        }
    }

    return font_table[FONT_TABLE_COUNT - 1].columns;
}

static void draw_char(
    int x,
    int y,
    char character,
    uint16_t color,
    int scale)
{
    const uint8_t *columns = get_character(character);

    for (int col = 0; col < FONT_WIDTH; col++) {
        for (int row = 0; row < FONT_HEIGHT; row++) {
            if (columns[col] & (1U << row)) {
                display_fill_rect(
                    x + col * scale,
                    y + row * scale,
                    scale,
                    scale,
                    color
                );
            }
        }
    }
}

static int text_width(const char *text, int scale)
{
    if (text == NULL) {
        return 0;
    }

    int length = 0;

    while (text[length] != '\0') {
        length++;
    }

    if (length == 0) {
        return 0;
    }

    return length * (FONT_WIDTH + FONT_SPACING) * scale
           - FONT_SPACING * scale;
}

static void draw_text(
    int x,
    int y,
    const char *text,
    uint16_t color,
    int scale)
{
    if (text == NULL || scale <= 0) {
        return;
    }

    int cursor_x = x;

    while (*text != '\0') {
        draw_char(cursor_x, y, *text, color, scale);

        cursor_x += (FONT_WIDTH + FONT_SPACING) * scale;
        text++;
    }
}

static void draw_text_right(
    int right_x,
    int y,
    const char *text,
    uint16_t color,
    int scale)
{
    int width = text_width(text, scale);

    draw_text(
        right_x - width,
        y,
        text,
        color,
        scale
    );
}

static void draw_text_center(
    int center_x,
    int y,
    const char *text,
    uint16_t color,
    int scale)
{
    int width = text_width(text, scale);

    draw_text(
        center_x - width / 2,
        y,
        text,
        color,
        scale
    );
}

/* =========================================================
 * UI DRAWING HELPERS
 * ========================================================= */

static void draw_status_indicator(
    int x,
    int y,
    uint16_t color)
{
    display_fill_rect(x, y, 8, 8, color);
}

/* =========================================================
 * HOME SCREEN
 * ========================================================= */

esp_err_t display_ui_show_home(void)
{
    esp_err_t ret;

    /* Clear background */
    ret = display_clear(UI_BLACK);
    if (ret != ESP_OK) {
        return ret;
    }

    /* -----------------------------------------------------
     * HEADER
     * ----------------------------------------------------- */

    display_fill_rect(
        0, 0,
        DISPLAY_WIDTH, 38,
        UI_DARK
    );

    /* System title: left aligned */
    draw_text(
        5, 7,
        "CHOMASE SYSTEM",
        UI_GREEN,
        1
    );

    /* Ready indicator and text: right aligned */
    draw_status_indicator(149, 8, UI_GREEN);

    draw_text_right(
        235, 7,
        "DEVICE READY",
        UI_GREEN,
        1
    );

    /* -----------------------------------------------------
     * DATE AND TIME
     * ----------------------------------------------------- */

    draw_text(
        5, 49,
        "03-12-2026",
        UI_WHITE,
        1
    );

    draw_text_right(
        235, 49,
        "08:30:45",
        UI_CYAN,
        1
    );

    /* Divider */
    display_fill_rect(
        5, 69,
        230, 1,
        UI_MUTED
    );

        /* -----------------------------------------------------
    * CAMERA PREVIEW AREA
    * ----------------------------------------------------- */

    /* Blue border - 2 pixels */
    display_fill_rect(
        15, 87,
        210, 2,
        UI_BLUE
    );

    display_fill_rect(
        15, 225,
        210, 2,
        UI_BLUE
    );

    display_fill_rect(
        15, 87,
        2, 140,
        UI_BLUE
    );

    display_fill_rect(
        223, 87,
        2, 140,
        UI_BLUE
    );

    /* Inner camera preview background */
    display_fill_rect(
        17, 89,
        206, 136,
        UI_DARK
    );

    /* Camera icon */
    display_fill_rect(
        96, 119,
        48, 32,
        UI_MUTED
    );

    display_fill_rect(
        104, 112,
        20, 7,
        UI_MUTED
    );

    display_fill_rect(
        108, 125,
        24, 20,
        UI_DARK
    );

    /* Camera waiting message */
    draw_text_center(
        120, 178,
        "CAMERA WAITING...",
        UI_WHITE,
        1
    );

    /* -----------------------------------------------------
     * CAMERA INSTRUCTION
     * ----------------------------------------------------- */

    draw_text_center(
        120, 244,
        "PLEASE LOOK AT THE CAMERA",
        UI_YELLOW,
        1
    );

    /* -----------------------------------------------------
     * CONNECTION STATUS
     * ----------------------------------------------------- */

    /* Wi-Fi: green */
    draw_status_indicator(
        10, 289,
        UI_GREEN
    );

    draw_text(
        23, 289,
        "WIFI CONNECTED",
        UI_MUTED,
        1
    );

    /* Server: red */
    draw_status_indicator(
        10, 307,
        UI_RED
    );

    draw_text(
        23, 307,
        "SERVER WAITING",
        UI_MUTED,
        1
    );

    return ESP_OK;
}
