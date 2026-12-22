#ifndef EMPLOYEE_H
#define EMPLOYEE_H

#include <stdbool.h>

#include "esp_err.h"
#include "common_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Storage backend interface.
 * The storage component will implement these callbacks.
 */
typedef struct
{
    esp_err_t (*get)(
        const char *employee_id,
        employee_t *employee
    );

    esp_err_t (*save)(
        const employee_t *employee
    );

} employee_storage_backend_t;

/**
 * @brief Register the storage backend.
 *
 * Must be called before employee_init().
 */
esp_err_t employee_set_backend(
    const employee_storage_backend_t *backend
);

/**
 * @brief Initialize employee component.
 */
esp_err_t employee_init(void);

/**
 * @brief Add a new employee.
 */
esp_err_t employee_add(
    const employee_t *employee
);

/**
 * @brief Update existing employee information.
 */
esp_err_t employee_update(
    const employee_t *employee
);

/**
 * @brief Get employee information by ID.
 */
esp_err_t employee_get(
    const char *employee_id,
    employee_t *employee
);

/**
 * @brief Check whether employee exists and is active.
 */
bool employee_is_active(
    const char *employee_id
);

/**
 * @brief Deactivate an employee without deleting the record.
 */
esp_err_t employee_deactivate(
    const char *employee_id
);

#ifdef __cplusplus
}
#endif

#endif /* EMPLOYEE_H */
