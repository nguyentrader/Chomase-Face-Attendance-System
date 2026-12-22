#include "rtc.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <sys/time.h>
#include <limits.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_log.h"

#define RTC_DEFAULT_TIMEZONE_MINUTES     420
#define RTC_MIN_VALID_TIMESTAMP          1577836800LL
#define RTC_MAX_VALID_TIMESTAMP          4102444800LL

static const char *TAG = "RTC";

static SemaphoreHandle_t rtc_mutex = NULL;

static bool rtc_initialized = false;
static bool rtc_time_valid = false;

static int16_t rtc_timezone_minutes =
    RTC_DEFAULT_TIMEZONE_MINUTES;

static bool rtc_timestamp_is_valid(int64_t timestamp)
{
    return (timestamp >= RTC_MIN_VALID_TIMESTAMP &&
            timestamp <= RTC_MAX_VALID_TIMESTAMP);
}

esp_err_t chomase_rtc_init(void)
{
    if (rtc_initialized)
    {
        return ESP_OK;
    }

    rtc_mutex = xSemaphoreCreateMutex();

    if (rtc_mutex == NULL)
    {
        ESP_LOGE(TAG, "Failed to create RTC mutex");
        return ESP_ERR_NO_MEM;
    }

    rtc_time_valid = false;
    rtc_timezone_minutes = RTC_DEFAULT_TIMEZONE_MINUTES;

    rtc_initialized = true;

    ESP_LOGI(TAG, "RTC component initialized");
    ESP_LOGI(TAG, "Default timezone: UTC+7");

    return ESP_OK;
}

esp_err_t rtc_set_timestamp(int64_t timestamp_utc)
{
    if (!rtc_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (!rtc_timestamp_is_valid(timestamp_utc))
    {
        ESP_LOGE(TAG, "Invalid UTC timestamp: %lld",
                 (long long)timestamp_utc);

        return ESP_ERR_INVALID_ARG;
    }

    struct timeval tv = {
        .tv_sec = (time_t)timestamp_utc,
        .tv_usec = 0
    };

    if (xSemaphoreTake(rtc_mutex, portMAX_DELAY) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }

    int result = settimeofday(&tv, NULL);

    if (result == 0)
    {
        rtc_time_valid = true;

        ESP_LOGI(TAG, "System time updated: %lld",
                 (long long)timestamp_utc);
    }
    else
    {
        ESP_LOGE(TAG, "Failed to update system time");
    }

    xSemaphoreGive(rtc_mutex);

    return (result == 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t rtc_get_timestamp(int64_t *timestamp_utc)
{
    if (!rtc_initialized || timestamp_utc == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(rtc_mutex, portMAX_DELAY) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }

    if (!rtc_time_valid)
    {
        xSemaphoreGive(rtc_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    struct timeval tv;

    if (gettimeofday(&tv, NULL) != 0)
    {
        xSemaphoreGive(rtc_mutex);
        return ESP_FAIL;
    }

    *timestamp_utc = (int64_t)tv.tv_sec;

    xSemaphoreGive(rtc_mutex);

    return ESP_OK;
}

esp_err_t rtc_timestamp_to_datetime(
    int64_t timestamp_utc,
    rtc_datetime_t *datetime)
{
    if (datetime == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!rtc_timestamp_is_valid(timestamp_utc))
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!rtc_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    int16_t timezone;

    if (xSemaphoreTake(rtc_mutex, portMAX_DELAY) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }

    timezone = rtc_timezone_minutes;

    xSemaphoreGive(rtc_mutex);

    int64_t local_timestamp =
        timestamp_utc + ((int64_t)timezone * 60);

    time_t local_time = (time_t)local_timestamp;

    struct tm time_info;

    if (gmtime_r(&local_time, &time_info) == NULL)
    {
        return ESP_FAIL;
    }

    datetime->year   = (uint16_t)(time_info.tm_year + 1900);
    datetime->month  = (uint8_t)(time_info.tm_mon + 1);
    datetime->day    = (uint8_t)time_info.tm_mday;

    datetime->hour   = (uint8_t)time_info.tm_hour;
    datetime->minute = (uint8_t)time_info.tm_min;
    datetime->second = (uint8_t)time_info.tm_sec;

    return ESP_OK;
}

esp_err_t rtc_get_datetime(rtc_datetime_t *datetime)
{
    if (datetime == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    int64_t timestamp;

    esp_err_t err = rtc_get_timestamp(&timestamp);

    if (err != ESP_OK)
    {
        return err;
    }

    return rtc_timestamp_to_datetime(timestamp, datetime);
}

esp_err_t rtc_set_timezone(int16_t offset_minutes)
{
    if (!rtc_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (offset_minutes < -720 || offset_minutes > 840)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(rtc_mutex, portMAX_DELAY) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }

    rtc_timezone_minutes = offset_minutes;

    xSemaphoreGive(rtc_mutex);

    ESP_LOGI(TAG, "Timezone updated: %d minutes from UTC",
             offset_minutes);

    return ESP_OK;
}

bool rtc_is_time_valid(void)
{
    if (!rtc_initialized)
    {
        return false;
    }

    if (xSemaphoreTake(rtc_mutex, portMAX_DELAY) != pdTRUE)
    {
        return false;
    }

    bool valid = rtc_time_valid;

    xSemaphoreGive(rtc_mutex);

    return valid;
}
