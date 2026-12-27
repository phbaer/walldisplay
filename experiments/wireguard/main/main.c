/* Checks the WireGuard library in the emulator; run.sh plays the server.
 *
 * 1. Try to connect before the clock is set. A server that has seen this key
 *    before must refuse, because the handshake timestamp went backwards.
 * 2. Set the clock over NTP and connect again.
 * 3. Send a request through the tunnel every second and report every change,
 *    while run.sh interrupts the network and restarts the server. */
#include "walldisplay/network_time.h"

#include "esp_eth.h"
#include "esp_eth_mac_openeth.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "esp_timer.h"
#include "esp_wireguard.h"
#include "keys.h"
#include "lwip/netif.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include <fcntl.h>
#include <string.h>
#include <time.h>

/* Outside the tunnel's own subnet, like a Home Assistant behind the server. */
#define SERVICE_ADDRESS "192.168.77.1"
#define SERVICE_PORT 7000
#define REBUILD_AFTER_FAILURES 4

static const char *TAG = "trial";
static EventGroupHandle_t s_ready;
static wireguard_config_t s_config = ESP_WIREGUARD_CONFIG_DEFAULT();
static wireguard_ctx_t s_ctx = ESP_WIREGUARD_CONTEXT_DEFAULT();

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg; (void)base; (void)id; (void)data;
    xEventGroupSetBits(s_ready, 1);
}

static void report(const char *step) {
    TaskHandle_t tcpip = xTaskGetHandle("tcpip");
    ESP_LOGI(TAG, "MEM %s: internal %u, largest %u, lwIP stack never used %u", step,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             tcpip ? (unsigned)uxTaskGetStackHighWaterMark(tcpip) : 0);
}

/* lwIP may only be used from its own thread; the library does not see to that. */
static esp_err_t init_tunnel(void *arg) { (void)arg; return esp_wireguard_init(&s_config, &s_ctx); }
static esp_err_t connect_tunnel(void *arg) { (void)arg; return esp_wireguard_connect(&s_ctx); }
static esp_err_t disconnect_tunnel(void *arg) { (void)arg; return esp_wireguard_disconnect(&s_ctx); }
static esp_err_t tunnel_up(void *arg) { (void)arg; return esp_wireguard_peer_is_up(&s_ctx); }
static esp_err_t allow_service(void *arg) {
    (void)arg;
    return esp_wireguard_add_allowed_ip(&s_ctx, SERVICE_ADDRESS, "255.255.255.255");
}

static bool open_tunnel(int seconds) {
    const int64_t started = esp_timer_get_time();
    esp_err_t err = esp_netif_tcpip_exec(connect_tunnel, NULL);
    if (err == ESP_OK) err = esp_netif_tcpip_exec(allow_service, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "connect: %s", esp_err_to_name(err));
        return false;
    }
    for (int i = 0; i < seconds * 10; ++i) {
        if (esp_netif_tcpip_exec(tunnel_up, NULL) == ESP_OK) {
            ESP_LOGI(TAG, "tunnel up after %d ms", (int)((esp_timer_get_time() - started) / 1000));
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return false;
}

static int open_service(bool through_tunnel) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    const struct timeval timeout = {.tv_sec = 3};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    if (through_tunnel) {
        struct ifreq interface = {0};
        netif_index_to_name(netif_get_index(s_ctx.netif), interface.ifr_name);
        if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &interface, sizeof(interface)) != 0) {
            ESP_LOGE(TAG, "bind to tunnel failed: %d", errno);
        }
    }
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(SERVICE_PORT)};
    inet_pton(AF_INET, SERVICE_ADDRESS, &to.sin_addr);
    /* A blocking connect() ignores the timeouts above and takes 18 s to fail. */
    fcntl(fd, F_SETFL, O_NONBLOCK);
    (void)connect(fd, (struct sockaddr *)&to, sizeof(to));
    fd_set writable;
    FD_ZERO(&writable);
    FD_SET(fd, &writable);
    struct timeval wait = timeout;
    int error = 0;
    socklen_t size = sizeof(error);
    if (select(fd + 1, NULL, &writable, NULL, &wait) != 1 ||
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) != 0 || error != 0) {
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, 0);
    return fd;
}

