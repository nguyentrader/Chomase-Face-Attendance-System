#include "attendance.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "employee.h"
#include "rtc.h"

static const char *TAG = "ATTENDANCE";

static attendance_storage_backend_t storage_backend;

static SemaphoreHandle_t attendance_mutex = NULL;

static bool backend_registered = false;
static bool attendance_initialized = false;


/* Kiểm tra employee_id có hợp lệ hay không. */
static bool attendance_validate_employee_id(const char *employee_id)
{
    size_t length;

    if (employee_id == NULL)
    {
        return false;
    }

    length = strnlen(employee_id, COMMON_EMPLOYEE_ID_LENGTH);

    if (length == 0 || length >= COMMON_EMPLOYEE_ID_LENGTH)
    {
        return false;
    }

    return true;
}


/* Kiểm tra bản ghi lấy từ storage. */
static bool attendance_validate_record(
    const attendance_record_t *record
)
{
    if (record == NULL)
    {
        return false;
    }

    if (record->direction != ATTENDANCE_DIRECTION_IN &&
        record->direction != ATTENDANCE_DIRECTION_OUT)
    {
        return false;
    }

    if (record->timestamp <= 0)
    {
        return false;
    }

    return true;
}


esp_err_t attendance_set_backend(
    const attendance_storage_backend_t *backend
)
{
    if (backend == NULL ||
        backend->get_latest == NULL ||
        backend->append == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (attendance_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    storage_backend = *backend;
    backend_registered = true;

    ESP_LOGI(TAG, "Storage backend registered");

    return ESP_OK;
}


esp_err_t attendance_init(void)
{
    if (attendance_initialized)
    {
        return ESP_OK;
    }

    if (!backend_registered)
    {
        ESP_LOGE(TAG, "Storage backend has not been registered");
        return ESP_ERR_INVALID_STATE;
    }

    attendance_mutex = xSemaphoreCreateMutex();

    if (attendance_mutex == NULL)
    {
        ESP_LOGE(TAG, "Cannot create attendance mutex");
        return ESP_ERR_NO_MEM;
    }

    attendance_initialized = true;

    ESP_LOGI(TAG, "Attendance component initialized");

    return ESP_OK;
}


esp_err_t attendance_get_latest(
    const char *employee_id,
    attendance_record_t *record
)
{
    esp_err_t ret;

    if (!attendance_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (!attendance_validate_employee_id(employee_id) ||
        record == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(attendance_mutex, portMAX_DELAY) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }

    ret = storage_backend.get_latest(employee_id, record);

    if (ret == ESP_OK && !attendance_validate_record(record))
    {
        ESP_LOGE(TAG, "Storage returned an invalid attendance record");
        ret = ESP_ERR_INVALID_RESPONSE;
    }

    xSemaphoreGive(attendance_mutex);

    return ret;
}


esp_err_t attendance_process(
    const char *employee_id,
    attendance_record_t *record_out
)
{
    esp_err_t ret;

    employee_t employee;
    attendance_record_t previous_record;
    attendance_record_t new_record;

    int64_t current_timestamp;

    if (!attendance_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (!attendance_validate_employee_id(employee_id))
    {
        return ESP_ERR_INVALID_ARG;
    }

    /*
     * Khóa toàn bộ quá trình:
     * 1. Kiểm tra nhân viên.
     * 2. Lấy thời gian.
     * 3. Đọc bản ghi gần nhất.
     * 4. Xác định IN/OUT.
     * 5. Lưu bản ghi mới.
     *
     * Tránh hai task cùng xử lý một nhân viên đồng thời
     * và tạo ra hai bản ghi có cùng trạng thái.
     */
    if (xSemaphoreTake(attendance_mutex, portMAX_DELAY) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }


    /* -------------------------------------------------
     * 1. Kiểm tra nhân viên
     * ------------------------------------------------- */

    ret = employee_get(employee_id, &employee);

    if (ret != ESP_OK)
    {
        ESP_LOGW(
            TAG,
            "Employee not found: %s",
            employee_id
        );

        goto cleanup;
    }

    if (!employee.is_active)
    {
        ESP_LOGW(
            TAG,
            "Inactive employee rejected: %s",
            employee_id
        );

        ret = ESP_ERR_INVALID_STATE;
        goto cleanup;
    }


    /* -------------------------------------------------
     * 2. Lấy timestamp hiện tại từ RTC
     * ------------------------------------------------- */

    if (!rtc_is_time_valid())
    {
        ESP_LOGE(TAG, "RTC time is not valid");

        ret = ESP_ERR_INVALID_STATE;
        goto cleanup;
    }

    ret = rtc_get_timestamp(&current_timestamp);

    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "Cannot get current timestamp");
        goto cleanup;
    }


    /* -------------------------------------------------
     * 3. Lấy bản ghi gần nhất của nhân viên
     * ------------------------------------------------- */

    memset(&previous_record, 0, sizeof(previous_record));

    ret = storage_backend.get_latest(
        employee_id,
        &previous_record
    );

    if (ret == ESP_ERR_NOT_FOUND)
    {
        /*
         * Nhân viên chưa có lịch sử chấm công.
         * Lần đầu tiên mặc định là IN.
         */
        new_record.direction = ATTENDANCE_DIRECTION_IN;

        ESP_LOGI(
            TAG,
            "First attendance record: IN"
        );
    }
    else if (ret == ESP_OK)
    {
        if (!attendance_validate_record(&previous_record))
        {
            ESP_LOGE(TAG, "Previous attendance record is invalid");

            ret = ESP_ERR_INVALID_RESPONSE;
            goto cleanup;
        }

        /*
         * Không cho phép timestamp mới nhỏ hơn hoặc bằng
         * timestamp của bản ghi gần nhất.
         *
         * Điều này giúp tránh đảo thứ tự bản ghi khi RTC
         * bị chỉnh lùi hoặc hai sự kiện xảy ra cùng giây.
         */
        if (current_timestamp <= previous_record.timestamp)
        {
            ESP_LOGE(
                TAG,
                "Timestamp is not newer than previous record"
            );

            ret = ESP_ERR_INVALID_STATE;
            goto cleanup;
        }

        if (previous_record.direction == ATTENDANCE_DIRECTION_IN)
        {
            new_record.direction = ATTENDANCE_DIRECTION_OUT;
        }
        else
        {
            new_record.direction = ATTENDANCE_DIRECTION_IN;
        }

        ESP_LOGI(
            TAG,
            "Previous direction: %s",
            previous_record.direction == ATTENDANCE_DIRECTION_IN
                ? "IN"
                : "OUT"
        );
    }
    else
    {
        ESP_LOGE(
            TAG,
            "Cannot get previous attendance record: %s",
            esp_err_to_name(ret)
        );

        goto cleanup;
    }


    /* -------------------------------------------------
     * 4. Tạo bản ghi chấm công mới
     * ------------------------------------------------- */

    memset(&new_record, 0, sizeof(new_record));

    /*
     * Xác định lại direction vì memset() đã xóa dữ liệu.
     */
    if (ret == ESP_ERR_NOT_FOUND)
    {
        new_record.direction = ATTENDANCE_DIRECTION_IN;
    }
    else
    {
        new_record.direction =
            (previous_record.direction == ATTENDANCE_DIRECTION_IN)
                ? ATTENDANCE_DIRECTION_OUT
                : ATTENDANCE_DIRECTION_IN;
    }

    strncpy(
        new_record.employee_id,
        employee_id,
        sizeof(new_record.employee_id) - 1
    );

    new_record.timestamp = current_timestamp;

    new_record.status = ATTENDANCE_STATUS_NORMAL;

    new_record.sync_status = SYNC_STATUS_PENDING;

    /*
     * record_id được storage backend cấp khi append.
     */
    new_record.record_id = 0;


    /* -------------------------------------------------
     * 5. Lưu bản ghi vào storage
     * ------------------------------------------------- */

    ret = storage_backend.append(&new_record);

    if (ret != ESP_OK)
    {
        ESP_LOGE(
            TAG,
            "Cannot save attendance record: %s",
            esp_err_to_name(ret)
        );

        goto cleanup;
    }


    /* -------------------------------------------------
     * 6. Trả kết quả
     * ------------------------------------------------- */

    ESP_LOGI(
        TAG,
        "Attendance saved: employee=%s direction=%s timestamp=%lld",
        employee_id,
        new_record.direction == ATTENDANCE_DIRECTION_IN
            ? "IN"
            : "OUT",
        (long long)new_record.timestamp
    );

    if (record_out != NULL)
    {
        *record_out = new_record;
    }

    ret = ESP_OK;


cleanup:

    xSemaphoreGive(attendance_mutex);

    return ret;
}