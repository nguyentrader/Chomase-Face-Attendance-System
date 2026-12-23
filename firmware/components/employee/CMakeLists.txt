idf_component_register(
    SRCS
        "employee.c"

    INCLUDE_DIRS
        "include"

    REQUIRES
        common
        freertos
        log
)
