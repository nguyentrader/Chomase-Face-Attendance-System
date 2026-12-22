#include "network.h"
#include "network_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "common_config.h"

static const char *TAG = "NETWORK";

#define CHOMASE_AP_SSID  "CHOMASE_AP"
#define CHOMASE_AP_PASS  "12345678"

static EventGroupHandle_t network_event_group = NULL;
static esp_netif_t *wifi_sta_netif = NULL;
static esp_netif_t *wifi_ap_netif = NULL;

static network_status_t network_status = NETWORK_STATUS_DISCONNECTED;

static uint8_t retry_count = 0;
static bool network_initialized = false;
static bool reconnect_enabled = true;
static bool wifi_started = false;
static bool s_ap_mode_active = false;
static char s_active_ssid[33] = NETWORK_WIFI_SSID;

static const char *authmode_to_str(wifi_auth_mode_t m)
{
    switch (m) {
        case WIFI_AUTH_OPEN:            return "OPEN";
        case WIFI_AUTH_WEP:             return "WEP";
        case WIFI_AUTH_WPA_PSK:         return "WPA";
        case WIFI_AUTH_WPA2_PSK:        return "WPA2";
        case WIFI_AUTH_WPA_WPA2_PSK:    return "WPA/WPA2";
        case WIFI_AUTH_WPA3_PSK:        return "WPA3";
        case WIFI_AUTH_WPA2_WPA3_PSK:   return "WPA2/WPA3";
        default:                        return "OTHER";
    }
}

static void load_nvs_wifi_credentials(char *ssid_out, size_t ssid_cap, char *pass_out, size_t pass_cap)
{
    snprintf(ssid_out, ssid_cap, "%s", NETWORK_WIFI_SSID);
    snprintf(pass_out, pass_cap, "%s", NETWORK_WIFI_PASSWORD);

    nvs_handle_t h;
    if (nvs_open(CHOMASE_STORAGE_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        size_t len = ssid_cap;
        if (nvs_get_str(h, "wifi_ssid", ssid_out, &len) == ESP_OK && ssid_out[0] != '\0') {
            size_t plen = pass_cap;
            if (nvs_get_str(h, "wifi_pass", pass_out, &plen) != ESP_OK) {
                pass_out[0] = '\0';
            }
        } else {
            snprintf(ssid_out, ssid_cap, "%s", NETWORK_WIFI_SSID);
        }
        nvs_close(h);
    }
}

static void apply_sta_config(wifi_config_t *wifi_config, const char *ssid, const char *pass)
{
    memset(wifi_config, 0, sizeof(*wifi_config));
    snprintf((char *)wifi_config->sta.ssid, sizeof(wifi_config->sta.ssid), "%.31s", ssid);
    snprintf((char *)wifi_config->sta.password, sizeof(wifi_config->sta.password), "%.63s", pass ? pass : "");

    /* Maximum compatibility with home routers, Android/iPhone hotspots & WPA2/WPA3 */
    wifi_config->sta.threshold.authmode = WIFI_AUTH_OPEN;
    wifi_config->sta.pmf_cfg.capable = true;
    wifi_config->sta.pmf_cfg.required = false;
#if CONFIG_ESP_WIFI_ENABLE_SAE_H2E
    wifi_config->sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
#endif
}

static void apply_rf_tuning(void)
{
    /* Disable Wi-Fi modem sleep & cap TX power to 13 dBm (52 * 0.25 dBm)
     * to prevent USB 3.3V voltage droop during ASSOC bursts when Camera + LCD + AI are active */
    esp_wifi_set_ps(WIFI_PS_NONE);
    esp_wifi_set_max_tx_power(52);
}

static void network_event_handler(
    void *arg,
    esp_event_base_t event_base,
    int32_t event_id,
    void *event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT)
    {
        switch (event_id)
        {
            case WIFI_EVENT_STA_START:
                apply_rf_tuning();
                ESP_LOGI(TAG, "Wi-Fi STA started (SSID: %s)", s_active_ssid);
                if (!s_ap_mode_active && reconnect_enabled) {
                    network_status = NETWORK_STATUS_CONNECTING;
                    esp_wifi_connect();
                }
                break;

            case WIFI_EVENT_STA_DISCONNECTED: {
                wifi_event_sta_disconnected_t *disc =
                    (wifi_event_sta_disconnected_t *)event_data;
                unsigned reason = disc ? (unsigned)disc->reason : 0;

                if (!s_ap_mode_active) {
                    xEventGroupClearBits(network_event_group, NETWORK_CONNECTED_BIT);
                    network_status = NETWORK_STATUS_DISCONNECTED;
                }

                ESP_LOGW(TAG, "Wi-Fi disconnected (reason=%u)", reason);

                if (!s_ap_mode_active && reconnect_enabled) {
                    if (retry_count < NETWORK_WIFI_MAXIMUM_RETRY) {
                        retry_count++;
                        ESP_LOGI(TAG, "Reconnect attempt %u/%u (SSID: %s)",
                                 (unsigned)retry_count,
                                 (unsigned)NETWORK_WIFI_MAXIMUM_RETRY,
                                 s_active_ssid);
                        network_status = NETWORK_STATUS_CONNECTING;
                        esp_wifi_connect();
                    } else {
                        network_status = NETWORK_STATUS_ERROR;
                        ESP_LOGW(TAG, "Wi-Fi '%s' unreachable (last reason=%u). "
                                      "Try: 'scan', 'wifi <SSID> <Pass>', or 'wifi ap'",
                                 s_active_ssid, reason);
                    }
                }
                break;
            }

            case WIFI_EVENT_AP_START:
                apply_rf_tuning();
                s_ap_mode_active = true;
                network_status = NETWORK_STATUS_CONNECTED;
                xEventGroupSetBits(network_event_group, NETWORK_CONNECTED_BIT);
                ESP_LOGI(TAG, "SoftAP ready! Connect phone/PC to Wi-Fi '%s' (pass: %s) -> http://192.168.4.1/",
                         CHOMASE_AP_SSID, CHOMASE_AP_PASS);
                break;

            default:
                break;
        }
    }
    else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP)
    {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        retry_count = 0;
        s_ap_mode_active = false;
        network_status = NETWORK_STATUS_CONNECTED;
        xEventGroupSetBits(network_event_group, NETWORK_CONNECTED_BIT);
        ESP_LOGI(TAG, "Connected! Web Dashboard: http://" IPSTR "/", IP2STR(&event->ip_info.ip));
    }
}

