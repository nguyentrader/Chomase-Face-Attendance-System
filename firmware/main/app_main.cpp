/**
 * TYRANT CHOMASE - Complete AIoT Face Attendance System (ESP32-S3)
 *
 * Integrated Components (10 modules):
 * - Core 0 (camera_display_task): OV3660 QVGA Camera -> ST7789 LCD preview,
 *   flicker-free face box, live RTC clock (UTC+7), Wi-Fi & Web Dashboard IP footer.
 * - Core 1 (face_ai_task): HumanFaceDetect -> Quality Gate -> Umeyama 112x112 ->
 *   MobileFaceNet INT8 (v0.2.0-Full) -> employee + attendance (IN/OUT) + SPIFFS storage.
 * - Background (sync_task): Wi-Fi STA + SNTP time sync + Built-in Web Dashboard (Port 80)
 *   + Automatic HTTP POST JSON sync to external Webhook Server.
 */

#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <unistd.h>

#include "driver/uart.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "attendance.h"
#include "camera.h"
#include "common_types.h"
#include "display.h"
#include "display_ui.h"
#include "employee.h"
#include "face_ai.hpp"
#include "network.h"
#include "rtc.h"
#include "storage.h"
#include "sync.h"

static const char *TAG = "TYRANT_CHOMASE";

/* Camera preview rectangle on 240x320 ST7789 LCD (shifted up to y=43 to leave 101px for employee card) */
static constexpr int CAMERA_PREVIEW_X = 17;
static constexpr int CAMERA_PREVIEW_Y = 43;
static constexpr int CAMERA_PREVIEW_W = 206;
static constexpr int CAMERA_PREVIEW_H = 136;

/* Timing & attendance behavior */
static constexpr int64_t FPS_LOG_INTERVAL_US = 5000000LL;       // 5s
static constexpr int64_t RESULT_HOLD_US = 2800000LL;            // Hold IN/OUT banner 2.8s
static constexpr int64_t BOX_HOLD_US = 900000LL;                // Hold face box 0.9s
static constexpr int64_t CHECKIN_COOLDOWN_US = 5000000LL;       // 5s anti-duplicate cooldown
static constexpr uint32_t AI_IDLE_DELAY_MS = 110;               // Keep PSRAM free for LCD+Wi-Fi
static constexpr uint32_t AI_ACTIVE_DELAY_MS = 70;
static constexpr uint32_t AI_TRACK_DELAY_MS = 35;               // ~12 Hz fast box tracking during cooldown
static constexpr int TRACK_MAX_CENTER_SHIFT_PX = 75;            // Re-run recognition if a new face steps in
static constexpr size_t MAX_AI_FRAME_BYTES = 320 * 240 * 2;     // QVGA RGB565

/* Safe offline fallback epoch (2020-01-01 00:01:40 UTC) so offline IN/OUT works
 * before SNTP syncs, and SNTP moving forward to 2025/2026+ never violates monotonicity */
static constexpr int64_t OFFLINE_BOOT_TIMESTAMP_UTC = 1577836900LL;

struct UiSharedState {
    display_box_t box;
    int64_t box_expire_us;

    uint16_t border_color;
    uint16_t text_color;
    char line1[40];
    char line2[40];
    char line3[40];
    char line4[40];
    int64_t banner_expire_us;
    bool persistent;
};

struct WebActionQueue {
    bool has_enroll;
    char enroll_id[COMMON_EMPLOYEE_ID_LENGTH];
    bool has_delete;
    char delete_id[COMMON_EMPLOYEE_ID_LENGTH];

    /* Synchronous uploaded photo enrollment request from Web Dashboard */
    bool has_photo;
    char photo_id[COMMON_EMPLOYEE_ID_LENGTH];
    const uint8_t *photo_rgb565;
    int photo_w;
    int photo_h;
    bool photo_reset;
    bool photo_finalize;
    bool photo_ok;
    char photo_msg[96];
};

static tyrant_ai::FaceAiEngine g_face_ai;

/* Shared frame handover (Core 0 -> Core 1) */
static uint8_t *s_ai_frame_buf = nullptr;
static int s_ai_frame_w = 0;
static int s_ai_frame_h = 0;
static bool s_ai_busy = false;
static SemaphoreHandle_t s_frame_mutex = nullptr;
static SemaphoreHandle_t s_frame_ready_sem = nullptr;

/* Shared UI state (Core 1 -> Core 0) */
static UiSharedState s_ui_state = {};
static SemaphoreHandle_t s_ui_mutex = nullptr;

/* Thread-safe Web -> Core 1 AI action mailbox */
static WebActionQueue s_web_actions = {};
static SemaphoreHandle_t s_web_action_mutex = nullptr;
static SemaphoreHandle_t s_photo_done_sem = nullptr;

/* =========================================================
 * WEB DASHBOARD -> CORE 1 CALLBACKS
 * ========================================================= */

