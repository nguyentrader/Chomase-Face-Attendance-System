#ifndef COMMON_TYPES_H
#define COMMON_TYPES_H

#include <stdint.h>
#include <stdbool.h>

/* General data limits */
#define COMMON_EMPLOYEE_ID_LENGTH       32
#define COMMON_EMPLOYEE_NAME_LENGTH     64
#define COMMON_DEPARTMENT_LENGTH        32
#define COMMON_DEVICE_ID_LENGTH         16

/* Employee information */
typedef struct
{
    char employee_id[COMMON_EMPLOYEE_ID_LENGTH];
    char name[COMMON_EMPLOYEE_NAME_LENGTH];
    char department[COMMON_DEPARTMENT_LENGTH];

    bool is_active;

} employee_t;

/* Attendance direction */
typedef enum
{
    ATTENDANCE_DIRECTION_IN = 0,
    ATTENDANCE_DIRECTION_OUT

} attendance_direction_t;

/* Attendance event status */
typedef enum
{
    ATTENDANCE_STATUS_NORMAL = 0,
    ATTENDANCE_STATUS_WARNING,
    ATTENDANCE_STATUS_INVALID

} attendance_status_t;

/* Synchronization status */
typedef enum
{
    SYNC_STATUS_PENDING = 0,
    SYNC_STATUS_SUCCESS,
    SYNC_STATUS_FAILED

} sync_status_t;

/* Attendance record */
typedef struct
{
    uint32_t record_id;

    char employee_id[COMMON_EMPLOYEE_ID_LENGTH];

    /*
     * Unix timestamp in seconds.
     * Store UTC time; convert to local time for display.
     */
    int64_t timestamp;

    attendance_direction_t direction;
    attendance_status_t status;
    sync_status_t sync_status;

} attendance_record_t;

/* Device configuration */
typedef struct
{
    char device_id[COMMON_DEVICE_ID_LENGTH];

    /* Local timezone offset in minutes from UTC */
    int16_t timezone_offset_minutes;

    bool auto_sync_enabled;

    uint32_t sync_interval_seconds;

} device_config_t;

#endif /* COMMON_TYPES_H */
