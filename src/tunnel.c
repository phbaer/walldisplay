/* Optional WireGuard client.
 *
 * AllowedIPs of the configured file decides what uses the tunnel, except that
 * the panel's own Wi-Fi network stays direct. While the tunnel is down, lwIP
 * falls back to the direct route. The library does no locking, so every call
 * to it runs in lwIP's thread. */
#include "walldisplay/tunnel.h"

#include "walldisplay/app_config.h"
#include "walldisplay/network_time.h"
#include "walldisplay/wifi_manager.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wireguard.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/dns.h"
#include "lwip/netif.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* Lines that split packets above about 1420 bytes lose them, because lwIP is
 * built without reassembly. With a small MTU, servers send segments that fit. */
#define TUNNEL_MTU 1280
/* Keeps the mapping in the routers on the way open, so commands reach the panel. */
#define KEEPALIVE_S 25
#define POLL_MS 250
/* The library keeps a session that the server has forgotten, for up to three
 * minutes. Silence for this long rebuilds the tunnel, less often each time. */
#define REBUILD_AFTER_MS 20000
#define REBUILD_AFTER_MAX_MS 320000

static const char *TAG = "tunnel";
static wireguard_settings_t s_settings;
static wireguard_config_t s_config = ESP_WIREGUARD_CONFIG_DEFAULT();
static wireguard_ctx_t s_ctx = ESP_WIREGUARD_CONTEXT_DEFAULT();
static char s_address[16];
static ip_addr_t s_direct_dns[2];
static bool s_mqtt_expected;
static atomic_int s_state = TUNNEL_OFF;
static atomic_bool s_mqtt_connected;
static _Atomic time_t s_handshake;

/* ---- In lwIP's thread ---------------------------------------------------- */

struct netif *__real_ip4_route_src_hook(const ip4_addr_t *src, const ip4_addr_t *dest);

/* lwIP routes by the subnets of its interfaces only. It asks this hook without
 * a source address once no subnet matches, just before the default route. */
struct netif *__wrap_ip4_route_src_hook(const ip4_addr_t *src, const ip4_addr_t *dest) {
    struct netif *found = __real_ip4_route_src_hook(src, dest);
    if (found != NULL || src != NULL || s_ctx.netif == NULL || !netif_is_link_up(s_ctx.netif)) return found;
    for (size_t i = 0; i < s_settings.route_count; ++i) {
        if ((dest->addr & s_settings.routes[i].mask) == s_settings.routes[i].network) return s_ctx.netif;
    }
    return NULL;
}

static esp_err_t init(void *arg) {
    (void)arg;
    return esp_wireguard_init(&s_config, &s_ctx);
}

static esp_err_t connect_peer(void *arg) {
    (void)arg;
    ESP_RETURN_ON_ERROR(esp_wireguard_connect(&s_ctx), TAG, "connect");
    s_ctx.netif->mtu = TUNNEL_MTU;
    for (size_t i = 0; i < s_settings.route_count; ++i) {
        const ip4_addr_t network = {s_settings.routes[i].network}, mask = {s_settings.routes[i].mask};
        char network_text[16], mask_text[16];
        ip4addr_ntoa_r(&network, network_text, sizeof(network_text));
        ip4addr_ntoa_r(&mask, mask_text, sizeof(mask_text));
        ESP_RETURN_ON_ERROR(esp_wireguard_add_allowed_ip(&s_ctx, network_text, mask_text), TAG, "allowed network");
    }
    return ESP_OK;
}

/* Names of the remote network resolve only there. The direct servers return
 * when the tunnel is down, also to look up the tunnel's own server. */
static void select_dns(bool through_tunnel) {
    if (s_settings.dns == 0) return;
    const ip_addr_t remote = IPADDR4_INIT(s_settings.dns);
    const ip_addr_t current = *dns_getserver(0);
    const bool selected = ip_addr_cmp(&current, &remote);
    if (through_tunnel && !selected) {
        s_direct_dns[0] = current;
        s_direct_dns[1] = *dns_getserver(1);
        dns_setserver(0, &remote);
        dns_setserver(1, &current);
    } else if (!through_tunnel && selected) {
        dns_setserver(0, &s_direct_dns[0]);
        dns_setserver(1, &s_direct_dns[1]);
    }
}

static esp_err_t check_session(void *arg) {
    (void)arg;
    const bool up = esp_wireguard_peer_is_up(&s_ctx) == ESP_OK;
    time_t handshake;
    if (esp_wireguard_latest_handshake(&s_ctx, &handshake) == ESP_OK) atomic_store(&s_handshake, handshake);
    select_dns(up);
    return up ? ESP_OK : ESP_ERR_INVALID_STATE;
}

static esp_err_t disconnect(void *arg) {
    (void)arg;
    select_dns(false);
    return s_ctx.netif != NULL ? esp_wireguard_disconnect(&s_ctx) : ESP_OK;
}

/* ---- Tunnel task --------------------------------------------------------- */

