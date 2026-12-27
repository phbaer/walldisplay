#pragma once

#include "esp_err.h"
#include <stdbool.h>

/* Set up NTP. Call before Wi-Fi starts, so that DHCP can supply a server. */
esp_err_t network_time_init(void);

/* Start asking for the time. Call once the station has an address. */
esp_err_t network_time_start(void);

/* Whether the system clock (UTC) has been set since the last boot. */
bool network_time_valid(void);
