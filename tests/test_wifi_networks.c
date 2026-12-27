#include "walldisplay/wifi_networks.h"

#include <assert.h>
#include <string.h>

static wifi_network_t network(const char *ssid, const char *password) {
    wifi_network_t result = {0};
    strncpy(result.ssid, ssid, sizeof(result.ssid) - 1);
    strncpy(result.password, password, sizeof(result.password) - 1);
    return result;
}

int main(void) {
    wifi_networks_t list = {0};
    assert(wifi_networks_valid(&list) && wifi_networks_find(&list, "home") == -1);

    const wifi_network_t bad[] = {network("", "password"), network("short", "1234567"), network("tab\there", "")};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) assert(!wifi_networks_put(&list, &bad[i]));

    const char *names[] = {"home", "hidden", "cafe", "office", "phone", "sixth"};
    for (int i = 0; i < 6; ++i) {
        const wifi_network_t item = network(names[i], i == 2 ? "" : "password");
        assert(wifi_networks_put(&list, &item) == (i < 5));
    }
    assert(list.count == 5 && wifi_networks_valid(&list));

    /* A full list still accepts a change to a network that it holds. */
    const wifi_network_t changed = network("home", "another password");
    assert(wifi_networks_put(&list, &changed) && list.count == 5);
    assert(strcmp(list.items[0].password, "another password") == 0);

    /* Strongest first; what the scan missed keeps its place at the end. */
    const int8_t signal[] = {-70, WIFI_NETWORK_NOT_SEEN, -40, WIFI_NETWORK_NOT_SEEN, -70};
    const uint8_t expected[] = {2, 0, 4, 1, 3};
    uint8_t order[WIFI_NETWORKS_MAX];
    assert(wifi_networks_order(&list, signal, order) == 5 && memcmp(order, expected, sizeof(order)) == 0);

    wifi_networks_remove(&list, 9);
    wifi_networks_remove(&list, 0);
    assert(list.count == 4 && wifi_networks_find(&list, "home") == -1 && wifi_networks_find(&list, "phone") == 3);
    assert(list.items[4].password[0] == '\0');
    wifi_networks_remove(&list, 3);
    assert(list.count == 3 && strcmp(list.items[2].ssid, "office") == 0);

    /* Damaged storage is refused. */
    wifi_networks_t damaged = list;
    damaged.count = 6;
    assert(!wifi_networks_valid(&damaged));
    damaged = list;
    damaged.items[1] = damaged.items[0];
    assert(!wifi_networks_valid(&damaged));
    damaged = list;
    memset(damaged.items[0].ssid, 'a', sizeof(damaged.items[0].ssid));
    assert(!wifi_networks_valid(&damaged));
    return 0;
}