static void set_state(tunnel_state_t state) {
    static const char *const names[] = {"off", "not used on this network", "waiting for the time", "connecting", "connected", "failed"};
    if (atomic_exchange(&s_state, state) != (int)state) ESP_LOGI(TAG, "Tunnel %s", names[state]);
}

/* Returns once the tunnel has been silent for limit_ms, or is not wanted here. */
static void watch(uint32_t limit_ms, uint32_t *next_limit_ms) {
    for (uint32_t silent_ms = 0; silent_ms < limit_ms && wifi_manager_uses_tunnel(); silent_ms += POLL_MS) {
        const bool up = esp_netif_tcpip_exec(check_session, NULL) == ESP_OK;
        set_state(up ? TUNNEL_CONNECTED : TUNNEL_CONNECTING);
        if (up && (!s_mqtt_expected || atomic_load(&s_mqtt_connected))) {
            silent_ms = 0;
            limit_ms = REBUILD_AFTER_MS;
            *next_limit_ms = REBUILD_AFTER_MS;
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}

static void tunnel_task(void *arg) {
    (void)arg;
    bool initialized = false;
    uint32_t limit_ms = REBUILD_AFTER_MS;
    for (;;) {
        while (!wifi_manager_uses_tunnel()) {
            set_state(TUNNEL_NOT_USED_HERE);
            vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        }
        /* A server refuses a known key whose handshake carries an older time. */
        if (!network_time_valid()) {
            set_state(TUNNEL_WAITING_FOR_TIME);
            vTaskDelay(pdMS_TO_TICKS(POLL_MS));
            continue;
        }
        set_state(TUNNEL_CONNECTING);
        esp_err_t err = initialized ? ESP_OK : esp_netif_tcpip_exec(init, NULL);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Setup failed: %s", esp_err_to_name(err));
            set_state(TUNNEL_FAILED);
            vTaskDelete(NULL);
            return;
        }
        initialized = true;
        /* ESP_ERR_RETRY: the server's name is still being looked up. */
        while ((err = esp_netif_tcpip_exec(connect_peer, NULL)) == ESP_ERR_RETRY && wifi_manager_uses_tunnel())
            vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        if (err != ESP_OK) ESP_LOGW(TAG, "Connecting failed: %s", esp_err_to_name(err));
        uint32_t next_limit_ms = limit_ms * 2 < REBUILD_AFTER_MAX_MS ? limit_ms * 2 : REBUILD_AFTER_MAX_MS;
        if (err == ESP_OK) watch(limit_ms, &next_limit_ms);
        else vTaskDelay(pdMS_TO_TICKS(limit_ms));
        const bool wanted = wifi_manager_uses_tunnel();
        if (wanted) ESP_LOGW(TAG, "No answer, rebuilding the tunnel");
        limit_ms = wanted ? next_limit_ms : REBUILD_AFTER_MS;
        (void)esp_netif_tcpip_exec(disconnect, NULL);
    }
}

esp_err_t tunnel_start(void) {
    if (!app_config_get_wireguard(&s_settings)) return ESP_OK;
    const ip4_addr_t address = {s_settings.address};
    ip4addr_ntoa_r(&address, s_address, sizeof(s_address));
    s_mqtt_expected = app_config_get()->mqtt_uri[0] != '\0';
    s_config.private_key = s_settings.private_key;
    s_config.public_key = s_settings.public_key;
    s_config.preshared_key = s_settings.preshared_key[0] != '\0' ? s_settings.preshared_key : NULL;
    s_config.address = s_address;
    s_config.netmask = "255.255.255.255";
    s_config.endpoint = s_settings.host;
    s_config.port = s_settings.port;
    s_config.persistent_keepalive = KEEPALIVE_S;
    set_state(wifi_manager_uses_tunnel() ? TUNNEL_WAITING_FOR_TIME : TUNNEL_NOT_USED_HERE);
    if (xTaskCreate(tunnel_task, "tunnel", 4096, NULL, 4, NULL) == pdPASS) return ESP_OK;
    set_state(TUNNEL_FAILED);
    return ESP_ERR_NO_MEM;
}

void tunnel_wait(uint32_t timeout_ms) {
    for (uint32_t waited = 0; waited < timeout_ms; waited += POLL_MS) {
        const int state = atomic_load(&s_state);
        if (state != TUNNEL_WAITING_FOR_TIME && state != TUNNEL_CONNECTING) return;
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}

void tunnel_set_mqtt_connected(bool connected) { atomic_store(&s_mqtt_connected, connected); }

void tunnel_get_status(tunnel_status_t *status) {
    memset(status, 0, sizeof(*status));
    status->state = (tunnel_state_t)atomic_load(&s_state);
    status->handshake_age_s = -1;
    if (status->state == TUNNEL_OFF) return;
    strlcpy(status->address, s_address, sizeof(status->address));
    snprintf(status->server, sizeof(status->server), "%s:%u", s_settings.host, s_settings.port);
    const time_t handshake = atomic_load(&s_handshake);
    if (handshake != 0) {
        const time_t age = time(NULL) - handshake;
        status->handshake_age_s = age > 0 ? (int)age : 0;
    }
}
