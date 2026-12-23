idf_component_register(
    SRCS
        "attendance.c"

    INCLUDE_DIRS
        "include"

    REQUIRES
        common
        employee
        rtc
        freertos
        log
)