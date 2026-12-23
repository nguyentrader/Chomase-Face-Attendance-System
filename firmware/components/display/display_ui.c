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

#define FONT_TABLE_COUNT (sizeof(font_table) / sizeof(font_table[0]))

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

static void draw_char(int x, int y, char character, uint16_t color, int scale)
{
    const uint8_t *columns = get_character(character);
    for (int col = 0; col < FONT_WIDTH; col++) {
        for (int row = 0; row < FONT_HEIGHT; row++) {
            if (columns[col] & (1U << row)) {
                display_fill_rect(x + col * scale, y + row * scale, scale, scale, color);
            }
        }
    }
}

static int text_width(const char *text, int scale)
{
    if (text == NULL) return 0;
    int length = 0;
    while (text[length] != '\0') length++;
    if (length == 0) return 0;
    return length * (FONT_WIDTH + FONT_SPACING) * scale - FONT_SPACING * scale;
}

static void draw_text(int x, int y, const char *text, uint16_t color, int scale)
{
    if (text == NULL || scale <= 0) return;
    int cursor_x = x;
    while (*text != '\0') {
        draw_char(cursor_x, y, *text, color, scale);
        cursor_x += (FONT_WIDTH + FONT_SPACING) * scale;
        text++;
    }
}

static void draw_text_right(int right_x, int y, const char *text, uint16_t color, int scale)
{
    int width = text_width(text, scale);
    draw_text(right_x - width, y, text, color, scale);
}

static void draw_text_center(int center_x, int y, const char *text, uint16_t color, int scale)
{
    int width = text_width(text, scale);
    draw_text(center_x - width / 2, y, text, color, scale);
}

static void draw_status_indicator(int x, int y, uint16_t color)
{
    display_fill_rect(x, y, 7, 7, color);
}

esp_err_t display_ui_set_camera_border(uint16_t color)
{
    esp_err_t ret;
    ret = display_fill_rect(15, 41, 210, 2, color);
    if (ret != ESP_OK) return ret;
    ret = display_fill_rect(15, 179, 210, 2, color);
    if (ret != ESP_OK) return ret;
    ret = display_fill_rect(15, 41, 2, 140, color);
    if (ret != ESP_OK) return ret;
    return display_fill_rect(223, 41, 2, 140, color);
}

esp_err_t display_ui_set_status_card(
    const char *line1,
    const char *line2,
    const char *line3,
    const char *line4,
    uint16_t color
)
{
    /* Clear expanded info card band cleanly (y = 185..285, height = 101px) */
    esp_err_t ret = display_fill_rect(0, 185, DISPLAY_WIDTH, 101, UI_BLACK);
    if (ret != ESP_OK) return ret;

    bool has1 = (line1 != NULL && line1[0] != '\0');
    bool has2 = (line2 != NULL && line2[0] != '\0');
    bool has3 = (line3 != NULL && line3[0] != '\0');
    bool has4 = (line4 != NULL && line4[0] != '\0');

    if (has3 || has4) {
        /* 3-4 line detailed employee card mode */
        if (has1) {
            int scale1 = (text_width(line1, 2) <= DISPLAY_WIDTH - 10) ? 2 : 1;
            int y1 = (scale1 == 2) ? 192 : 196;
            draw_text_center(120, y1, line1, color, scale1);
        }
        if (has2) {
            draw_text_center(120, 217, line2, UI_WHITE, 1);
        }
        if (has3) {
            draw_text_center(120, 234, line3, UI_CYAN, 1);
        }
        if (has4) {
            draw_text_center(120, 252, line4, UI_MUTED, 1);
        }
    } else if (has1 && has2) {
        /* 2-line centered alert mode */
        int scale1 = (text_width(line1, 2) <= DISPLAY_WIDTH - 10) ? 2 : 1;
        int y1 = (scale1 == 2) ? 214 : 219;
        draw_text_center(120, y1, line1, color, scale1);
        draw_text_center(120, 238, line2, UI_WHITE, 1);
    } else if (has1) {
        /* Single centered line mode */
        int scale1 = (text_width(line1, 2) <= DISPLAY_WIDTH - 10) ? 2 : 1;
        int y1 = (scale1 == 2) ? 226 : 230;
        draw_text_center(120, y1, line1, color, scale1);
    }
    return ESP_OK;
}

