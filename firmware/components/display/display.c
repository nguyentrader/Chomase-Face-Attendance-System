#include "display.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"

#define LCD_HOST               SPI2_HOST

#define LCD_PIN_SCK            21
#define LCD_PIN_MOSI           47
#define LCD_PIN_MISO           14
#define LCD_PIN_CS             41
#define LCD_PIN_DC             42
#define LCD_PIN_RST            1
#define LCD_PIN_BL             2

#define LCD_PIXEL_CLOCK_HZ     (40 * 1000 * 1000)

#define LCD_DMA_LINES          80
#define LCD_DMA_BUFFER_SIZE    (DISPLAY_WIDTH * LCD_DMA_LINES)

#define LCD_TRANSFER_TIMEOUT   pdMS_TO_TICKS(1000)

static const char *TAG = "DISPLAY";

static esp_lcd_panel_io_handle_t s_io_handle = NULL;
static esp_lcd_panel_handle_t s_panel_handle = NULL;

static SemaphoreHandle_t s_transfer_sem = NULL;

static uint16_t *s_dma_buffer = NULL;

static bool s_initialized = false;


/* ---------------------------------------------------------
 * SPI color transfer callback
 * --------------------------------------------------------- */

static bool lcd_color_trans_done(
    esp_lcd_panel_io_handle_t panel_io,
    esp_lcd_panel_io_event_data_t *edata,
    void *user_ctx
)
{
    BaseType_t high_task_wakeup = pdFALSE;

    SemaphoreHandle_t sem = (SemaphoreHandle_t)user_ctx;

    xSemaphoreGiveFromISR(sem, &high_task_wakeup);

    return high_task_wakeup == pdTRUE;
}


/* ---------------------------------------------------------
 * Convert RGB565 byte order
 *
 * ESP32 is little-endian.
 * ST7789 expects high byte first for RGB565.
 * --------------------------------------------------------- */

static inline uint16_t swap_color_bytes(uint16_t color)
{
    return (uint16_t)((color << 8) | (color >> 8));
}


/* ---------------------------------------------------------
 * Send one rectangular area to LCD
 * --------------------------------------------------------- */

