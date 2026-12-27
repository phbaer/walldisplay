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

esp_err_t esp_netif_sntp_init(const esp_sntp_config_t *config) { sntp = *config; return ESP_OK; }
esp_err_t esp_netif_sntp_start(void) { started = true; return ESP_OK; }
esp_err_t esp_netif_tcpip_exec(esp_netif_callback_fn fn, void *ctx) { return fn(ctx); }
void esp_sntp_setservername(unsigned char slot, const char *server) {
    assert(slot < 2);
    slots[slot] = server;
}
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

    assert(!network_time_valid());
    sync(0); assert(!network_time_valid());
    sync(1767225599); assert(!network_time_valid());
    sync(1767225600); assert(network_time_valid());
    sync(1900000000); assert(network_time_valid());
    sync(1000); assert(!network_time_valid());
    sntp.sync_cb(NULL); assert(!network_time_valid());
    puts("Network time tests passed");
    return 0;
}