esp_err_t display_ui_set_status_banner(const char *line1, const char *line2, uint16_t color)
{
    return display_ui_set_status_card(line1, line2, NULL, NULL, color);
}

esp_err_t display_ui_set_datetime(const char *date_str, const char *time_str)
{
    esp_err_t ret = display_fill_rect(0, 23, DISPLAY_WIDTH, 13, UI_BLACK);
    if (ret != ESP_OK) return ret;
    if (date_str != NULL) {
        draw_text(5, 26, date_str, UI_WHITE, 1);
    }
    if (time_str != NULL) {
        draw_text_right(235, 26, time_str, UI_CYAN, 1);
    }
    return ESP_OK;
}

esp_err_t display_ui_set_footer_custom(
    bool wifi_ok,
    const char *wifi_label,
    bool server_ok,
    const char *server_label
)
{
    esp_err_t ret = display_fill_rect(0, 290, DISPLAY_WIDTH, 30, UI_BLACK);
    if (ret != ESP_OK) return ret;

    draw_status_indicator(10, 293, wifi_ok ? UI_GREEN : UI_RED);
    draw_text(22, 293,
              (wifi_label && wifi_label[0] != '\0')
                  ? wifi_label
                  : (wifi_ok ? "WIFI CONNECTED" : "WIFI OFFLINE"),
              wifi_ok ? UI_GREEN : UI_MUTED, 1);

    draw_status_indicator(10, 308, server_ok ? UI_GREEN : UI_RED);
    draw_text(22, 308,
              (server_label && server_label[0] != '\0')
                  ? server_label
                  : (server_ok ? "SERVER ONLINE" : "LOCAL AI MODE"),
              server_ok ? UI_CYAN : UI_MUTED, 1);
    return ESP_OK;
}

esp_err_t display_ui_set_connection_status(bool wifi_ok, bool server_ok)
{
    return display_ui_set_footer_custom(wifi_ok, NULL, server_ok, NULL);
}

esp_err_t display_ui_show_home(void)
{
    esp_err_t ret = display_clear(UI_BLACK);
    if (ret != ESP_OK) return ret;

    /* Compact Header (y = 0..21) */
    display_fill_rect(0, 0, DISPLAY_WIDTH, 22, UI_DARK);
    draw_text(5, 7, "CHOMASE SYSTEM", UI_GREEN, 1);
    draw_status_indicator(177, 7, UI_GREEN);
    draw_text_right(235, 7, "AI READY", UI_GREEN, 1);

    /* Date and time right under header (y = 23..35) */
    display_ui_set_datetime("23-12-2026", "00:00:00");

    /* Top Divider (y = 37) */
    display_fill_rect(5, 37, 230, 1, UI_MUTED);

    /* Camera preview border & waiting placeholder (y = 41..180) */
    display_ui_set_camera_border(UI_BLUE);
    display_fill_rect(17, 43, 206, 136, UI_DARK);
    display_fill_rect(96, 73, 48, 32, UI_MUTED);
    display_fill_rect(104, 66, 20, 7, UI_MUTED);
    display_fill_rect(108, 79, 24, 20, UI_DARK);
    draw_text_center(120, 132, "STARTING AI...", UI_WHITE, 1);

    /* Expanded Info Card (y = 185..285) */
    display_ui_set_status_banner("INITIALIZING AI", "PLEASE WAIT...", UI_YELLOW);

    /* Bottom Divider (y = 288) */
    display_fill_rect(5, 288, 230, 1, UI_MUTED);

    /* Compact Footer (y = 290..319) */
    display_ui_set_connection_status(false, false);

    return ESP_OK;
}
