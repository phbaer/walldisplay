#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <sys/time.h>
typedef struct {
    bool server_from_dhcp, wait_for_sync, start, renew_servers_after_new_IP;
    void (*sync_cb)(struct timeval *now);
    size_t index_of_first_server, num_of_servers;
    const char *servers[2];
} esp_sntp_config_t;
#define ESP_NETIF_SNTP_DEFAULT_CONFIG(server) \
    {.wait_for_sync = true, .start = true, .num_of_servers = 1, .servers = {server}}
esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *config);
esp_err_t esp_netif_sntp_start(void);
