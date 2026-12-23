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

/* Ping-pong double-buffered DMA (2 x 24 lines = 23 KB Internal SRAM):
 * overlaps CPU scaling + box drawing with 40 MHz SPI DMA transfer (~35% faster Display). */
#define LCD_DMA_LINES          24
#define LCD_DMA_BUFFER_SIZE    (DISPLAY_WIDTH * LCD_DMA_LINES)
#define LCD_DMA_SLOTS          2

#define LCD_TRANSFER_TIMEOUT   pdMS_TO_TICKS(1000)

static const char *TAG = "DISPLAY";

static esp_lcd_panel_io_handle_t s_io_handle = NULL;
static esp_lcd_panel_handle_t s_panel_handle = NULL;
static SemaphoreHandle_t s_slot_sem = NULL;
static uint16_t *s_dma_buffers[LCD_DMA_SLOTS] = {NULL, NULL};
static int s_cur_slot = 0;
static bool s_initialized = false;

static bool lcd_color_trans_done(
    esp_lcd_panel_io_handle_t panel_io,
    esp_lcd_panel_io_event_data_t *edata,
    void *user_ctx
)
{
    (void)panel_io;
    (void)edata;
    BaseType_t high_task_wakeup = pdFALSE;
    SemaphoreHandle_t sem = (SemaphoreHandle_t)user_ctx;
    xSemaphoreGiveFromISR(sem, &high_task_wakeup);
    return high_task_wakeup == pdTRUE;
}

static inline uint16_t swap_color_bytes(uint16_t color)
{
    return (uint16_t)((color << 8) | (color >> 8));
}

static uint16_t *lcd_acquire_dma_slot(void)
{
    if (!s_initialized) {
        return NULL;
    }
    if (xSemaphoreTake(s_slot_sem, LCD_TRANSFER_TIMEOUT) != pdTRUE) {
        ESP_LOGE(TAG, "LCD DMA slot timeout");
        return NULL;
    }
    uint16_t *buf = s_dma_buffers[s_cur_slot];
    s_cur_slot = (s_cur_slot + 1) % LCD_DMA_SLOTS;
    return buf;
}

