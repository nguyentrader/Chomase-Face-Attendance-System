#ifndef ATTENDANCE_H
#define ATTENDANCE_H

#include <stdbool.h>
#include "esp_err.h"
#include "common_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Storage backend:
 * - get_latest(): lấy bản ghi mới nhất theo timestamp của nhân viên.
 * - append(): thêm bản ghi mới; storage chịu trách nhiệm cấp record_id.
 *
 * get_latest() phải trả ESP_ERR_NOT_FOUND nếu nhân viên chưa có bản ghi.
 */
typedef struct
{
    esp_err_t (*get_latest)(
        const char *employee_id,
        attendance_record_t *record
    );

    esp_err_t (*append)(
        attendance_record_t *record
    );

} attendance_storage_backend_t;

/* Đăng ký backend trước khi gọi attendance_init(). */
esp_err_t attendance_set_backend(
    const attendance_storage_backend_t *backend
);

/* Khởi tạo component attendance. */
esp_err_t attendance_init(void);

/*
 * Xử lý một lần nhận diện nhân viên thành công.
 *
 * employee_id: ID nhận được từ AI.
 * record_out: nhận bản ghi vừa tạo, có thể truyền NULL nếu không cần.
 *
 * Lần đầu: IN.
 * Bản ghi trước IN: OUT.
 * Bản ghi trước OUT: IN.
 */
esp_err_t attendance_process(
    const char *employee_id,
    attendance_record_t *record_out
);

/* Lấy bản ghi chấm công mới nhất của một nhân viên. */
esp_err_t attendance_get_latest(
    const char *employee_id,
    attendance_record_t *record
);

#ifdef __cplusplus
}
#endif

#endif