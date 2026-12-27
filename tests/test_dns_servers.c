#include "walldisplay/dns_servers.h"
#include "lwip/dns.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static ip_addr_t slots[DNS_MAX_SERVERS];
static dns_setserver_callback_t set;

void dns_setserver(u8_t slot, const ip_addr_t *server) {
    assert(slot < DNS_MAX_SERVERS);
    slots[slot] = server ? *server : (ip_addr_t){0};
}
const ip_addr_t *dns_getserver(u8_t slot) { return &slots[slot]; }
err_t dns_setserver_callback(dns_setserver_callback_t callback) {
    if (set) return -1;
    set = callback;
    return ERR_OK;
}

static void expect(unsigned first, unsigned second, unsigned third) {
    assert(slots[0].address == first && slots[1].address == second && slots[2].address == third);
}
static void clear(void) { memset(slots, 0, sizeof(slots)); }

int main(void) {
    const ip_addr_t v4a = {false, 41}, v4b = {false, 42}, v4c = {false, 43};
    const ip_addr_t v6a = {true, 61}, v6b = {true, 62}, v6c = {true, 63};
    assert(dns_servers_init() == ESP_OK);
    assert(dns_servers_init() == ESP_ERR_INVALID_STATE);

    /* DHCP, then an advertisement: the IPv4 server stays reachable without a gap. */
    set(NULL, 0, &v4a); expect(41, 0, 41);
    set(NULL, 0, &v6a); expect(61, 41, 41);
    set(NULL, 0, &v6a); expect(61, 41, 41);
    /* However many servers are advertised, the backup survives. */
    set(NULL, 1, &v6b); set(NULL, 2, &v6c); expect(61, 62, 41);
    /* A renewed lease may name another server. */
    set(NULL, 0, &v4b); assert(slots[2].address == 42);
    set(NULL, 0, &v6a); expect(61, 42, 42);
    /* A withdrawn advertisement empties its slot only. */
    set(NULL, 0, NULL); expect(0, 42, 42);

    /* The advertisement may arrive before the lease. */
    clear();
    set(NULL, 0, &v6a); expect(61, 0, 0);
    set(NULL, 0, &v4a); assert(slots[2].address == 41);
    set(NULL, 0, &v6a); expect(61, 41, 41);

    /* Several IPv4 servers keep their order; the first is the backup. */
    clear();
    set(NULL, 0, &v4a); set(NULL, 1, &v4b); set(NULL, 2, &v4c); expect(41, 42, 41);

    /* IPv6-only networks have no IPv4 backup. */
    clear();
    set(NULL, 0, &v6a); set(NULL, 1, &v6b); expect(61, 62, 0);
    puts("DNS server tests passed");
    return 0;
}