static esp_err_t lcd_submit_dma_slot(
    int x,
    int y,
    int width,
    int height,
    const uint16_t *slot_buf
)
{
    if (width <= 0 || height <= 0 || slot_buf == NULL) {
        xSemaphoreGive(s_slot_sem);
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t ret = esp_lcd_panel_draw_bitmap(
        s_panel_handle,
        x,
        y,
        x + width,
        y + height,
        slot_buf
    );
    if (ret != ESP_OK) {
        xSemaphoreGive(s_slot_sem);
    }
    return ret;
}

esp_err_t display_init(void)
{
    esp_err_t ret;

    if (s_initialized) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Initializing ST7789 (ping-pong DMA)...");

    s_slot_sem = xSemaphoreCreateCounting(LCD_DMA_SLOTS, LCD_DMA_SLOTS);
    if (s_slot_sem == NULL) {
        return ESP_ERR_NO_MEM;
    }

    for (int i = 0; i < LCD_DMA_SLOTS; i++) {
        s_dma_buffers[i] = heap_caps_malloc(
            LCD_DMA_BUFFER_SIZE * sizeof(uint16_t),
            MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL
        );
        if (s_dma_buffers[i] == NULL) {
            ESP_LOGE(TAG, "Cannot allocate LCD DMA buffer slot %d", i);
            return ESP_ERR_NO_MEM;
        }
    }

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

    spi_bus_config_t bus_config = {
        .sclk_io_num = LCD_PIN_SCK,
        .mosi_io_num = LCD_PIN_MOSI,
        .miso_io_num = LCD_PIN_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_DMA_BUFFER_SIZE * sizeof(uint16_t)
    };
    ret = spi_bus_initialize(LCD_HOST, &bus_config, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SPI bus initialization failed: %s", esp_err_to_name(ret));
        return ret;
    }

    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = LCD_PIN_DC,
        .cs_gpio_num = LCD_PIN_CS,
        .pclk_hz = LCD_PIXEL_CLOCK_HZ,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = LCD_DMA_SLOTS,
        .on_color_trans_done = lcd_color_trans_done,
        .user_ctx = s_slot_sem
    };
    ret = esp_lcd_new_panel_io_spi(
        (esp_lcd_spi_bus_handle_t)LCD_HOST,
        &io_config,
        &s_io_handle
    );
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "LCD IO initialization failed: %s", esp_err_to_name(ret));
        return ret;
    }

    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = LCD_PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16
    };
    ret = esp_lcd_new_panel_st7789(s_io_handle, &panel_config, &s_panel_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ST7789 initialization failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = esp_lcd_panel_reset(s_panel_handle);
    if (ret != ESP_OK) return ret;

    ret = esp_lcd_panel_init(s_panel_handle);
    if (ret != ESP_OK) return ret;

    ret = esp_lcd_panel_swap_xy(s_panel_handle, false);
    if (ret != ESP_OK) return ret;

    ret = esp_lcd_panel_mirror(s_panel_handle, false, false);
    if (ret != ESP_OK) return ret;

    ret = esp_lcd_panel_set_gap(s_panel_handle, 0, 0);
    if (ret != ESP_OK) return ret;

    ret = esp_lcd_panel_disp_on_off(s_panel_handle, true);
    if (ret != ESP_OK) return ret;

    s_initialized = true;
    gpio_set_level(LCD_PIN_BL, 1);

    ESP_LOGI(TAG, "ST7789 initialized successfully");
    return ESP_OK;
}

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
        int rows = rows_remaining > LCD_DMA_LINES ? LCD_DMA_LINES : rows_remaining;
        uint16_t *dma_buf = lcd_acquire_dma_slot();
        if (dma_buf == NULL) {
            return ESP_ERR_TIMEOUT;
        }
        size_t pixel_count = (size_t)width * rows;
        for (size_t i = 0; i < pixel_count; i++) {
            dma_buf[i] = swapped_color;
        }
        esp_err_t ret = lcd_submit_dma_slot(x, current_y, width, rows, dma_buf);
        if (ret != ESP_OK) {
            return ret;
        }
        current_y += rows;
        rows_remaining -= rows;
    }
    return ESP_OK;
}

