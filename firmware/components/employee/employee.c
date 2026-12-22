#include "employee.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_log.h"

static const char *TAG = "EMPLOYEE";

static employee_storage_backend_t storage_backend;

static SemaphoreHandle_t employee_mutex = NULL;

static bool backend_registered = false;
static bool employee_initialized = false;

/* Validate employee ID and required strings. */
static bool employee_validate(const employee_t *employee)
{
    if (employee == NULL)
    {
        return false;
    }

    if (employee->employee_id[0] == '\0' ||
        employee->name[0] == '\0')
    {
        return false;
    }

    if (memchr(employee->employee_id, '\0',
               sizeof(employee->employee_id)) == NULL ||
        memchr(employee->name, '\0',
               sizeof(employee->name)) == NULL ||
        memchr(employee->department, '\0',
               sizeof(employee->department)) == NULL)
    {
        return false;
    }

    return true;
}

static bool employee_id_validate(const char *employee_id)
{
    if (employee_id == NULL || employee_id[0] == '\0')
    {
        return false;
    }

    return memchr(
        employee_id,
        '\0',
        COMMON_EMPLOYEE_ID_LENGTH
    ) != NULL;
}

esp_err_t employee_set_backend(
    const employee_storage_backend_t *backend)
{
    if (employee_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (backend == NULL ||
        backend->get == NULL ||
        backend->save == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    storage_backend = *backend;
    backend_registered = true;

    ESP_LOGI(TAG, "Storage backend registered");

    return ESP_OK;
}

esp_err_t employee_init(void)
{
    if (employee_initialized)
    {
        return ESP_OK;
    }

    if (!backend_registered)
    {
        ESP_LOGE(TAG, "Storage backend is not registered");
        return ESP_ERR_INVALID_STATE;
    }

    employee_mutex = xSemaphoreCreateMutex();

    if (employee_mutex == NULL)
    {
        ESP_LOGE(TAG, "Failed to create employee mutex");
        return ESP_ERR_NO_MEM;
    }

    employee_initialized = true;

    ESP_LOGI(TAG, "Employee component initialized");

    return ESP_OK;
}

esp_err_t employee_add(const employee_t *employee)
{
    if (!employee_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (!employee_validate(employee))
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(employee_mutex, portMAX_DELAY) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }

    employee_t existing_employee;

    esp_err_t err = storage_backend.get(
        employee->employee_id,
        &existing_employee
    );

    if (err == ESP_OK)
    {
        xSemaphoreGive(employee_mutex);

        ESP_LOGW(TAG, "Employee already exists: %s",
                 employee->employee_id);

        return ESP_ERR_INVALID_STATE;
    }

    if (err != ESP_ERR_NOT_FOUND)
    {
        xSemaphoreGive(employee_mutex);
        return err;
    }

    employee_t new_employee = *employee;

    err = storage_backend.save(&new_employee);

    xSemaphoreGive(employee_mutex);

    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "Employee added: %s",
                 employee->employee_id);
    }

    return err;
}

esp_err_t employee_update(const employee_t *employee)
{
    if (!employee_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (!employee_validate(employee))
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(employee_mutex, portMAX_DELAY) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }

    employee_t existing_employee;

    esp_err_t err = storage_backend.get(
        employee->employee_id,
        &existing_employee
    );

    if (err != ESP_OK)
    {
        xSemaphoreGive(employee_mutex);
        return err;
    }

    employee_t updated_employee = *employee;

    err = storage_backend.save(&updated_employee);

    xSemaphoreGive(employee_mutex);

    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "Employee updated: %s",
                 employee->employee_id);
    }

    return err;
}

esp_err_t employee_get(
    const char *employee_id,
    employee_t *employee)
{
    if (!employee_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (!employee_id_validate(employee_id) || employee == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(employee_mutex, portMAX_DELAY) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t err = storage_backend.get(
        employee_id,
        employee
    );

    xSemaphoreGive(employee_mutex);

    return err;
}

bool employee_is_active(const char *employee_id)
{
    if (!employee_initialized ||
        !employee_id_validate(employee_id))
    {
        return false;
    }

    employee_t employee;

    if (employee_get(employee_id, &employee) != ESP_OK)
    {
        return false;
    }

    return employee.is_active;
}

esp_err_t employee_deactivate(const char *employee_id)
{
    if (!employee_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (!employee_id_validate(employee_id))
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(employee_mutex, portMAX_DELAY) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }

    employee_t employee;

    esp_err_t err = storage_backend.get(
        employee_id,
        &employee
    );

    if (err != ESP_OK)
    {
        xSemaphoreGive(employee_mutex);
        return err;
    }

    if (!employee.is_active)
    {
        xSemaphoreGive(employee_mutex);
        return ESP_OK;
    }

    employee.is_active = false;

    err = storage_backend.save(&employee);

    xSemaphoreGive(employee_mutex);

    if (err == ESP_OK)
    {
        ESP_LOGI(TAG, "Employee deactivated: %s",
                 employee_id);
    }

    return err;
}