esp_err_t network_init(void)
{
    if (network_initialized) {
        return ESP_OK;
    }

    esp_err_t err;
    network_event_group = xEventGroupCreate();
    if (network_event_group == NULL) {
        ESP_LOGE(TAG, "Failed to create event group");
        return ESP_ERR_NO_MEM;
    }

    err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS initialization failed: %s", esp_err_to_name(err));
        goto fail;
    }

    err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Network interface initialization failed");
        goto fail;
    }

    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Event loop initialization failed");
        goto fail;
    }

    wifi_sta_netif = esp_netif_create_default_wifi_sta();
    if (wifi_sta_netif == NULL) {
        ESP_LOGE(TAG, "Failed to create Wi-Fi STA netif interface");
        err = ESP_FAIL;
        goto fail;
    }

    wifi_init_config_t wifi_init_config = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&wifi_init_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi initialization failed");
        goto fail;
    }

    err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &network_event_handler, NULL);
    if (err != ESP_OK) goto fail;

    err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &network_event_handler, NULL);
    if (err != ESP_OK) goto fail;

    char ssid[33] = {0};
    char pass[65] = {0};
    load_nvs_wifi_credentials(ssid, sizeof(ssid), pass, sizeof(pass));
    snprintf(s_active_ssid, sizeof(s_active_ssid), "%s", ssid);

    wifi_config_t wifi_config;
    apply_sta_config(&wifi_config, ssid, pass);

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) goto fail;

    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) goto fail;

    err = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    if (err != ESP_OK) goto fail;

    err = esp_wifi_start();
    if (err != ESP_OK) goto fail;

    wifi_started = true;
    reconnect_enabled = true;
    network_initialized = true;

    ESP_LOGI(TAG, "Network initialized (target SSID: %s)", s_active_ssid);
    return ESP_OK;

fail:
    ESP_LOGE(TAG, "Network initialization failed: %s", esp_err_to_name(err));
    return err;
}