esp_err_t display_draw_rgb565_box(
    const uint16_t *pixels,
    int src_width,
    int src_height,
    int x,
    int y,
    int dst_width,
    int dst_height,
    const display_box_t *box
)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (pixels == NULL || src_width <= 0 || src_height <= 0 || dst_width <= 0 || dst_height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (x < 0 || y < 0 || x + dst_width > DISPLAY_WIDTH || y + dst_height > DISPLAY_HEIGHT || dst_width > DISPLAY_WIDTH) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Center crop preserving aspect ratio */
    int crop_width = src_width;
    int crop_height = src_height;
    if ((int64_t)src_width * dst_height > (int64_t)src_height * dst_width) {
        crop_width = (int)(((int64_t)src_height * dst_width) / dst_height);
    } else {
        crop_height = (int)(((int64_t)src_width * dst_height) / dst_width);
    }
    int crop_x = (src_width - crop_width) / 2;
    int crop_y = (src_height - crop_height) / 2;

    int src_x_map[DISPLAY_WIDTH];
    for (int col = 0; col < dst_width; col++) {
        src_x_map[col] = crop_x + (int)(((int64_t)col * crop_width) / dst_width);
        if (src_x_map[col] >= src_width) {
            src_x_map[col] = src_width - 1;
        }
    }

    bool draw_box = false;
    int bx1 = 0, by1 = 0, bx2 = 0, by2 = 0;
    uint16_t box_color_swapped = 0;
    if (box != NULL && box->valid && crop_width > 0 && crop_height > 0) {
        bx1 = (int)(((int64_t)(box->x1 - crop_x) * dst_width) / crop_width);
        by1 = (int)(((int64_t)(box->y1 - crop_y) * dst_height) / crop_height);
        bx2 = (int)(((int64_t)(box->x2 - crop_x) * dst_width) / crop_width);
        by2 = (int)(((int64_t)(box->y2 - crop_y) * dst_height) / crop_height);

        if (bx1 < 0) bx1 = 0;
        if (by1 < 0) by1 = 0;
        if (bx2 >= dst_width) bx2 = dst_width - 1;
        if (by2 >= dst_height) by2 = dst_height - 1;

        if (bx2 - bx1 >= 4 && by2 - by1 >= 4) {
            draw_box = true;
            box_color_swapped = swap_color_bytes(box->color);
        }
    }

    int rows_remaining = dst_height;
    int current_y = 0;

    while (rows_remaining > 0) {
        int rows = rows_remaining > LCD_DMA_LINES ? LCD_DMA_LINES : rows_remaining;

        /* Acquire next free ping-pong slot while SPI hardware sends the previous slot */
        uint16_t *dma_buf = lcd_acquire_dma_slot();
        if (dma_buf == NULL) {
            return ESP_ERR_TIMEOUT;
        }

        for (int row = 0; row < rows; row++) {
            int dst_y = current_y + row;
            int src_y = crop_y + (int)(((int64_t)dst_y * crop_height) / dst_height);
            if (src_y >= src_height) {
                src_y = src_height - 1;
            }

            const uint16_t *src_row = &pixels[src_y * src_width];
            uint16_t *dst_row = &dma_buf[row * dst_width];

            for (int col = 0; col < dst_width; col++) {
                dst_row[col] = src_row[src_x_map[col]];
            }

            if (draw_box && dst_y >= by1 && dst_y <= by2) {
                if (dst_y <= by1 + 1 || dst_y >= by2 - 1) {
                    for (int col = bx1; col <= bx2; col++) {
                        dst_row[col] = box_color_swapped;
                    }
                } else {
                    dst_row[bx1] = box_color_swapped;
                    dst_row[bx1 + 1] = box_color_swapped;
                    dst_row[bx2 - 1] = box_color_swapped;
                    dst_row[bx2] = box_color_swapped;
                }
            }
        }

        esp_err_t ret = lcd_submit_dma_slot(x, y + current_y, dst_width, rows, dma_buf);
        if (ret != ESP_OK) {
            return ret;
        }
        current_y += rows;
        rows_remaining -= rows;
    }

    return ESP_OK;
}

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
    return display_draw_rgb565_box(pixels, src_width, src_height, x, y, dst_width, dst_height, NULL);
}

esp_err_t display_clear(uint16_t color)
{
    return display_fill_rect(0, 0, DISPLAY_WIDTH, DISPLAY_HEIGHT, color);
}

esp_err_t display_color_test(uint32_t duration_ms)
{
    static const uint16_t colors[] = {
        DISPLAY_RED, DISPLAY_GREEN, DISPLAY_BLUE, DISPLAY_WHITE,
        DISPLAY_BLACK, DISPLAY_YELLOW, DISPLAY_CYAN, DISPLAY_MAGENTA
    };
    const size_t color_count = sizeof(colors) / sizeof(colors[0]);
    for (size_t i = 0; i < color_count; i++) {
        esp_err_t ret = display_clear(colors[i]);
        if (ret != ESP_OK) return ret;
        vTaskDelay(pdMS_TO_TICKS(duration_ms));
    }
    return ESP_OK;
}

esp_err_t display_show_test_screen(void)
{
    esp_err_t ret = display_clear(DISPLAY_BLACK);
    if (ret != ESP_OK) return ret;
    ret = display_fill_rect(0, 0, 240, 40, DISPLAY_RED);
    if (ret != ESP_OK) return ret;
    ret = display_fill_rect(20, 60, 200, 50, DISPLAY_GREEN);
    if (ret != ESP_OK) return ret;
    ret = display_fill_rect(20, 130, 200, 50, DISPLAY_BLUE);
    if (ret != ESP_OK) return ret;
    ret = display_fill_rect(20, 200, 200, 50, DISPLAY_YELLOW);
    if (ret != ESP_OK) return ret;
    return display_fill_rect(0, 280, 240, 40, DISPLAY_WHITE);
}
