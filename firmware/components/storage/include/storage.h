#ifndef STORAGE_H
#define STORAGE_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include "esp_err.h"
#include "common_types.h"
#include "employee.h"
#include "attendance.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Mount SPIFFS (/spiffs), allocate PSRAM caches, and load saved
 *        employees (/spiffs/employees.bin) & attendance (/spiffs/attendance.bin).
 */
esp_err_t storage_init(void);

/**
 * @brief Backend callbacks for employee_set_backend().
 */
const employee_storage_backend_t *storage_get_employee_backend(void);

/**
 * @brief Backend callbacks for attendance_set_backend().
 */
const attendance_storage_backend_t *storage_get_attendance_backend(void);

/**
 * @brief Ensure an employee record exists and is active (auto-creates if missing).
 */
esp_err_t storage_ensure_employee(
    const char *employee_id,
    const char *name,
    const char *department
);

/**
 * @brief Permanently remove an employee record by ID.
 */
esp_err_t storage_remove_employee(const char *employee_id);

/**
 * @brief Copy all stored employees into out_arr (up to max_items).
 * @return Number of items copied.
 */
size_t storage_list_employees(employee_t *out_arr, size_t max_items);

/**
 * @brief Copy attendance records newest-first into out_arr (up to max_items).
 * @return Number of records copied.
 */
size_t storage_get_recent_attendance(attendance_record_t *out_arr, size_t max_items);

/**
 * @brief Copy oldest pending (unsynced) attendance records into out_arr.
 * @return Number of pending records copied.
 */
size_t storage_get_pending_attendance(attendance_record_t *out_arr, size_t max_items);

/**
 * @brief Update sync_status for a batch of record_ids and persist to SPIFFS.
 */
esp_err_t storage_mark_synced(
    const uint32_t *record_ids,
    size_t id_count,
    sync_status_t status
);

/**
 * @brief Clear all stored attendance records.
 */
esp_err_t storage_clear_attendance(void);

size_t storage_get_employee_count(void);
size_t storage_get_attendance_count(void);
size_t storage_get_pending_count(void);

#ifdef __cplusplus
}
#endif

#endif /* STORAGE_H */
