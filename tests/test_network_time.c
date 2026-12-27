#include "walldisplay/network_time.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static esp_sntp_config_t sntp;
static void (*tick)(void *arg);
static uint64_t interval;
static bool started;
static const char *slots[2];
static uint8_t reachability[2];
static int64_t now_us;

esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *config) { sntp = *config; return ESP_OK; }
esp_err_t esp_netif_sntp_start(void) { started = true; return ESP_OK; }
static bool in_lwip_thread;
esp_err_t esp_netif_tcpip_exec(esp_netif_callback_fn fn, void *ctx) {
    assert(!in_lwip_thread);
    in_lwip_thread = true;
    const esp_err_t result = fn(ctx);
    in_lwip_thread = false;
    return result;
}
void esp_sntp_setservername(unsigned char slot, const char *server) {
    /* The real one hands the work to lwIP's thread and waits, so there it waits forever. */
    assert(!in_lwip_thread && slot < 2);
    slots[slot] = server;
}
const char *esp_sntp_getservername(unsigned char slot) { return slots[slot]; }
const ip_addr_t *esp_sntp_getserver(unsigned char slot) { static ip_addr_t address[2]; return &address[slot]; }
uint8_t esp_sntp_getreachability(uint8_t slot) { return reachability[slot]; }
char *ipaddr_ntoa(const ip_addr_t *address) { (void)address; return "192.0.2.1"; }
int64_t esp_timer_get_time(void) { return now_us; }
esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *handle) {
    tick = args->callback;
    *handle = (esp_timer_handle_t)1;
    return ESP_OK;
}
esp_err_t esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t period_us) {
    assert(timer != NULL);
    interval = period_us;
    return ESP_OK;
}

static void sync(long seconds) { struct timeval now = {.tv_sec = seconds}; sntp.sync_cb(&now); }

int main(void) {
    assert(network_time_init() == ESP_OK);
    /* No traffic before the station has an address. */
    assert(!sntp.start && !started && interval == 0);
    assert(sntp.server_from_dhcp && sntp.renew_servers_after_new_IP);
    assert(sntp.index_of_first_server == 1);
    assert(network_time_start() == ESP_OK);
    assert(started && interval > 0);

    /* A lease renewal keeps the DHCP server and clears the rest. */
    slots[0] = "dhcp"; slots[1] = NULL;
    tick(NULL);
    assert(strcmp(slots[0], "dhcp") == 0 && strcmp(slots[1], sntp.servers[0]) == 0);

    network_time_status_t before;
    network_time_get_status(&before);
    assert(!before.valid && before.sync_age_s == -1 && before.server[0] == 0);
    assert(!network_time_valid());
    sync(0); assert(!network_time_valid());
    sync(1767225599); assert(!network_time_valid());
    sync(1767225600); assert(network_time_valid());
    sync(1900000000); assert(network_time_valid());
    sync(1000); assert(!network_time_valid());
    sntp.sync_cb(NULL); assert(!network_time_valid());

    /* What the About page shows. */
    network_time_status_t status;
    now_us = 100 * 1000000LL;
    sync(1900000000);
    now_us += 75 * 1000000LL;
    slots[0] = NULL; reachability[0] = 1;
    network_time_get_status(&status);
    assert(status.valid && status.sync_age_s == 75 && strcmp(status.server, "192.0.2.1") == 0);
    /* The last server stays while a request is open, until another one answers. */
    reachability[0] = 2;
    network_time_get_status(&status);
    assert(strcmp(status.server, "192.0.2.1") == 0);
    reachability[1] = 1;
    network_time_get_status(&status);
    assert(strcmp(status.server, sntp.servers[0]) == 0);
    /* A bad answer does not count as an update. */
    sync(1000);
    network_time_get_status(&status);
    assert(!status.valid && status.sync_age_s == 75);
    puts("Network time tests passed");
    return 0;
}