static void on_web_enroll_requested(const char *employee_id) {
    if (!employee_id || !s_web_action_mutex) return;
    if (xSemaphoreTake(s_web_action_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        std::snprintf(s_web_actions.enroll_id, sizeof(s_web_actions.enroll_id), "%s", employee_id);
        s_web_actions.has_enroll = true;
        xSemaphoreGive(s_web_action_mutex);
    }
}

static void on_web_delete_requested(const char *employee_id) {
    if (!employee_id || !s_web_action_mutex) return;
    if (xSemaphoreTake(s_web_action_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        std::snprintf(s_web_actions.delete_id, sizeof(s_web_actions.delete_id), "%s", employee_id);
        s_web_actions.has_delete = true;
        xSemaphoreGive(s_web_action_mutex);
    }
}

static bool on_web_photo_enroll_requested(
    const char *employee_id,
    const uint8_t *rgb565_buf,
    int width,
    int height,
    bool reset_samples,
    bool finalize,
    char *out_msg,
    size_t out_msg_cap
) {
    if (!employee_id || !rgb565_buf || !s_web_action_mutex || !s_photo_done_sem) {
        std::snprintf(out_msg, out_msg_cap, "He thong AI chua san sang");
        return false;
    }

    /* Clear any stale done signal before posting */
    xSemaphoreTake(s_photo_done_sem, 0);

    if (xSemaphoreTake(s_web_action_mutex, pdMS_TO_TICKS(200)) != pdTRUE) {
        std::snprintf(out_msg, out_msg_cap, "He thong dang ban, thu lai!");
        return false;
    }
    std::snprintf(s_web_actions.photo_id, sizeof(s_web_actions.photo_id), "%s", employee_id);
    s_web_actions.photo_rgb565 = rgb565_buf;
    s_web_actions.photo_w = width;
    s_web_actions.photo_h = height;
    s_web_actions.photo_reset = reset_samples;
    s_web_actions.photo_finalize = finalize;
    s_web_actions.photo_ok = false;
    s_web_actions.photo_msg[0] = '\0';
    s_web_actions.has_photo = true;
    xSemaphoreGive(s_web_action_mutex);

    /* Wait for Core 1 Face AI task to finish processing the uploaded image */
    if (xSemaphoreTake(s_photo_done_sem, pdMS_TO_TICKS(5000)) != pdTRUE) {
        if (xSemaphoreTake(s_web_action_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_web_actions.has_photo = false;
            xSemaphoreGive(s_web_action_mutex);
        }
        std::snprintf(out_msg, out_msg_cap, "Het thoi gian cho AI xu ly anh!");
        return false;
    }

    bool ok = false;
    if (xSemaphoreTake(s_web_action_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        ok = s_web_actions.photo_ok;
        std::snprintf(out_msg, out_msg_cap, "%s", s_web_actions.photo_msg);
        xSemaphoreGive(s_web_action_mutex);
    }
    return ok;
}

/* =========================================================
 * SERIAL CLI HELPERS (115200 baud, non-blocking)
 * ========================================================= */

static void init_serial_cli() {
#if defined(CONFIG_ESP_CONSOLE_UART_DEFAULT) || defined(CONFIG_ESP_CONSOLE_UART_CUSTOM)
    const uart_port_t uart_num = static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM);
    if (!uart_is_driver_installed(uart_num)) {
        uart_driver_install(uart_num, 1024, 0, 0, nullptr, 0);
    }
#else
    int flags = fcntl(fileno(stdin), F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fileno(stdin), F_SETFL, flags | O_NONBLOCK);
    }
#endif
}

static bool read_serial_line(std::string &line_out) {
    static std::string buf;
    uint8_t ch = 0;
#if defined(CONFIG_ESP_CONSOLE_UART_DEFAULT) || defined(CONFIG_ESP_CONSOLE_UART_CUSTOM)
    const uart_port_t uart_num = static_cast<uart_port_t>(CONFIG_ESP_CONSOLE_UART_NUM);
    while (uart_read_bytes(uart_num, &ch, 1, 0) > 0) {
#else
    while (read(fileno(stdin), &ch, 1) > 0) {
#endif
        if (ch == '\r' || ch == '\n') {
            if (!buf.empty()) {
                while (!buf.empty() && (buf.back() == ' ' || buf.back() == '\t')) {
                    buf.pop_back();
                }
                if (!buf.empty()) {
                    line_out = buf;
                    buf.clear();
                    return true;
                }
            }
        } else if (buf.size() < 160) {
            buf.push_back(static_cast<char>(ch));
        }
    }
    return false;
}

/* =========================================================
 * UI STATE HELPERS
 * ========================================================= */

static void ui_set_card(
    const char *line1,
    const char *line2,
    const char *line3,
    const char *line4,
    uint16_t text_color,
    uint16_t border_color,
    int64_t hold_us,
    bool persistent = false
) {
    if (xSemaphoreTake(s_ui_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        std::snprintf(s_ui_state.line1, sizeof(s_ui_state.line1), "%s", line1 ? line1 : "");
        std::snprintf(s_ui_state.line2, sizeof(s_ui_state.line2), "%s", line2 ? line2 : "");
        std::snprintf(s_ui_state.line3, sizeof(s_ui_state.line3), "%s", line3 ? line3 : "");
        std::snprintf(s_ui_state.line4, sizeof(s_ui_state.line4), "%s", line4 ? line4 : "");
        s_ui_state.text_color = text_color;
        s_ui_state.border_color = border_color;
        s_ui_state.persistent = persistent;
        s_ui_state.banner_expire_us = persistent ? 0 : (esp_timer_get_time() + hold_us);
        xSemaphoreGive(s_ui_mutex);
    }
}

static void ui_set_banner(
    const char *line1,
    const char *line2,
    uint16_t text_color,
    uint16_t border_color,
    int64_t hold_us,
    bool persistent = false
) {
    ui_set_card(line1, line2, "", "", text_color, border_color, hold_us, persistent);
}

static void ui_set_box(bool valid, int x1, int y1, int x2, int y2, uint16_t color) {
    if (xSemaphoreTake(s_ui_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        s_ui_state.box.valid = valid;
        s_ui_state.box.x1 = x1;
        s_ui_state.box.y1 = y1;
        s_ui_state.box.x2 = x2;
        s_ui_state.box.y2 = y2;
        s_ui_state.box.color = color;
        s_ui_state.box_expire_us = valid ? (esp_timer_get_time() + BOX_HOLD_US) : 0;
        xSemaphoreGive(s_ui_mutex);
    }
}

/* Convert string to uppercase ASCII safe for the 5x7 LCD font */
static void to_lcd_ascii(char *dst, size_t cap, const char *src) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] != '\0' && j + 1 < cap; ++i) {
        unsigned char c = static_cast<unsigned char>(src[i]);
        if (c >= 32 && c < 127) {
            dst[j++] = static_cast<char>(c);
        }
    }
    dst[j] = '\0';
}

/* =========================================================
 * CORE 0 TASK: CAMERA CAPTURE + ST7789 LCD + CLOCK/WIFI UI
 * ========================================================= */

static void camera_display_task(void *arg) {
    (void)arg;

    uint32_t frame_count = 0;
    int64_t fps_start_us = esp_timer_get_time();
    int64_t last_status_poll_us = 0;

    uint16_t last_border = 0xFFFF;
    uint16_t last_text_color = 0xFFFF;
    char last_line1[40] = {0};
    char last_line2[40] = {0};
    char last_line3[40] = {0};
    char last_line4[40] = {0};

    uint8_t last_sec = 255;
    char last_footer1[40] = {0};
    char last_footer2[40] = {0};
    bool last_wifi_ok = false;
    bool last_srv_ok = false;
    bool first_footer = true;

    while (true) {
        camera_fb_t *frame = nullptr;
        int64_t t0 = esp_timer_get_time();
        esp_err_t ret = camera_capture(&frame);
        int64_t t_cap = esp_timer_get_time();

        if (ret != ESP_OK || frame == nullptr) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        if (frame->format != PIXFORMAT_RGB565) {
            camera_release_frame(frame);
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        /* Deliver latest frame to Core 1 AI task only when Core 1 is waiting */
        if (frame->len <= MAX_AI_FRAME_BYTES && xSemaphoreTake(s_frame_mutex, 0) == pdTRUE) {
            if (!s_ai_busy) {
                std::memcpy(s_ai_frame_buf, frame->buf, frame->len);
                s_ai_frame_w = frame->width;
                s_ai_frame_h = frame->height;
                s_ai_busy = true;
                xSemaphoreGive(s_frame_ready_sem);
            }
            xSemaphoreGive(s_frame_mutex);
        }

        /* Snapshot latest UI state */
        display_box_t active_box = {};
        uint16_t target_border = DISPLAY_BLUE;
        uint16_t target_text_color = DISPLAY_YELLOW;
        char target_line1[40] = "PLEASE LOOK AT THE CAMERA";
        char target_line2[40] = "";
        char target_line3[40] = "";
        char target_line4[40] = "";

        int64_t now_us = esp_timer_get_time();
        if (xSemaphoreTake(s_ui_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
            if (s_ui_state.box.valid && now_us <= s_ui_state.box_expire_us) {
                active_box = s_ui_state.box;
            } else {
                s_ui_state.box.valid = false;
            }

            if (s_ui_state.persistent || now_us <= s_ui_state.banner_expire_us) {
                target_border = s_ui_state.border_color;
                target_text_color = s_ui_state.text_color;
                std::memcpy(target_line1, s_ui_state.line1, sizeof(target_line1));
                std::memcpy(target_line2, s_ui_state.line2, sizeof(target_line2));
                std::memcpy(target_line3, s_ui_state.line3, sizeof(target_line3));
                std::memcpy(target_line4, s_ui_state.line4, sizeof(target_line4));
            }
            xSemaphoreGive(s_ui_mutex);
        }

        /* Draw camera preview + flicker-free face bounding box */
        display_draw_rgb565_box(
            reinterpret_cast<const uint16_t *>(frame->buf),
            frame->width,
            frame->height,
            CAMERA_PREVIEW_X,
            CAMERA_PREVIEW_Y,
            CAMERA_PREVIEW_W,
            CAMERA_PREVIEW_H,
            active_box.valid ? &active_box : nullptr
        );
        int64_t t_disp = esp_timer_get_time();

        camera_release_frame(frame);

        /* Redraw border & status banner ONLY when changed */
        if (target_border != last_border) {
            display_ui_set_camera_border(target_border);
            last_border = target_border;
        }
        if (target_text_color != last_text_color ||
            std::strcmp(target_line1, last_line1) != 0 ||
            std::strcmp(target_line2, last_line2) != 0 ||
            std::strcmp(target_line3, last_line3) != 0 ||
            std::strcmp(target_line4, last_line4) != 0) {
            display_ui_set_status_card(target_line1, target_line2, target_line3, target_line4, target_text_color);
            last_text_color = target_text_color;
            std::memcpy(last_line1, target_line1, sizeof(last_line1));
            std::memcpy(last_line2, target_line2, sizeof(last_line2));
            std::memcpy(last_line3, target_line3, sizeof(last_line3));
            std::memcpy(last_line4, target_line4, sizeof(last_line4));
        }

        /* Update live RTC clock & Wi-Fi/Web IP footer (~2x per second check) */
        if (now_us - last_status_poll_us >= 500000LL) {
            last_status_poll_us = now_us;

            rtc_datetime_t dt;
            if (rtc_get_datetime(&dt) == ESP_OK && dt.second != last_sec) {
                last_sec = dt.second;
                char d_buf[16], t_buf[16];
                std::snprintf(d_buf, sizeof(d_buf), "%02u-%02u-%04u",
                              static_cast<unsigned>(dt.day),
                              static_cast<unsigned>(dt.month),
                              static_cast<unsigned>(dt.year));
                std::snprintf(t_buf, sizeof(t_buf), "%02u:%02u:%02u",
                              static_cast<unsigned>(dt.hour),
                              static_cast<unsigned>(dt.minute),
                              static_cast<unsigned>(dt.second));
                display_ui_set_datetime(d_buf, t_buf);
            }

            bool wifi_ok = network_is_connected();
            bool srv_ok = false;
            char f1[40] = {0};
            char f2[40] = {0};

            if (wifi_ok) {
                std::snprintf(f1, sizeof(f1), "WIFI CONNECTED");
                esp_netif_ip_info_t ip_info;
                if (network_get_ip_info(&ip_info) == ESP_OK) {
                    srv_ok = sync_is_web_running();
                    std::snprintf(f2, sizeof(f2), "WEB: " IPSTR, IP2STR(&ip_info.ip));
                } else {
                    std::snprintf(f2, sizeof(f2), "GETTING IP...");
                }
            } else {
                std::snprintf(f1, sizeof(f1), "WIFI OFFLINE");
                std::snprintf(f2, sizeof(f2), "LOCAL AI MODE");
            }

            if (first_footer ||
                wifi_ok != last_wifi_ok ||
                srv_ok != last_srv_ok ||
                std::strcmp(f1, last_footer1) != 0 ||
                std::strcmp(f2, last_footer2) != 0) {
                display_ui_set_footer_custom(wifi_ok, f1, srv_ok, f2);
                last_wifi_ok = wifi_ok;
                last_srv_ok = srv_ok;
                std::memcpy(last_footer1, f1, sizeof(last_footer1));
                std::memcpy(last_footer2, f2, sizeof(last_footer2));
                first_footer = false;
            }
        }

        /* Periodic FPS log */
        frame_count++;
        int64_t elapsed_us = t_disp - fps_start_us;
        if (elapsed_us >= FPS_LOG_INTERVAL_US) {
            float fps = static_cast<float>(frame_count) * 1000000.0f / static_cast<float>(elapsed_us);
            ESP_LOGI(
                TAG,
                "LCD FPS: %.2f | Capture: %lld ms | Display: %lld ms | Total: %lld ms",
                fps,
                static_cast<long long>((t_cap - t0) / 1000),
                static_cast<long long>((t_disp - t_cap) / 1000),
                static_cast<long long>((t_disp - t0) / 1000)
            );
            frame_count = 0;
            fps_start_us = t_disp;
        }

        if ((frame_count & 3U) == 0U) {
            vTaskDelay(pdMS_TO_TICKS(1));
        }
    }
}

/* =========================================================
 * CORE 1 TASK: FACE AI + ATTENDANCE + SERIAL/WEB COMMANDS
 * ========================================================= */

static void start_employee_face_enroll(const std::string &spec) {
    /* Supports either "enroll NV01" or "enroll NV01|Nguyen Van A|Engineering" */
    std::string id = spec;
    std::string name = spec;
    std::string dept = "General";

    size_t p1 = spec.find('|');
    if (p1 != std::string::npos) {
        id = spec.substr(0, p1);
        size_t p2 = spec.find('|', p1 + 1);
        if (p2 != std::string::npos) {
            name = spec.substr(p1 + 1, p2 - p1 - 1);
            dept = spec.substr(p2 + 1);
        } else {
            name = spec.substr(p1 + 1);
        }
    }

    if (id.empty()) return;
    storage_ensure_employee(id.c_str(), name.c_str(), dept.c_str());
    g_face_ai.start_enroll(id, 3);

    char l1[40];
    std::snprintf(l1, sizeof(l1), "ENROLL: %.20s", id.c_str());
    ui_set_banner(l1, "SAMPLE 0/3 - LOOK STRAIGHT", DISPLAY_CYAN, DISPLAY_CYAN, 0, true);
}

static void print_recent_logs() {
    attendance_record_t recs[10];
    size_t n = storage_get_recent_attendance(recs, 10);
    ESP_LOGI(TAG, "Recent attendance (%u total, %u pending sync):",
             static_cast<unsigned>(storage_get_attendance_count()),
             static_cast<unsigned>(storage_get_pending_count()));
    for (size_t i = 0; i < n; ++i) {
        rtc_datetime_t dt = {};
        rtc_timestamp_to_datetime(recs[i].timestamp, &dt);
        employee_t emp = {};
        if (employee_get(recs[i].employee_id, &emp) != ESP_OK) {
            std::snprintf(emp.name, sizeof(emp.name), "%s", recs[i].employee_id);
        }
        ESP_LOGI(
            TAG,
            "  #%lu | %s (%s) | %s | %02u-%02u-%04u %02u:%02u:%02u | %s",
            static_cast<unsigned long>(recs[i].record_id),
            recs[i].employee_id,
            emp.name,
            (recs[i].direction == ATTENDANCE_DIRECTION_IN) ? "IN" : "OUT",
            static_cast<unsigned>(dt.day), static_cast<unsigned>(dt.month), static_cast<unsigned>(dt.year),
            static_cast<unsigned>(dt.hour), static_cast<unsigned>(dt.minute), static_cast<unsigned>(dt.second),
            (recs[i].sync_status == SYNC_STATUS_SUCCESS) ? "SYNCED" : "LOCAL"
        );
    }
}

static void handle_commands() {
    /* 1. Process pending requests from Web Dashboard */
    if (s_web_action_mutex && xSemaphoreTake(s_web_action_mutex, 0) == pdTRUE) {
        if (s_web_actions.has_photo) {
            std::string pid = s_web_actions.photo_id;
            const uint8_t *pbuf = s_web_actions.photo_rgb565;
            int pw = s_web_actions.photo_w;
            int ph = s_web_actions.photo_h;
            bool preset = s_web_actions.photo_reset;
            bool pfin = s_web_actions.photo_finalize;
            s_web_actions.has_photo = false;
            xSemaphoreGive(s_web_action_mutex);

            std::string res_msg;
            bool ok = g_face_ai.enroll_from_rgb565_frame(pid, pbuf, pw, ph, preset, pfin, res_msg);

            if (xSemaphoreTake(s_web_action_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
                s_web_actions.photo_ok = ok;
                std::snprintf(s_web_actions.photo_msg, sizeof(s_web_actions.photo_msg), "%s", res_msg.c_str());
                xSemaphoreGive(s_web_action_mutex);
            }
            if (ok && pfin) {
                char l1[40];
                std::snprintf(l1, sizeof(l1), "SAVED: %.20s", pid.c_str());
                ui_set_banner(l1, "WEB PHOTO ENROLLED", DISPLAY_GREEN, DISPLAY_GREEN, RESULT_HOLD_US, false);
            }
            if (s_photo_done_sem) {
                xSemaphoreGive(s_photo_done_sem);
            }
        } else if (s_web_actions.has_enroll) {
            std::string eid = s_web_actions.enroll_id;
            s_web_actions.has_enroll = false;
            xSemaphoreGive(s_web_action_mutex);
            g_face_ai.start_enroll(eid, 3);
            char l1[40];
            std::snprintf(l1, sizeof(l1), "ENROLL: %.20s", eid.c_str());
            ui_set_banner(l1, "SAMPLE 0/3 - LOOK STRAIGHT", DISPLAY_CYAN, DISPLAY_CYAN, 0, true);
        } else if (s_web_actions.has_delete) {
            std::string did = s_web_actions.delete_id;
            s_web_actions.has_delete = false;
            xSemaphoreGive(s_web_action_mutex);
            g_face_ai.delete_person(did);
            ui_set_banner("DELETED PROFILE", did.c_str(), DISPLAY_YELLOW, DISPLAY_BLUE, 2000000LL, false);
        } else {
            xSemaphoreGive(s_web_action_mutex);
        }
    }

    /* 2. Process Serial Monitor CLI commands */
    std::string cmd;
    while (read_serial_line(cmd)) {
        if (cmd.rfind("enroll ", 0) == 0 && cmd.size() > 7) {
            start_employee_face_enroll(cmd.substr(7));
        } else if (cmd == "cancel") {
            g_face_ai.cancel_enroll();
            ui_set_banner("ENROLL CANCELED", "", DISPLAY_YELLOW, DISPLAY_BLUE, 1500000LL, false);
        } else if (cmd == "scan") {
            network_scan_and_log();
        } else if (cmd == "wifi ap") {
            network_start_ap();
        } else if (cmd.rfind("wifi ", 0) == 0 && cmd.size() > 5) {
            std::string rest = cmd.substr(5);
            /* Support both "wifi SSID|Password" (if SSID has spaces) and "wifi SSID Password" */
            size_t sep = rest.find('|');
            if (sep == std::string::npos) {
                sep = rest.find(' ');
            }
            std::string ssid = (sep == std::string::npos) ? rest : rest.substr(0, sep);
            std::string pass = (sep == std::string::npos) ? "" : rest.substr(sep + 1);
            network_set_credentials(ssid.c_str(), pass.c_str());
        } else if (cmd.rfind("server ", 0) == 0 && cmd.size() > 7) {
            std::string url = cmd.substr(7);
            if (url == "clear" || url == "off") url.clear();
            sync_set_webhook_url(url.c_str());
        } else if (cmd == "sync") {
            sync_notify_new_record();
            ESP_LOGI(TAG, "Triggered webhook sync.");
        } else if (cmd == "logs") {
            print_recent_logs();
        } else if (cmd == "list") {
            g_face_ai.list_people();
        } else if (cmd.rfind("delete ", 0) == 0 && cmd.size() > 7) {
            std::string target = cmd.substr(7);
            storage_remove_employee(target.c_str());
            if (g_face_ai.delete_person(target)) {
                ui_set_banner("DELETED PROFILE", target.c_str(), DISPLAY_YELLOW, DISPLAY_BLUE, 2000000LL, false);
            }
        } else if (cmd == "clear") {
            g_face_ai.clear_gallery();
            storage_clear_attendance();
            ui_set_banner("CLEARED ALL DATA", "0 PROFILES", DISPLAY_YELLOW, DISPLAY_BLUE, 2000000LL, false);
        } else if (cmd == "profile") {
            g_face_ai.profile();
        } else if (cmd == "mem") {
            tyrant_ai::FaceAiEngine::print_memory_usage();
            if (network_is_connected()) {
                esp_netif_ip_info_t ip;
                if (network_get_ip_info(&ip) == ESP_OK) {
                    ESP_LOGI(TAG, "Web Dashboard: http://" IPSTR "/", IP2STR(&ip.ip));
                }
            }
        } else {
            ESP_LOGI(TAG, "Commands: enroll <ID> | enroll <ID>|<Name>|<Dept> | wifi <SSID> <Pass> | "
                          "server <URL> | logs | list | delete <ID> | clear | profile | mem");
        }
    }
}

static void face_ai_task(void *arg) {
    (void)arg;

    std::string last_checked_in_id;
    int64_t last_checked_in_us = 0;
    uint16_t last_checked_in_color = DISPLAY_GREEN;
    bool has_tracked_face = false;
    int tracked_cx = 0;
    int tracked_cy = 0;
    int lost_track_frames = 0;

    auto release_slot_after = [](uint32_t delay_ms) {
        if (delay_ms > 0) {
            vTaskDelay(pdMS_TO_TICKS(delay_ms));
        }
        if (xSemaphoreTake(s_frame_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            s_ai_busy = false;
            xSemaphoreGive(s_frame_mutex);
        }
    };

    while (true) {
        handle_commands();

        if (xSemaphoreTake(s_frame_ready_sem, pdMS_TO_TICKS(50)) != pdTRUE) {
            continue;
        }

        int w = 0;
        int h = 0;
        if (xSemaphoreTake(s_frame_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            w = s_ai_frame_w;
            h = s_ai_frame_h;
            xSemaphoreGive(s_frame_mutex);
        }

        int64_t now_before_us = esp_timer_get_time();
        bool try_fast_track = has_tracked_face &&
                              !g_face_ai.is_enrolling() &&
                              !last_checked_in_id.empty() &&
                              ((now_before_us - last_checked_in_us) < CHECKIN_COOLDOWN_US);

        tyrant_ai::FaceAiResult res = g_face_ai.process_rgb565_frame(
            s_ai_frame_buf, w, h, /*detect_only=*/try_fast_track
        );

        if (!res.face_detected) {
            if (has_tracked_face && ++lost_track_frames >= 4) {
                has_tracked_face = false;
            }
            release_slot_after(AI_IDLE_DELAY_MS);
            continue;
        }
        lost_track_frames = 0;

        /* Fast cooldown tracking path (~40ms HumanFaceDetect only, skips 388ms face.espdl) */
        if (try_fast_track && res.detect_only) {
            int cx = (res.box_x1 + res.box_x2) / 2;
            int cy = (res.box_y1 + res.box_y2) / 2;
            int dx = (cx > tracked_cx) ? (cx - tracked_cx) : (tracked_cx - cx);
            int dy = (cy > tracked_cy) ? (cy - tracked_cy) : (tracked_cy - cy);

            if (dx <= TRACK_MAX_CENTER_SHIFT_PX && dy <= TRACK_MAX_CENTER_SHIFT_PX) {
                tracked_cx = cx;
                tracked_cy = cy;
                ui_set_box(true, res.box_x1, res.box_y1, res.box_x2, res.box_y2, last_checked_in_color);
                release_slot_after(AI_TRACK_DELAY_MS);
                continue;
            }

            /* Large position jump -> a different person may have stepped in! Run full recognition now */
            has_tracked_face = false;
            res = g_face_ai.process_rgb565_frame(s_ai_frame_buf, w, h, /*detect_only=*/false);
            if (!res.face_detected) {
                release_slot_after(AI_IDLE_DELAY_MS);
                continue;
            }
        }

        if (!res.quality_passed) {
            ui_set_box(true, res.box_x1, res.box_y1, res.box_x2, res.box_y2, DISPLAY_YELLOW);
            if (!g_face_ai.is_enrolling()) {
                char hint[40];
                std::snprintf(hint, sizeof(hint), "ADJUST: %s", res.quality_reject_reason);
                ui_set_banner(hint, "HOLD STILL / GOOD LIGHT", DISPLAY_YELLOW, DISPLAY_YELLOW, 900000LL, false);
            }
            release_slot_after(AI_IDLE_DELAY_MS);
            continue;
        }

        if (res.enrolling) {
            has_tracked_face = false;
            ui_set_box(true, res.box_x1, res.box_y1, res.box_x2, res.box_y2, DISPLAY_CYAN);
            if (res.enroll_completed) {
                employee_t existing = {};
                if (employee_get(res.enroll_name.c_str(), &existing) != ESP_OK) {
                    storage_ensure_employee(res.enroll_name.c_str(), res.enroll_name.c_str(), "General");
                }
                char l1[40];
                std::snprintf(l1, sizeof(l1), "SAVED: %.20s", res.enroll_name.c_str());
                ui_set_banner(l1, "READY FOR ATTENDANCE", DISPLAY_GREEN, DISPLAY_GREEN, RESULT_HOLD_US, false);
            } else {
                char l1[40], l2[40];
                std::snprintf(l1, sizeof(l1), "ENROLL: %.20s", res.enroll_name.c_str());
                std::snprintf(l2, sizeof(l2), "SAMPLE %d/%d", res.enroll_progress, res.enroll_target);
                ui_set_banner(l1, l2, DISPLAY_CYAN, DISPLAY_CYAN, 0, true);
            }
            release_slot_after(AI_ACTIVE_DELAY_MS);
            continue;
        }

        /* Recognition + Business Attendance Processing */
        if (res.recognized) {
            int64_t now_us = esp_timer_get_time();
            bool in_cooldown = (res.label == last_checked_in_id) &&
                               ((now_us - last_checked_in_us) < CHECKIN_COOLDOWN_US);

            employee_t emp = {};
            if (employee_get(res.label.c_str(), &emp) != ESP_OK) {
                storage_ensure_employee(res.label.c_str(), res.label.c_str(), "General");
                employee_get(res.label.c_str(), &emp);
            }

            char ascii_name[28];
            to_lcd_ascii(ascii_name, sizeof(ascii_name),
                         emp.name[0] != '\0' ? emp.name : res.label.c_str());

            tracked_cx = (res.box_x1 + res.box_x2) / 2;
            tracked_cy = (res.box_y1 + res.box_y2) / 2;
            has_tracked_face = true;

            if (!in_cooldown) {
                attendance_record_t rec = {};
                esp_err_t att_err = attendance_process(res.label.c_str(), &rec);

                if (att_err == ESP_OK) {
                    last_checked_in_id = res.label;
                    last_checked_in_us = now_us;

                    bool is_in = (rec.direction == ATTENDANCE_DIRECTION_IN);
                    uint16_t accent = is_in ? DISPLAY_GREEN : DISPLAY_CYAN;
                    last_checked_in_color = accent;

                    rtc_datetime_t dt = {};
                    rtc_timestamp_to_datetime(rec.timestamp, &dt);

                    char ascii_id[28], ascii_dept[28];
                    to_lcd_ascii(ascii_id, sizeof(ascii_id),
                                 emp.employee_id[0] != '\0' ? emp.employee_id : res.label.c_str());
                    to_lcd_ascii(ascii_dept, sizeof(ascii_dept),
                                 emp.department[0] != '\0' ? emp.department : "GENERAL");

                    char l1[40], l2[40], l3[40], l4[40];
                    std::snprintf(l1, sizeof(l1), "%s: %.20s", is_in ? "IN" : "OUT", ascii_name);
                    std::snprintf(l2, sizeof(l2), "ID: %.24s", ascii_id);
                    std::snprintf(l3, sizeof(l3), "DEPT: %.22s", ascii_dept);
                    std::snprintf(l4, sizeof(l4), "%02u:%02u:%02u  SCORE: %.2f",
                                  static_cast<unsigned>(dt.hour),
                                  static_cast<unsigned>(dt.minute),
                                  static_cast<unsigned>(dt.second),
                                  res.score);

                    ui_set_box(true, res.box_x1, res.box_y1, res.box_x2, res.box_y2, accent);
                    ui_set_card(l1, l2, l3, l4, accent, accent, RESULT_HOLD_US, false);

                    ESP_LOGI(
                        TAG,
                        "[CHAM CONG #%lu] %s (%s) -> %s | cosine=%.4f | det=%.1fms align=%.1fms mfn=%.1fms total=%.1fms",
                        static_cast<unsigned long>(rec.record_id),
                        res.label.c_str(),
                        emp.name,
                        is_in ? "CHECK-IN" : "CHECK-OUT",
                        res.score,
                        res.det_ms,
                        res.align_ms,
                        res.infer_ms,
                        res.total_ms
                    );

                    sync_notify_new_record();
                } else {
                    has_tracked_face = false;
                    ui_set_box(true, res.box_x1, res.box_y1, res.box_x2, res.box_y2, DISPLAY_YELLOW);
                    ui_set_banner("EMPLOYEE INACTIVE", ascii_name, DISPLAY_YELLOW, DISPLAY_YELLOW, RESULT_HOLD_US, false);
                }
            } else {
                ui_set_box(true, res.box_x1, res.box_y1, res.box_x2, res.box_y2, last_checked_in_color);
            }
        } else {
            has_tracked_face = false;
            ui_set_box(true, res.box_x1, res.box_y1, res.box_x2, res.box_y2, DISPLAY_RED);

            char l2[40];
            std::snprintf(l2, sizeof(l2), "SCORE: %.2f  NOT IN LIST", res.score);
            ui_set_banner("UNKNOWN FACE", l2, DISPLAY_RED, DISPLAY_RED, RESULT_HOLD_US, false);

            ESP_LOGI(
                TAG,
                "[CHAM CONG] %s | cosine=%.4f | det=%.1fms align=%.1fms mfn=%.1fms total=%.1fms",
                res.label.c_str(), res.score, res.det_ms, res.align_ms, res.infer_ms, res.total_ms
            );
        }

        release_slot_after(AI_ACTIVE_DELAY_MS);
    }
}

/* =========================================================
 * APPLICATION ENTRY POINT
 * ========================================================= */

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "===============================================");
    ESP_LOGI(TAG, "  TYRANT CHOMASE - FULL AIoT ATTENDANCE SYSTEM");
    ESP_LOGI(TAG, "===============================================");

    init_serial_cli();

    /* 1. Initialize ST7789 LCD & Home UI */
    if (display_init() != ESP_OK) {
        ESP_LOGE(TAG, "Display initialization failed!");
        return;
    }
    display_ui_show_home();

    /* 2. Initialize SPIFFS Storage + RTC + Employee + Attendance */
    if (storage_init() != ESP_OK) {
        ESP_LOGE(TAG, "Storage initialization failed!");
        return;
    }
    ESP_ERROR_CHECK(chomase_rtc_init());

    /* Seed monotonic offline clock so attendance works immediately even before Wi-Fi/NTP */
    attendance_record_t last_rec = {};
    int64_t seed_ts = OFFLINE_BOOT_TIMESTAMP_UTC;
    if (storage_get_recent_attendance(&last_rec, 1) == 1 && last_rec.timestamp >= seed_ts) {
        seed_ts = last_rec.timestamp + 10;
    }
    rtc_set_timestamp(seed_ts);

    ESP_ERROR_CHECK(employee_set_backend(storage_get_employee_backend()));
    ESP_ERROR_CHECK(employee_init());

    ESP_ERROR_CHECK(attendance_set_backend(storage_get_attendance_backend()));
    ESP_ERROR_CHECK(attendance_init());

    /* 3. Initialize Face AI Engine & sync existing face profiles into employee DB */
    if (!g_face_ai.init(true)) {
        ESP_LOGE(TAG, "Face AI initialization failed!");
        display_ui_set_camera_border(DISPLAY_RED);
        display_ui_set_status_banner("AI INIT FAILED", "CHECK SERIAL LOG", DISPLAY_RED);
        return;
    }
    /* Only create a default employee entry if a face profile has NO record in employees.bin yet.
     * Existing employees keep their saved Name, Department, and Active/Locked state across reboots! */
    for (const auto &fname : g_face_ai.get_enrolled_names()) {
        employee_t existing = {};
        if (employee_get(fname.c_str(), &existing) != ESP_OK) {
            storage_ensure_employee(fname.c_str(), fname.c_str(), "General");
        }
    }

    /* 4. Initialize Camera (OV3660/OV2640 QVGA 320x240 RGB565, Internal SRAM DMA) */
    if (camera_init() != ESP_OK) {
        ESP_LOGE(TAG, "Camera initialization failed!");
        display_ui_set_camera_border(DISPLAY_RED);
        display_ui_set_status_banner("CAMERA FAILED", "CHECK CABLE / PINS", DISPLAY_RED);
        return;
    }

    /* 5. Allocate synchronization resources */
    s_ai_frame_buf = static_cast<uint8_t *>(
        heap_caps_malloc(MAX_AI_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
    );
    s_frame_mutex = xSemaphoreCreateMutex();
    s_frame_ready_sem = xSemaphoreCreateBinary();
    s_ui_mutex = xSemaphoreCreateMutex();
    s_web_action_mutex = xSemaphoreCreateMutex();
    s_photo_done_sem = xSemaphoreCreateBinary();

    if (!s_ai_frame_buf || !s_frame_mutex || !s_frame_ready_sem ||
        !s_ui_mutex || !s_web_action_mutex || !s_photo_done_sem) {
        ESP_LOGE(TAG, "Failed to allocate system synchronization resources!");
        return;
    }

    /* 6. Start Wi-Fi STA + SNTP + Built-in Web Dashboard (Port 80) + Webhook Sync */
    if (network_init() == ESP_OK) {
        sync_init(on_web_enroll_requested, on_web_delete_requested, on_web_photo_enroll_requested);
    } else {
        ESP_LOGW(TAG, "Wi-Fi unavailable; continuing in Local Offline AI mode.");
    }

    display_ui_set_camera_border(DISPLAY_BLUE);
    display_ui_set_status_banner("PLEASE LOOK AT THE CAMERA", "", DISPLAY_YELLOW);

    ESP_LOGI(TAG, "All modules active! Serial CLI (115200): wifi <SSID> <Pass> | server <URL> | "
                  "enroll <ID>|<Name>|<Dept> | logs | list | delete <ID> | clear | mem");
    tyrant_ai::FaceAiEngine::print_memory_usage();

    /* 7. Launch Dual-Core Tasks */
    xTaskCreatePinnedToCore(camera_display_task, "cam_lcd_task", 4096, nullptr, 5, nullptr, 0);
    xTaskCreatePinnedToCore(face_ai_task, "face_ai_task", 16384, nullptr, 4, nullptr, 1);
}
