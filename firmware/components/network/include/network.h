#ifndef NETWORK_H
#define NETWORK_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_netif.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    NETWORK_STATUS_DISCONNECTED = 0,
    NETWORK_STATUS_CONNECTING,
    NETWORK_STATUS_CONNECTED,
    NETWORK_STATUS_ERROR

} network_status_t;

/**
 * @brief Initialize Wi-Fi station.
 */
esp_err_t network_init(void);

/**
 * @brief Start Wi-Fi connection.
 */
esp_err_t network_connect(void);

/**
 * @brief Disconnect from Wi-Fi.
 */
esp_err_t network_disconnect(void);

/**
 * @brief Check Wi-Fi connection.
 */
bool network_is_connected(void);

/**
 * @brief Get current network status.
 */
network_status_t network_get_status(void);

/**
 * @brief Get current IPv4 information.
 */
esp_err_t network_get_ip_info(esp_netif_ip_info_t *ip_info);

/**
 * @brief Wait until Wi-Fi is connected.
 *
 * @param timeout_ms Maximum waiting time.
 */
esp_err_t network_wait_connected(uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* NETWORK_H */
