#pragma once
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif

/** Keep the IPv4 DNS server when the router also advertises IPv6 ones. Call
 * once after esp_netif_init() and before the network starts. */
esp_err_t dns_servers_init(void);

#ifdef __cplusplus
}
#endif
