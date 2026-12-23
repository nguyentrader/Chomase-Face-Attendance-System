#include "storage.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_spiffs.h"

#include "common_config.h"

static const char *TAG = "STORAGE";

#define EMPLOYEES_FILE_PATH   "/spiffs/employees.bin"
#define ATTENDANCE_FILE_PATH  "/spiffs/attendance.bin"

#define EMP_FILE_MAGIC        0x31504D45UL  /* 'EMP1' */
#define ATT_FILE_MAGIC        0x31545441UL  /* 'ATT1' */

static SemaphoreHandle_t s_mutex = NULL;
static bool s_initialized = false;

/* PSRAM-backed caches (0 KB Internal SRAM impact) */
static employee_t *s_employees = NULL;
static size_t s_emp_count = 0;

static attendance_record_t *s_records = NULL;
static size_t s_rec_count = 0;
static uint32_t s_next_record_id = 1;

/* =========================================================
 * SPIFFS PERSISTENCE HELPERS (called with s_mutex held)
 * ========================================================= */

static esp_err_t save_employees_locked(void)
{
    FILE *f = fopen(EMPLOYEES_FILE_PATH, "wb");
    if (!f) {
        ESP_LOGE(TAG, "Failed to open %s for writing", EMPLOYEES_FILE_PATH);
        return ESP_FAIL;
    }

    uint32_t magic = EMP_FILE_MAGIC;
    uint32_t count = (uint32_t)s_emp_count;
    bool ok = (fwrite(&magic, sizeof(magic), 1, f) == 1) &&
              (fwrite(&count, sizeof(count), 1, f) == 1);
    if (ok && count > 0) {
        ok = (fwrite(s_employees, sizeof(employee_t), count, f) == count);
    }
    fclose(f);
    return ok ? ESP_OK : ESP_FAIL;
}

static void load_employees_locked(void)
{
    s_emp_count = 0;
    FILE *f = fopen(EMPLOYEES_FILE_PATH, "rb");
    if (!f) {
        return;
    }

    uint32_t magic = 0;
    uint32_t count = 0;
    if (fread(&magic, sizeof(magic), 1, f) == 1 &&
        magic == EMP_FILE_MAGIC &&
        fread(&count, sizeof(count), 1, f) == 1 &&
        count <= CHOMASE_MAX_EMPLOYEES) {
        if (count == 0 || fread(s_employees, sizeof(employee_t), count, f) == count) {
            s_emp_count = (size_t)count;
        }
    }
    fclose(f);
}

static esp_err_t save_attendance_locked(void)
{
    FILE *f = fopen(ATTENDANCE_FILE_PATH, "wb");
    if (!f) {
        ESP_LOGE(TAG, "Failed to open %s for writing", ATTENDANCE_FILE_PATH);
        return ESP_FAIL;
    }

    uint32_t magic = ATT_FILE_MAGIC;
    uint32_t next_id = s_next_record_id;
    uint32_t count = (uint32_t)s_rec_count;
    bool ok = (fwrite(&magic, sizeof(magic), 1, f) == 1) &&
              (fwrite(&next_id, sizeof(next_id), 1, f) == 1) &&
              (fwrite(&count, sizeof(count), 1, f) == 1);
    if (ok && count > 0) {
        ok = (fwrite(s_records, sizeof(attendance_record_t), count, f) == count);
    }
    fclose(f);
    return ok ? ESP_OK : ESP_FAIL;
}

static void load_attendance_locked(void)
{
    s_rec_count = 0;
    s_next_record_id = 1;

    FILE *f = fopen(ATTENDANCE_FILE_PATH, "rb");
    if (!f) {
        return;
    }

    uint32_t magic = 0;
    uint32_t next_id = 1;
    uint32_t count = 0;
    if (fread(&magic, sizeof(magic), 1, f) == 1 &&
        magic == ATT_FILE_MAGIC &&
        fread(&next_id, sizeof(next_id), 1, f) == 1 &&
        fread(&count, sizeof(count), 1, f) == 1 &&
        count <= CHOMASE_MAX_ATTENDANCE_RECORDS) {
        if (count == 0 || fread(s_records, sizeof(attendance_record_t), count, f) == count) {
            s_rec_count = (size_t)count;
            s_next_record_id = (next_id > 0) ? next_id : (count + 1);
        }
    }
    fclose(f);
}

/* =========================================================
 * BACKEND CALLBACKS FOR employee & attendance COMPONENTS
 * ========================================================= */

