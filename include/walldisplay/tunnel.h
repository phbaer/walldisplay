#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    TUNNEL_OFF, /* Not configured. */
    TUNNEL_NOT_USED_HERE, /* The current Wi-Fi network is set not to use it. */
    TUNNEL_WAITING_FOR_TIME,
    TUNNEL_CONNECTING,
    TUNNEL_CONNECTED,
    TUNNEL_FAILED, /* The tunnel could not be set up at all; see the log. */
} tunnel_state_t;

typedef struct {
    tunnel_state_t state;
    char address[16];
    char server[72];
    int handshake_age_s; /* -1 before the first handshake. */
} tunnel_status_t;

/** Start the configured WireGuard tunnel, if any. Call once, after the network
 * and NTP have started. */
esp_err_t tunnel_start(void);
/** Give a configured tunnel up to timeout_ms to come up. */
void tunnel_wait(uint32_t timeout_ms);
/** Tell the tunnel whether MQTT works; a silent tunnel is rebuilt. */
void tunnel_set_mqtt_connected(bool connected);
void tunnel_get_status(tunnel_status_t *status);