static esp_err_t lcd_draw_bitmap(
    int x,
    int y,
    int width,
    int height,
    const uint16_t *buffer
)
{
    if (width <= 0 || height <= 0 || buffer == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t ret = esp_lcd_panel_draw_bitmap(
        s_panel_handle,
        x,
        y,
        x + width,
        y + height,
        buffer
    );

    if (ret != ESP_OK) {
        return ret;
    }

    if (xSemaphoreTake(
            s_transfer_sem,
            LCD_TRANSFER_TIMEOUT
        ) != pdTRUE) {

        ESP_LOGE(TAG, "LCD transfer timeout");

        return ESP_ERR_TIMEOUT;
    }

    return ESP_OK;
}


/* ---------------------------------------------------------
 * Initialize ST7789
 * --------------------------------------------------------- */

esp_err_t display_init(void)
{
    esp_err_t ret;

    if (s_initialized) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Initializing ST7789...");

    /* Create DMA completion semaphore */

    s_transfer_sem = xSemaphoreCreateBinary();

    if (s_transfer_sem == NULL) {
        return ESP_ERR_NO_MEM;
    }

    /* Allocate DMA-capable buffer */

    s_dma_buffer = heap_caps_malloc(
        LCD_DMA_BUFFER_SIZE * sizeof(uint16_t),
        MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL
    );

    if (s_dma_buffer == NULL) {
        ESP_LOGE(TAG, "Cannot allocate LCD DMA buffer");

        return ESP_ERR_NO_MEM;
    }

    /* Initialize backlight GPIO */

    gpio_config_t bl_config = {
        .pin_bit_mask = (1ULL << LCD_PIN_BL),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };

    ret = gpio_config(&bl_config);

    if (ret != ESP_OK) {
        return ret;
    }

    gpio_set_level(LCD_PIN_BL, 0);

    /* Configure SPI bus */

    spi_bus_config_t bus_config = {
        .sclk_io_num = LCD_PIN_SCK,
        .mosi_io_num = LCD_PIN_MOSI,
        .miso_io_num = LCD_PIN_MISO,

        .quadwp_io_num = -1,
        .quadhd_io_num = -1,

        .max_transfer_sz = LCD_DMA_BUFFER_SIZE * sizeof(uint16_t)
    };

    ret = spi_bus_initialize(
        LCD_HOST,
        &bus_config,
        SPI_DMA_CH_AUTO
    );

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SPI bus initialization failed: %s",
                 esp_err_to_name(ret));
        return ret;
    }

    /* Configure LCD SPI interface */

    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = LCD_PIN_DC,
        .cs_gpio_num = LCD_PIN_CS,

        .pclk_hz = LCD_PIXEL_CLOCK_HZ,

        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,

        .spi_mode = 0,

        .trans_queue_depth = 1,

        .on_color_trans_done = lcd_color_trans_done,
        .user_ctx = s_transfer_sem
    };

    ret = esp_lcd_new_panel_io_spi(
        (esp_lcd_spi_bus_handle_t)LCD_HOST,
        &io_config,
        &s_io_handle
    );

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "LCD IO initialization failed: %s",
                 esp_err_to_name(ret));
        return ret;
    }

    /* Configure ST7789 */

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = LCD_PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16
    };

    ret = esp_lcd_new_panel_st7789(
        s_io_handle,
        &panel_config,
        &s_panel_handle
    );

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ST7789 initialization failed: %s",
                 esp_err_to_name(ret));
        return ret;
    }

    /* Reset LCD */

    ret = esp_lcd_panel_reset(s_panel_handle);

    if (ret != ESP_OK) {
        return ret;
    }

    /* Initialize LCD controller */

    ret = esp_lcd_panel_init(s_panel_handle);

    if (ret != ESP_OK) {
        return ret;
    }

    /* Portrait orientation */

    ret = esp_lcd_panel_swap_xy(s_panel_handle, false);

    if (ret != ESP_OK) {
        return ret;
    }

    ret = esp_lcd_panel_mirror(
        s_panel_handle,
        false,
        false
    );

    if (ret != ESP_OK) {
        return ret;
    }

    /* Initial display gap */

    ret = esp_lcd_panel_set_gap(
        s_panel_handle,
        0,
        0
    );

    if (ret != ESP_OK) {
        return ret;
    }

    /* Enable LCD */

    ret = esp_lcd_panel_disp_on_off(
        s_panel_handle,
        true
    );

    if (ret != ESP_OK) {
        return ret;
    }

    s_initialized = true;

    /* Enable backlight */

    gpio_set_level(LCD_PIN_BL, 1);

    ESP_LOGI(TAG, "ST7789 initialized successfully");

    return ESP_OK;
}


/* ---------------------------------------------------------
 * Fill rectangular area
 * --------------------------------------------------------- */

esp_err_t display_fill_rect(
    int x,
    int y,
    int width,
    int height,
    uint16_t color
)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    if (width <= 0 || height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Clip rectangle to display boundaries */

    if (x < 0) {
        width += x;
        x = 0;
    }

    if (y < 0) {
        height += y;
        y = 0;
    }

    if (x >= DISPLAY_WIDTH || y >= DISPLAY_HEIGHT) {
        return ESP_OK;
    }

    if (x + width > DISPLAY_WIDTH) {
        width = DISPLAY_WIDTH - x;
    }

    if (y + height > DISPLAY_HEIGHT) {
        height = DISPLAY_HEIGHT - y;
    }

    if (width <= 0 || height <= 0) {
        return ESP_OK;
    }

    uint16_t swapped_color = swap_color_bytes(color);

    int rows_remaining = height;
    int current_y = y;

    while (rows_remaining > 0) {

        int rows = rows_remaining;

        if (rows > LCD_DMA_LINES) {
            rows = LCD_DMA_LINES;
        }

        size_t pixel_count = (size_t)width * rows;

        for (size_t i = 0; i < pixel_count; i++) {
            s_dma_buffer[i] = swapped_color;
        }

        esp_err_t ret = lcd_draw_bitmap(
            x,
            current_y,
            width,
            rows,
            s_dma_buffer
        );

        if (ret != ESP_OK) {
            return ret;
        }

        current_y += rows;
        rows_remaining -= rows;
    }

    return ESP_OK;
}


/* ---------------------------------------------------------
 * Draw RGB565 image with scaling
 * --------------------------------------------------------- */