static esp_err_t backend_emp_get(const char *employee_id, employee_t *employee)
{
    if (!s_initialized || !employee_id || !employee) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t ret = ESP_ERR_NOT_FOUND;
    for (size_t i = 0; i < s_emp_count; i++) {
        if (strncmp(s_employees[i].employee_id, employee_id, COMMON_EMPLOYEE_ID_LENGTH) == 0) {
            *employee = s_employees[i];
            ret = ESP_OK;
            break;
        }
    }

    xSemaphoreGive(s_mutex);
    return ret;
}

static esp_err_t backend_emp_save(const employee_t *employee)
{
    if (!s_initialized || !employee) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t ret = ESP_OK;
    bool updated = false;
    for (size_t i = 0; i < s_emp_count; i++) {
        if (strncmp(s_employees[i].employee_id, employee->employee_id, COMMON_EMPLOYEE_ID_LENGTH) == 0) {
            s_employees[i] = *employee;
            updated = true;
            break;
        }
    }

    if (!updated) {
        if (s_emp_count >= CHOMASE_MAX_EMPLOYEES) {
            xSemaphoreGive(s_mutex);
            return ESP_ERR_NO_MEM;
        }
        s_employees[s_emp_count++] = *employee;
    }

    ret = save_employees_locked();
    xSemaphoreGive(s_mutex);
    return ret;
}

static esp_err_t backend_att_get_latest(const char *employee_id, attendance_record_t *record)
{
    if (!s_initialized || !employee_id || !record) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t ret = ESP_ERR_NOT_FOUND;
    for (size_t idx = s_rec_count; idx > 0; idx--) {
        const attendance_record_t *r = &s_records[idx - 1];
        if (strncmp(r->employee_id, employee_id, COMMON_EMPLOYEE_ID_LENGTH) == 0) {
            *record = *r;
            ret = ESP_OK;
            break;
        }
    }

    xSemaphoreGive(s_mutex);
    return ret;
}

static esp_err_t backend_att_append(attendance_record_t *record)
{
    if (!s_initialized || !record) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    record->record_id = s_next_record_id++;

    /* Sliding window if capacity (1000) is full */
    if (s_rec_count >= CHOMASE_MAX_ATTENDANCE_RECORDS) {
        memmove(&s_records[0], &s_records[1],
                (CHOMASE_MAX_ATTENDANCE_RECORDS - 1) * sizeof(attendance_record_t));
        s_rec_count = CHOMASE_MAX_ATTENDANCE_RECORDS - 1;
    }

    s_records[s_rec_count++] = *record;
    esp_err_t ret = save_attendance_locked();

    xSemaphoreGive(s_mutex);
    return ret;
}

static const employee_storage_backend_t s_emp_backend = {
    .get = backend_emp_get,
    .save = backend_emp_save,
};

static const attendance_storage_backend_t s_att_backend = {
    .get_latest = backend_att_get_latest,
    .append = backend_att_append,
};

/* =========================================================
 * PUBLIC API
 * ========================================================= */

