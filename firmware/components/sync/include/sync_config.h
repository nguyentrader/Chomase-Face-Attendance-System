#ifndef SYNC_CONFIG_H
#define SYNC_CONFIG_H

/* Optional default external Web Server URL for HTTP POST JSON push.
 * Leave "" to use the built-in ESP32-S3 Web Dashboard only, or configure
 * at runtime via the Web UI / Serial command: server <http://...> */
#define SYNC_DEFAULT_WEBHOOK_URL   ""

/* NTP servers for automatic Vietnam time (UTC+7) synchronization */
#define SYNC_NTP_SERVER_PRIMARY    "pool.ntp.org"
#define SYNC_NTP_SERVER_SECONDARY  "time.google.com"

/* Built-in Web Dashboard HTTP port */
#define SYNC_WEB_SERVER_PORT       80

#endif /* SYNC_CONFIG_H */
