idf_component_register(
    SRCS
        "network.c"

    INCLUDE_DIRS
        "include"

    REQUIRES
        common
        freertos
        esp_wifi
        esp_event
        esp_netif
        nvs_flash
        log
)
