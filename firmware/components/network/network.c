#include "network.h"
#include "network_config.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "nvs_flash.h"

static const char *TAG = "NETWORK";

static EventGroupHandle_t network_event_group = NULL;
static esp_netif_t *wifi_netif = NULL;

static network_status_t network_status =
    NETWORK_STATUS_DISCONNECTED;

static uint8_t retry_count = 0;
static bool network_initialized = false;
static bool reconnect_enabled = true;
static bool wifi_started = false;

static void network_event_handler(
    void *arg,
    esp_event_base_t event_base,
    int32_t event_id,
    void *event_data)
{
    if (event_base == WIFI_EVENT)
    {
        switch (event_id)
        {
            case WIFI_EVENT_STA_START:
                ESP_LOGI(TAG, "Wi-Fi started");

                network_status = NETWORK_STATUS_CONNECTING;

                if (reconnect_enabled)
                {
                    esp_wifi_connect();
                }
                break;

            case WIFI_EVENT_STA_DISCONNECTED:
                xEventGroupClearBits(
                    network_event_group,
                    NETWORK_CONNECTED_BIT
                );

                network_status = NETWORK_STATUS_DISCONNECTED;

                ESP_LOGW(TAG, "Wi-Fi disconnected");

                if (reconnect_enabled)
                {
                    if (retry_count < NETWORK_WIFI_MAXIMUM_RETRY)
                    {
                        retry_count++;

                        ESP_LOGI(
                            TAG,
                            "Reconnect attempt %u/%u",
                            retry_count,
                            NETWORK_WIFI_MAXIMUM_RETRY
                        );

                        network_status = NETWORK_STATUS_CONNECTING;
                        esp_wifi_connect();
                    }
                    else
                    {
                        network_status = NETWORK_STATUS_ERROR;
                        ESP_LOGE(TAG, "Maximum reconnect attempts reached");
                    }
                }
                break;

            default:
                break;
        }
    }
    else if (event_base == IP_EVENT &&
             event_id == IP_EVENT_STA_GOT_IP)
    {
        ip_event_got_ip_t *event =
            (ip_event_got_ip_t *)event_data;

        retry_count = 0;
        network_status = NETWORK_STATUS_CONNECTED;

        xEventGroupSetBits(
            network_event_group,
            NETWORK_CONNECTED_BIT
        );

        ESP_LOGI(
            TAG,
            "Connected, IP: " IPSTR,
            IP2STR(&event->ip_info.ip)
        );
    }
}

esp_err_t network_init(void)
{
    if (network_initialized)
    {
        return ESP_OK;
    }

    esp_err_t err;

    network_event_group = xEventGroupCreate();

    if (network_event_group == NULL)
    {
        ESP_LOGE(TAG, "Failed to create event group");
        return ESP_ERR_NO_MEM;
    }

    err = nvs_flash_init();

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "NVS initialization failed: %s",
                 esp_err_to_name(err));
        goto fail;
    }

    err = esp_netif_init();

    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
    {
        ESP_LOGE(TAG, "Network interface initialization failed");
        goto fail;
    }

    err = esp_event_loop_create_default();

    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
    {
        ESP_LOGE(TAG, "Event loop initialization failed");
        goto fail;
    }

    wifi_netif = esp_netif_create_default_wifi_sta();

    if (wifi_netif == NULL)
    {
        ESP_LOGE(TAG, "Failed to create Wi-Fi station interface");
        err = ESP_FAIL;
        goto fail;
    }

    wifi_init_config_t wifi_init_config = WIFI_INIT_CONFIG_DEFAULT();

    err = esp_wifi_init(&wifi_init_config);

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Wi-Fi initialization failed");
        goto fail;
    }

    err = esp_event_handler_register(
        WIFI_EVENT,
        ESP_EVENT_ANY_ID,
        &network_event_handler,
        NULL
    );

    if (err != ESP_OK)
    {
        goto fail;
    }

    err = esp_event_handler_register(
        IP_EVENT,
        IP_EVENT_STA_GOT_IP,
        &network_event_handler,
        NULL
    );

    if (err != ESP_OK)
    {
        goto fail;
    }

    wifi_config_t wifi_config = {0};

    strncpy(
        (char *)wifi_config.sta.ssid,
        NETWORK_WIFI_SSID,
        sizeof(wifi_config.sta.ssid) - 1
    );

    strncpy(
        (char *)wifi_config.sta.password,
        NETWORK_WIFI_PASSWORD,
        sizeof(wifi_config.sta.password) - 1
    );

    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    err = esp_wifi_set_mode(WIFI_MODE_STA);

    if (err != ESP_OK)
    {
        goto fail;
    }

    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);

    if (err != ESP_OK)
    {
        goto fail;
    }

    err = esp_wifi_set_config(
        WIFI_IF_STA,
        &wifi_config
    );

    if (err != ESP_OK)
    {
        goto fail;
    }

    err = esp_wifi_start();

    if (err != ESP_OK)
    {
        goto fail;
    }

    wifi_started = true;
    reconnect_enabled = true;
    network_initialized = true;

    ESP_LOGI(TAG, "Network component initialized");

    return ESP_OK;

fail:
    ESP_LOGE(TAG, "Network initialization failed: %s",
             esp_err_to_name(err));

    return err;
}

esp_err_t network_connect(void)
{
    if (!network_initialized || !wifi_started)
    {
        return ESP_ERR_INVALID_STATE;
    }

    reconnect_enabled = true;
    retry_count = 0;
    network_status = NETWORK_STATUS_CONNECTING;

    EventBits_t bits = xEventGroupGetBits(network_event_group);

    if (bits & NETWORK_CONNECTED_BIT)
    {
        return ESP_OK;
    }

    return esp_wifi_connect();
}

esp_err_t network_disconnect(void)
{
    if (!network_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    reconnect_enabled = false;
    retry_count = 0;

    esp_err_t err = esp_wifi_disconnect();

    if (err == ESP_OK)
    {
        network_status = NETWORK_STATUS_DISCONNECTED;

        xEventGroupClearBits(
            network_event_group,
            NETWORK_CONNECTED_BIT
        );
    }

    return err;
}

bool network_is_connected(void)
{
    if (!network_initialized)
    {
        return false;
    }

    EventBits_t bits = xEventGroupGetBits(network_event_group);

    return (bits & NETWORK_CONNECTED_BIT) != 0;
}

network_status_t network_get_status(void)
{
    return network_status;
}

esp_err_t network_get_ip_info(esp_netif_ip_info_t *ip_info)
{
    if (!network_initialized || ip_info == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!network_is_connected())
    {
        return ESP_ERR_INVALID_STATE;
    }

    return esp_netif_get_ip_info(wifi_netif, ip_info);
}

esp_err_t network_wait_connected(uint32_t timeout_ms)
{
    if (!network_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    EventBits_t bits = xEventGroupWaitBits(
        network_event_group,
        NETWORK_CONNECTED_BIT,
        pdFALSE,
        pdTRUE,
        pdMS_TO_TICKS(timeout_ms)
    );

    return (bits & NETWORK_CONNECTED_BIT)
        ? ESP_OK
        : ESP_ERR_TIMEOUT;
}
