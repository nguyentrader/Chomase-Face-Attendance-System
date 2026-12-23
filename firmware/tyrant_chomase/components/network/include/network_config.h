#ifndef NETWORK_CONFIG_H
#define NETWORK_CONFIG_H

/* Default Wi-Fi credentials (2.4 GHz).
 * Replace before building, OR configure at runtime via Serial CLI:
 *   wifi <SSID> <Password>   (or `wifi <SSID>|<Password>` if SSID has spaces)
 *   wifi ap                  (start built-in hotspot CHOMASE_AP at 192.168.4.1)
 */
#define NETWORK_WIFI_SSID               "YOUR_WIFI_SSID"
#define NETWORK_WIFI_PASSWORD           "YOUR_WIFI_PASSWORD"

/* Wi-Fi configuration */
#define NETWORK_WIFI_MAXIMUM_RETRY      10
#define NETWORK_WIFI_CONNECT_TIMEOUT_MS 15000

/* Event group */
#define NETWORK_CONNECTED_BIT           BIT0

#endif /* NETWORK_CONFIG_H */