static bool echo(int fd, char *buffer, size_t size) {
    if (send(fd, buffer, size, 0) != (int)size) return false;
    for (size_t got = 0; got < size;) {
        const int n = recv(fd, buffer + got, size - got, 0);
        if (n <= 0) return false;
        got += n;
    }
    return true;
}

static void start_network(void) {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(network_time_init());
    s_ready = xEventGroupCreate();
    const esp_netif_config_t netif_config = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t *netif = esp_netif_new(&netif_config);
    const eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.autonego_timeout_ms = 100;
    const esp_eth_config_t eth_config =
        ETH_DEFAULT_CONFIG(esp_eth_mac_new_openeth(&mac_config), esp_eth_phy_new_generic(&phy_config));
    esp_eth_handle_t eth;
    ESP_ERROR_CHECK(esp_eth_driver_install(&eth_config, &eth));
    ESP_ERROR_CHECK(esp_netif_attach(netif, esp_eth_new_netif_glue(eth)));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_ip, NULL));
    ESP_ERROR_CHECK(esp_eth_start(eth));
    xEventGroupWaitBits(s_ready, 1, pdFALSE, pdTRUE, portMAX_DELAY);
}

void app_main(void) {
    static char buffer[4096];
    ESP_ERROR_CHECK(nvs_flash_init());
    start_network();
    report("network up");

    s_config.private_key = PANEL_PRIVATE_KEY;
    s_config.public_key = SERVER_PUBLIC_KEY;
    s_config.preshared_key = PRESHARED_KEY;
    s_config.address = "10.99.0.2";
    s_config.netmask = "255.255.255.0";
    s_config.endpoint = "10.0.2.2";
    s_config.persistent_keepalive = 25;
    ESP_ERROR_CHECK(esp_netif_tcpip_exec(init_tunnel, NULL));

    const bool without_clock = open_tunnel(20);
    ESP_LOGI(TAG, "RESULT clock unset (%lld): tunnel %s", (long long)time(NULL), without_clock ? "up" : "refused");
    ESP_ERROR_CHECK(esp_netif_tcpip_exec(disconnect_tunnel, NULL));

    ESP_ERROR_CHECK(network_time_start());
    for (int i = 0; i < 600 && !network_time_valid(); ++i) vTaskDelay(pdMS_TO_TICKS(100));
    ESP_LOGI(TAG, "RESULT clock valid %d (%lld)", network_time_valid(), (long long)time(NULL));
    report("before tunnel");
    ESP_LOGI(TAG, "RESULT clock set: tunnel %s", open_tunnel(20) ? "up" : "refused");
    report("tunnel up");

    memset(buffer, 'x', sizeof(buffer));
    int fd = open_service(false);
    ESP_LOGI(TAG, "RESULT service without tunnel: %s", fd >= 0 && echo(fd, buffer, 64) ? "answers" : "no answer");
    if (fd >= 0) close(fd);

    fd = open_service(true);
    ESP_LOGI(TAG, "RESULT service through tunnel: %s", fd >= 0 ? "reachable" : "unreachable");
    if (fd >= 0) {
        const int64_t from = esp_timer_get_time();
        int blocks = 0;
        while (blocks < 128 && echo(fd, buffer, sizeof(buffer))) ++blocks;
        ESP_LOGI(TAG, "RESULT echoed %d of 128 blocks of 4 KiB in %d ms", blocks,
                 (int)((esp_timer_get_time() - from) / 1000));
        close(fd);
    }
    report("after transfer");

    bool was_ok = false;
    int failures = 0, rebuilds = 0;
    for (int round = 0;; ++round) {
        fd = open_service(true);
        const bool ok = fd >= 0 && echo(fd, buffer, 64);
        if (fd >= 0) close(fd);
        if (ok != was_ok) ESP_LOGI(TAG, "LINK %s", ok ? "ok" : "lost");
        was_ok = ok;
        failures = ok ? 0 : failures + 1;
        /* The library keeps a session the server has forgotten until it expires
         * after 180 s. A new tunnel makes a new handshake at once. */
        if (failures == REBUILD_AFTER_FAILURES) {
            failures = 0;
            ESP_ERROR_CHECK(esp_netif_tcpip_exec(disconnect_tunnel, NULL));
            const bool up = open_tunnel(6);
            ESP_LOGI(TAG, "LINK tunnel rebuilt %d times, %s", ++rebuilds, up ? "up" : "no answer");
        }
        if (round % 60 == 0) report("running");
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