esp_err_t network_set_credentials(const char *ssid, const char *password)
{
    if (!ssid || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open(CHOMASE_STORAGE_NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        nvs_set_str(h, "wifi_ssid", ssid);
        nvs_set_str(h, "wifi_pass", password ? password : "");
        nvs_commit(h);
        nvs_close(h);
    }

    snprintf(s_active_ssid, sizeof(s_active_ssid), "%s", ssid);

    if (!network_initialized) {
        return ESP_OK;
    }

    reconnect_enabled = false;
    s_ap_mode_active = false;
    xEventGroupClearBits(network_event_group, NETWORK_CONNECTED_BIT);
    esp_wifi_disconnect();
    esp_wifi_stop();

    wifi_config_t wifi_config;
    apply_sta_config(&wifi_config, ssid, password);

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) return err;

    err = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_set_config failed: %s", esp_err_to_name(err));
        return err;
    }

    reconnect_enabled = true;
    retry_count = 0;
    network_status = NETWORK_STATUS_CONNECTING;
    ESP_LOGI(TAG, "Switching Wi-Fi to SSID '%s' (pass_len=%u)...",
             s_active_ssid, (unsigned)(password ? strlen(password) : 0));

    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start failed: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t network_start_ap(void)
{
    if (!network_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    if (wifi_ap_netif == NULL) {
        wifi_ap_netif = esp_netif_create_default_wifi_ap();
        if (wifi_ap_netif == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    reconnect_enabled = false;
    xEventGroupClearBits(network_event_group, NETWORK_CONNECTED_BIT);
    esp_wifi_disconnect();
    esp_wifi_stop();

    wifi_config_t ap_cfg = {0};
    snprintf((char *)ap_cfg.ap.ssid, sizeof(ap_cfg.ap.ssid), "%s", CHOMASE_AP_SSID);
    ap_cfg.ap.ssid_len = (uint8_t)strlen(CHOMASE_AP_SSID);
    snprintf((char *)ap_cfg.ap.password, sizeof(ap_cfg.ap.password), "%s", CHOMASE_AP_PASS);
    ap_cfg.ap.channel = 6;
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;

    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (err != ESP_OK) return err;
    err = esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    if (err != ESP_OK) return err;

    snprintf(s_active_ssid, sizeof(s_active_ssid), "%s", CHOMASE_AP_SSID);
    return esp_wifi_start();
}

esp_err_t network_scan_and_log(void)
{
    if (!network_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    bool prev_reconnect = reconnect_enabled;
    reconnect_enabled = false;
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(200));

    ESP_LOGI(TAG, "Scanning nearby 2.4 GHz Wi-Fi networks...");
    wifi_scan_config_t scan_cfg = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time = { .active = { .min = 100, .max = 300 } },
    };

    esp_err_t err = esp_wifi_scan_start(&scan_cfg, true);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi scan failed: %s", esp_err_to_name(err));
        reconnect_enabled = prev_reconnect;
        return err;
    }

    uint16_t count = 16;
    wifi_ap_record_t *recs = (wifi_ap_record_t *)calloc(count, sizeof(wifi_ap_record_t));
    if (recs) {
        if (esp_wifi_scan_get_ap_records(&count, recs) == ESP_OK) {
            ESP_LOGI(TAG, "Found %u 2.4GHz networks:", (unsigned)count);
            for (uint16_t i = 0; i < count; i++) {
                ESP_LOGI(TAG, "  %2u. %-24s | ch=%2u | rssi=%3d dBm | %s",
                         (unsigned)(i + 1),
                         (const char *)recs[i].ssid,
                         (unsigned)recs[i].primary,
                         (int)recs[i].rssi,
                         authmode_to_str(recs[i].authmode));
            }
        }
        free(recs);
    }

    reconnect_enabled = prev_reconnect;
    return ESP_OK;
}

void network_get_ssid(char *out_ssid, size_t max_len)
{
    if (out_ssid && max_len > 0) {
        snprintf(out_ssid, max_len, "%s", s_active_ssid);
    }
}

esp_err_t network_connect(void)
{
    if (!network_initialized || !wifi_started) {
        return ESP_ERR_INVALID_STATE;
    }
    reconnect_enabled = true;
    retry_count = 0;
    network_status = NETWORK_STATUS_CONNECTING;

    EventBits_t bits = xEventGroupGetBits(network_event_group);
    if (bits & NETWORK_CONNECTED_BIT) {
        return ESP_OK;
    }
    return esp_wifi_connect();
}

esp_err_t network_disconnect(void)
{
    if (!network_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    reconnect_enabled = false;
    retry_count = 0;

    esp_err_t err = esp_wifi_disconnect();
    if (err == ESP_OK) {
        network_status = NETWORK_STATUS_DISCONNECTED;
        xEventGroupClearBits(network_event_group, NETWORK_CONNECTED_BIT);
    }
    return err;
}

bool network_is_connected(void)
{
    if (!network_initialized) {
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
    if (!network_initialized || ip_info == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!network_is_connected()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_netif_t *active_if = s_ap_mode_active ? wifi_ap_netif : wifi_sta_netif;
    return esp_netif_get_ip_info(active_if, ip_info);
}

esp_err_t network_wait_connected(uint32_t timeout_ms)
{
    if (!network_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    EventBits_t bits = xEventGroupWaitBits(
        network_event_group,
        NETWORK_CONNECTED_BIT,
        pdFALSE,
        pdTRUE,
        pdMS_TO_TICKS(timeout_ms)
    );
    return (bits & NETWORK_CONNECTED_BIT) ? ESP_OK : ESP_ERR_TIMEOUT;
}
