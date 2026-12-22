#ifndef DISPLAY_UI_H
#define DISPLAY_UI_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t display_ui_show_home(void);

/**
 * @brief Update the 2px border color around the camera preview area.
 */
esp_err_t display_ui_set_camera_border(uint16_t color);

/**
 * @brief Update the 2-line status banner below the camera preview (ASCII chars).
 *        Pass NULL or "" for line2 to show a single centered line.
 */
esp_err_t display_ui_set_status_banner(
    const char *line1,
    const char *line2,
    uint16_t color
);

/**
 * @brief Update up to 4 lines in the expanded info card below the camera preview
 *        (e.g. Status/Name, Employee ID, Department, Time/Score).
 */
esp_err_t display_ui_set_status_card(
    const char *line1,
    const char *line2,
    const char *line3,
    const char *line4,
    uint16_t color
);

/**
 * @brief Update the date & time header (hook for future RTC/NTP component).
 */
esp_err_t display_ui_set_datetime(const char *date_str, const char *time_str);

/**
 * @brief Update the Wi-Fi & Server status footer (hook for future network component).
 */
esp_err_t display_ui_set_connection_status(bool wifi_ok, bool server_ok);

/**
 * @brief Update the Wi-Fi & Web/Server footer with custom labels (e.g. IP address).
 */
esp_err_t display_ui_set_footer_custom(
    bool wifi_ok,
    const char *wifi_label,
    bool server_ok,
    const char *server_label
);

#ifdef __cplusplus
}
#endif

#endif