esp_err_t storage_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    if (!esp_spiffs_mounted("storage")) {
        esp_vfs_spiffs_conf_t conf = {
            .base_path = "/spiffs",
            .partition_label = "storage",
            .max_files = 8,
            .format_if_mount_failed = true,
        };
        esp_err_t ret = esp_vfs_spiffs_register(&conf);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "SPIFFS mount failed: %s", esp_err_to_name(ret));
            return ret;
        }
    }

    s_mutex = xSemaphoreCreateMutex();
    if (!s_mutex) {
        return ESP_ERR_NO_MEM;
    }

    s_employees = (employee_t *)heap_caps_calloc(
        CHOMASE_MAX_EMPLOYEES, sizeof(employee_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
    );
    s_records = (attendance_record_t *)heap_caps_calloc(
        CHOMASE_MAX_ATTENDANCE_RECORDS, sizeof(attendance_record_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
    );
    if (!s_employees || !s_records) {
        ESP_LOGE(TAG, "Failed to allocate PSRAM storage caches");
        return ESP_ERR_NO_MEM;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    load_employees_locked();
    load_attendance_locked();
    xSemaphoreGive(s_mutex);

    s_initialized = true;
    ESP_LOGI(TAG, "Initialized: %u employees, %u attendance records loaded from SPIFFS",
             (unsigned)s_emp_count, (unsigned)s_rec_count);
    return ESP_OK;
}

const employee_storage_backend_t *storage_get_employee_backend(void)
{
    return &s_emp_backend;
}

const attendance_storage_backend_t *storage_get_attendance_backend(void)
{
    return &s_att_backend;
}

esp_err_t storage_ensure_employee(
    const char *employee_id,
    const char *name,
    const char *department
)
{
    if (!employee_id || employee_id[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    employee_t emp;
    memset(&emp, 0, sizeof(emp));
    if (backend_emp_get(employee_id, &emp) == ESP_OK) {
        bool changed = false;
        if (!emp.is_active) {
            emp.is_active = true;
            changed = true;
        }
        if (name && name[0] != '\0' && strcmp(emp.name, name) != 0) {
            snprintf(emp.name, sizeof(emp.name), "%s", name);
            changed = true;
        }
        if (department && department[0] != '\0' && strcmp(emp.department, department) != 0) {
            snprintf(emp.department, sizeof(emp.department), "%s", department);
            changed = true;
        }
        return changed ? backend_emp_save(&emp) : ESP_OK;
    }

    snprintf(emp.employee_id, sizeof(emp.employee_id), "%s", employee_id);
    snprintf(emp.name, sizeof(emp.name), "%s", (name && name[0] != '\0') ? name : employee_id);
    snprintf(emp.department, sizeof(emp.department), "%s",
             (department && department[0] != '\0') ? department : "General");
    emp.is_active = true;
    return backend_emp_save(&emp);
}

esp_err_t storage_remove_employee(const char *employee_id)
{
    if (!s_initialized || !employee_id) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t ret = ESP_ERR_NOT_FOUND;
    for (size_t i = 0; i < s_emp_count; i++) {
        if (strncmp(s_employees[i].employee_id, employee_id, COMMON_EMPLOYEE_ID_LENGTH) == 0) {
            if (i + 1 < s_emp_count) {
                memmove(&s_employees[i], &s_employees[i + 1],
                        (s_emp_count - i - 1) * sizeof(employee_t));
            }
            s_emp_count--;
            ret = save_employees_locked();
            break;
        }
    }

    xSemaphoreGive(s_mutex);
    return ret;
}

size_t storage_list_employees(employee_t *out_arr, size_t max_items)
{
    if (!s_initialized || !out_arr || max_items == 0) {
        return 0;
    }
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return 0;
    }

    size_t n = (s_emp_count < max_items) ? s_emp_count : max_items;
    if (n > 0) {
        memcpy(out_arr, s_employees, n * sizeof(employee_t));
    }
    xSemaphoreGive(s_mutex);
    return n;
}

size_t storage_get_recent_attendance(attendance_record_t *out_arr, size_t max_items)
{
    if (!s_initialized || !out_arr || max_items == 0) {
        return 0;
    }
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return 0;
    }

    size_t count = 0;
    for (size_t idx = s_rec_count; idx > 0 && count < max_items; idx--) {
        out_arr[count++] = s_records[idx - 1];
    }
    xSemaphoreGive(s_mutex);
    return count;
}

size_t storage_get_pending_attendance(attendance_record_t *out_arr, size_t max_items)
{
    if (!s_initialized || !out_arr || max_items == 0) {
        return 0;
    }
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return 0;
    }

    size_t count = 0;
    for (size_t i = 0; i < s_rec_count && count < max_items; i++) {
        if (s_records[i].sync_status != SYNC_STATUS_SUCCESS) {
            out_arr[count++] = s_records[i];
        }
    }
    xSemaphoreGive(s_mutex);
    return count;
}

esp_err_t storage_mark_synced(
    const uint32_t *record_ids,
    size_t id_count,
    sync_status_t status
)
{
    if (!s_initialized || !record_ids || id_count == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    bool changed = false;
    for (size_t k = 0; k < id_count; k++) {
        uint32_t target_id = record_ids[k];
        for (size_t i = 0; i < s_rec_count; i++) {
            if (s_records[i].record_id == target_id && s_records[i].sync_status != status) {
                s_records[i].sync_status = status;
                changed = true;
                break;
            }
        }
    }

    esp_err_t ret = changed ? save_attendance_locked() : ESP_OK;
    xSemaphoreGive(s_mutex);
    return ret;
}

esp_err_t storage_clear_attendance(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    s_rec_count = 0;
    s_next_record_id = 1;
    esp_err_t ret = save_attendance_locked();
    xSemaphoreGive(s_mutex);
    return ret;
}

size_t storage_get_employee_count(void)
{
    return s_emp_count;
}

size_t storage_get_attendance_count(void)
{
    return s_rec_count;
}

size_t storage_get_pending_count(void)
{
    if (!s_initialized) return 0;
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) return 0;
    size_t pending = 0;
    for (size_t i = 0; i < s_rec_count; i++) {
        if (s_records[i].sync_status != SYNC_STATUS_SUCCESS) {
            pending++;
        }
    }
    xSemaphoreGive(s_mutex);
    return pending;
}
