#pragma once

#include "esp_err.h"
#include <stdbool.h>

/* Set up NTP. Call before Wi-Fi starts, so that DHCP can supply a server. */
esp_err_t network_time_init(void);

/* Start asking for the time. Call once the station has an address. */
esp_err_t network_time_start(void);

/* Whether the system clock (UTC) has been set since the last boot. */
bool network_time_valid(void);

typedef struct {
    bool valid;       /* As network_time_valid(). */
    int sync_age_s;   /* Seconds since the clock was last set, -1 if never. */
    char server[48];  /* Name or address of the server that answered last, or "". */
} network_time_status_t;

/* Waits briefly for lwIP's thread, so do not call it while that may wait for you. */
void network_time_get_status(network_time_status_t *status);
