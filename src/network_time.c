/* Set the system clock (UTC) from the network.
 *
 * A server named by DHCP comes first, the public NTP pool is the fallback. */
#include "walldisplay/network_time.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "lwip/ip_addr.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>

/* The numbered "2" pool also has IPv6 addresses, for IPv6-only networks. */
#define FALLBACK_SERVER "2.pool.ntp.org"
#define FALLBACK_SLOT 1
#define FALLBACK_RESTORE_INTERVAL_US (10ULL * 60 * 1000 * 1000)
/* 2026-01-01: an answer from before this firmware existed is wrong. */
#define EARLIEST_PLAUSIBLE_TIME 1767225600

static const char *TAG = "network_time";
static atomic_bool s_valid;
static atomic_int s_synced_at_s = -1; /* Uptime in seconds. */
/* Used in lwIP's thread only. */
static char s_server[sizeof(((network_time_status_t *)0)->server)];
static esp_timer_handle_t s_restore_timer;

static void on_time_sync(struct timeval *now) {
    const bool valid = now != NULL && now->tv_sec >= EARLIEST_PLAUSIBLE_TIME;
    if (valid) atomic_store(&s_synced_at_s, (int)(esp_timer_get_time() / 1000000));
    const bool was_valid = atomic_exchange(&s_valid, valid);
    if (!valid) ESP_LOGW(TAG, "The network supplied an implausible time");
    else if (!was_valid) ESP_LOGI(TAG, "Clock set from the network");
}

/* Every DHCP answer that names a server, lease renewals included, clears the
 * other slots. ESP-IDF restores them only when the address changes.
 *
 * esp_sntp_setservername() itself hands the work to lwIP's thread and waits for
 * it. Never call it in that thread: it would wait for itself and stop the network. */
static void restore_fallback(void *arg) {
    (void)arg;
    esp_sntp_setservername(FALLBACK_SLOT, FALLBACK_SERVER);
}

esp_err_t network_time_init(void) {
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(FALLBACK_SERVER);
    config.start = false;
    config.wait_for_sync = false;
    config.server_from_dhcp = true;
    config.renew_servers_after_new_IP = true;
    config.index_of_first_server = FALLBACK_SLOT;
    config.sync_cb = on_time_sync;
    ESP_RETURN_ON_ERROR(esp_netif_sntp_init(&config), TAG, "NTP setup failed");

    const esp_timer_create_args_t timer = {.callback = restore_fallback, .name = "ntp_fallback"};
    return esp_timer_create(&timer, &s_restore_timer);
}

esp_err_t network_time_start(void) {
    ESP_RETURN_ON_ERROR(esp_netif_sntp_start(), TAG, "NTP start failed");
    return esp_timer_start_periodic(s_restore_timer, FALLBACK_RESTORE_INTERVAL_US);
}

bool network_time_valid(void) {
    return atomic_load(&s_valid);
}

/* lwIP moves to the other server only after a request without an answer, and that
 * clears the lowest bit of the old one. So at most one server has it set: the one
 * that answered last. While a request is open none has it, and the last name stays. */
static esp_err_t read_server(void *ctx) {
    network_time_status_t *status = ctx;
    for (unsigned char slot = 0; slot <= FALLBACK_SLOT; ++slot) {
        if ((esp_sntp_getreachability(slot) & 1) == 0) continue;
        const char *name = esp_sntp_getservername(slot);
        if (name == NULL) name = ipaddr_ntoa(esp_sntp_getserver(slot));
        snprintf(s_server, sizeof(s_server), "%s", name);
    }
    memcpy(status->server, s_server, sizeof(s_server));
    return ESP_OK;
}

void network_time_get_status(network_time_status_t *status) {
    *status = (network_time_status_t){.valid = network_time_valid(), .sync_age_s = -1};
    const int synced_at_s = atomic_load(&s_synced_at_s);
    if (synced_at_s >= 0) status->sync_age_s = (int)(esp_timer_get_time() / 1000000) - synced_at_s;
    (void)esp_netif_tcpip_exec(read_server, status);
}
