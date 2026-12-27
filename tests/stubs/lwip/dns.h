#pragma once
/* The part of lwIP's DNS interface that src/dns_servers.c uses. */
#include <stdbool.h>
#include <stdint.h>
#define DNS_MAX_SERVERS 3
#define ERR_OK 0
typedef uint8_t u8_t;
typedef int8_t err_t;
struct netif;
typedef struct { bool v6; unsigned address; } ip_addr_t;
#define IP_IS_V4(ip) (!(ip)->v6)
typedef void (*dns_setserver_callback_t)(struct netif *netif, u8_t numdns, const ip_addr_t *dnsserver);
void dns_setserver(u8_t numdns, const ip_addr_t *dnsserver);
const ip_addr_t *dns_getserver(u8_t numdns);
err_t dns_setserver_callback(dns_setserver_callback_t callback);
