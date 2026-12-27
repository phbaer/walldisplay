/* Keep the DHCP-assigned IPv4 DNS server as a backup.
 *
 * lwIP numbers the servers from DHCP and from IPv6 router advertisements
 * (RDNSS) both from slot 0, so an advertised server replaces the IPv4 one.
 * If the advertised server does not answer, the panel then resolves no name at
 * all. The last slot is therefore reserved for the first IPv4 server. */
#include "walldisplay/dns_servers.h"

#include "lwip/dns.h"
#include <stddef.h>

#define BACKUP_SLOT (DNS_MAX_SERVERS - 1)
_Static_assert(DNS_MAX_SERVERS >= 3, "One DNS slot is reserved for the IPv4 server");

/* Runs in the lwIP thread for every server that DHCP or an advertisement sets;
 * server is NULL when an advertisement withdraws the one in this slot. */
static void set_server(struct netif *netif, u8_t slot, const ip_addr_t *server) {
    (void)netif;
    if (slot >= BACKUP_SLOT) return;
    dns_setserver(slot, server);
    if (slot != 0 || server == NULL) return;
    if (IP_IS_V4(server)) {
        dns_setserver(BACKUP_SLOT, server);
    } else {
        /* lwIP stops at an empty slot when a server answers with an error, so
         * leave no gap. A second advertised server replaces this copy. */
        const ip_addr_t backup = *dns_getserver(BACKUP_SLOT);
        dns_setserver(1, &backup);
    }
}

esp_err_t dns_servers_init(void) {
    return dns_setserver_callback(set_server) == ERR_OK ? ESP_OK : ESP_ERR_INVALID_STATE;
}
