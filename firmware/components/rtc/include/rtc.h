#ifndef RTC_H
#define RTC_H

#include <stdint.h>
#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    uint16_t year;
    uint8_t month;
    uint8_t day;

    uint8_t hour;
    uint8_t minute;
    uint8_t second;

} rtc_datetime_t;

/**
 * @brief Initialize the system clock component.
 *        (Named chomase_rtc_init to avoid colliding with ESP-IDF's internal rtc_init().)
 *
 * @return ESP_OK on success.
 */
esp_err_t chomase_rtc_init(void);

/**
 * @brief Set system time using a UTC Unix timestamp.
 *
 * @param timestamp_utc Unix timestamp in seconds.
 *
 * @return ESP_OK on success.
 */
esp_err_t rtc_set_timestamp(int64_t timestamp_utc);

/**
 * @brief Get current UTC Unix timestamp.
 *
 * @param timestamp_utc Output timestamp.
 *
 * @return ESP_OK if time is valid.
 */
esp_err_t rtc_get_timestamp(int64_t *timestamp_utc);

/**
 * @brief Get current local date and time.
 *
 * @param datetime Output local date and time.
 *
 * @return ESP_OK if time is valid.
 */
esp_err_t rtc_get_datetime(rtc_datetime_t *datetime);

/**
 * @brief Set timezone offset from UTC, in minutes.
 *
 * Example: Vietnam UTC+7 = 420.
 *
 * @param offset_minutes Timezone offset in minutes.
 *
 * @return ESP_OK on success.
 */
esp_err_t rtc_set_timezone(int16_t offset_minutes);

/**
 * @brief Check whether system time has been synchronized.
 *
 * @return true if time is valid.
 */
bool rtc_is_time_valid(void);

/**
 * @brief Convert a UTC timestamp to local date and time.
 *
 * @param timestamp_utc Input Unix timestamp.
 * @param datetime Output local date and time.
 *
 * @return ESP_OK on success.
 */
esp_err_t rtc_timestamp_to_datetime(
    int64_t timestamp_utc,
    rtc_datetime_t *datetime
);

#ifdef __cplusplus
}
#endif

#endif /* RTC_H */
