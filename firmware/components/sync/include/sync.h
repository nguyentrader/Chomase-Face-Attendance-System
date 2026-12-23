#ifndef SYNC_H
#define SYNC_H

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Callback invoked when the Web Dashboard requests camera enrollment or deletion.
 */
typedef void (*sync_face_action_cb_t)(const char *employee_id);

/**
 * @brief Synchronous callback invoked when the Web Dashboard uploads a 320x240 RGB565 photo.
 * @return true on success, false on failure (writes human-readable status into out_msg).
 */
typedef bool (*sync_photo_enroll_cb_t)(
    const char *employee_id,
    const uint8_t *rgb565_buf,
    int width,
    int height,
    bool reset_samples,
    bool finalize,
    char *out_msg,
    size_t out_msg_cap
);

/**
 * @brief Initialize SNTP time sync, Built-in Web Dashboard (Port 80),
 *        and Background HTTP Webhook Sync worker.
 */
esp_err_t sync_init(
    sync_face_action_cb_t on_web_enroll_cb,
    sync_face_action_cb_t on_web_delete_cb,
    sync_photo_enroll_cb_t on_web_photo_enroll_cb
);

/**
 * @brief Notify the sync worker that a new attendance record is ready to push.
 */
void sync_notify_new_record(void);

/**
 * @brief Configure external Webhook HTTP POST URL (persisted in NVS).
 */
esp_err_t sync_set_webhook_url(const char *url);

/**
 * @brief Get current external Webhook URL.
 */
void sync_get_webhook_url(char *out_url, size_t max_len);

/**
 * @brief True once SNTP has synchronized real UTC time from the Internet.
 */
bool sync_is_ntp_synced(void);

/**
 * @brief True if the built-in Web Server is running.
 */
bool sync_is_web_running(void);

/**
 * @brief True if the most recent external webhook push succeeded.
 */
bool sync_is_webhook_ok(void);

#ifdef __cplusplus
}
#endif

#endif /* SYNC_H */
