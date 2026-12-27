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

#include <stdatomic.h>
#include <sys/time.h>

/* The numbered "2" pool also has IPv6 addresses, for IPv6-only networks. */
#define FALLBACK_SERVER "2.pool.ntp.org"
#define FALLBACK_SLOT 1
#define FALLBACK_RESTORE_INTERVAL_US (10ULL * 60 * 1000 * 1000)
/* 2026-01-01: an answer from before this firmware existed is wrong. */
#define EARLIEST_PLAUSIBLE_TIME 1767225600

static const char *TAG = "network_time";
static atomic_bool s_valid;
static esp_timer_handle_t s_restore_timer;

static void on_time_sync(struct timeval *now) {
    const bool valid = now != NULL && now->tv_sec >= EARLIEST_PLAUSIBLE_TIME;
    const bool was_valid = atomic_exchange(&s_valid, valid);
    if (!valid) ESP_LOGW(TAG, "The network supplied an implausible time");
    else if (!was_valid) ESP_LOGI(TAG, "Clock set from the network");
}

/* Every DHCP answer that names a server, lease renewals included, clears the
 * other slots. ESP-IDF restores them only when the address changes. */
static esp_err_t set_fallback(void *ctx) {
    (void)ctx;
    esp_sntp_setservername(FALLBACK_SLOT, FALLBACK_SERVER);
    return ESP_OK;
}

static void restore_fallback(void *arg) {
    (void)arg;
    (void)esp_netif_tcpip_exec(set_fallback, NULL);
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