esp_err_t display_draw_rgb565(
    const uint16_t *pixels,
    int src_width,
    int src_height,
    int x,
    int y,
    int dst_width,
    int dst_height
)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    if (pixels == NULL ||
        src_width <= 0 ||
        src_height <= 0 ||
        dst_width <= 0 ||
        dst_height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }

    if (x < 0 ||
        y < 0 ||
        x + dst_width > DISPLAY_WIDTH ||
        y + dst_height > DISPLAY_HEIGHT ||
        dst_width > DISPLAY_WIDTH) {
        return ESP_ERR_INVALID_ARG;
    }

    // Calculate center crop
    int crop_width = src_width;
    int crop_height = src_height;

    if ((int64_t)src_width * dst_height >
        (int64_t)src_height * dst_width) {

        crop_width =
            ((int64_t)src_height * dst_width) / dst_height;

    } else {

        crop_height =
            ((int64_t)src_width * dst_height) / dst_width;
    }

    int crop_x = (src_width - crop_width) / 2;
    int crop_y = (src_height - crop_height) / 2;

    // Precalculate horizontal source positions
    int src_x_map[DISPLAY_WIDTH];

    for (int col = 0; col < dst_width; col++) {

        src_x_map[col] = crop_x +
            ((int64_t)col * crop_width) / dst_width;

        if (src_x_map[col] >= src_width) {
            src_x_map[col] = src_width - 1;
        }
    }

    int rows_remaining = dst_height;
    int current_y = 0;

    while (rows_remaining > 0) {

        int rows = rows_remaining;

        if (rows > LCD_DMA_LINES) {
            rows = LCD_DMA_LINES;
        }

        for (int row = 0; row < rows; row++) {

            int dst_y = current_y + row;

            int src_y = crop_y +
                ((int64_t)dst_y * crop_height) / dst_height;

            if (src_y >= src_height) {
                src_y = src_height - 1;
            }

            const uint16_t *src_row =
                &pixels[src_y * src_width];

            uint16_t *dst_row =
                &s_dma_buffer[row * dst_width];

            for (int col = 0; col < dst_width; col++) {

                dst_row[col] = src_row[src_x_map[col]];
            }
        }

        esp_err_t ret = lcd_draw_bitmap(
            x,
            y + current_y,
            dst_width,
            rows,
            s_dma_buffer
        );

        if (ret != ESP_OK) {
            return ret;
        }

        current_y += rows;
        rows_remaining -= rows;
    }

    return ESP_OK;
}


/* ---------------------------------------------------------
 * Clear entire screen
 * --------------------------------------------------------- */

esp_err_t display_clear(uint16_t color)
{
    return display_fill_rect(
        0,
        0,
        DISPLAY_WIDTH,
        DISPLAY_HEIGHT,
        color
    );
}


/* ---------------------------------------------------------
 * LCD color test
 * --------------------------------------------------------- */

esp_err_t display_color_test(uint32_t duration_ms)
{
    static const uint16_t colors[] = {
        DISPLAY_RED,
        DISPLAY_GREEN,
        DISPLAY_BLUE,
        DISPLAY_WHITE,
        DISPLAY_BLACK,
        DISPLAY_YELLOW,
        DISPLAY_CYAN,
        DISPLAY_MAGENTA
    };

    const size_t color_count =
        sizeof(colors) / sizeof(colors[0]);

    for (size_t i = 0; i < color_count; i++) {

        esp_err_t ret = display_clear(colors[i]);

        if (ret != ESP_OK) {
            return ret;
        }

        vTaskDelay(pdMS_TO_TICKS(duration_ms));
    }

    return ESP_OK;
}


/* ---------------------------------------------------------
 * Display test pattern
 * --------------------------------------------------------- */

esp_err_t display_show_test_screen(void)
{
    esp_err_t ret;

    ret = display_clear(DISPLAY_BLACK);

    if (ret != ESP_OK) {
        return ret;
    }

    /* Top red strip */

    ret = display_fill_rect(
        0, 0, 240, 40, DISPLAY_RED
    );

    if (ret != ESP_OK) return ret;

    /* Green rectangle */

    ret = display_fill_rect(
        20, 60, 200, 50, DISPLAY_GREEN
    );

    if (ret != ESP_OK) return ret;

    /* Blue rectangle */

    ret = display_fill_rect(
        20, 130, 200, 50, DISPLAY_BLUE
    );

    if (ret != ESP_OK) return ret;

    /* Yellow rectangle */

    ret = display_fill_rect(
        20, 200, 200, 50, DISPLAY_YELLOW
    );

    if (ret != ESP_OK) return ret;

    /* White bottom strip */

    ret = display_fill_rect(
        0, 280, 240, 40, DISPLAY_WHITE
    );

    return ret;
}
