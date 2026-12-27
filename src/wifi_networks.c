/* The list of known Wi-Fi networks, without any driver or storage calls. */
#include "walldisplay/wifi_networks.h"

#include <string.h>

static bool printable(const char *text, size_t length) {
    for (size_t i = 0; i < length; ++i) {
        if ((unsigned char)text[i] < 0x20 || text[i] == 0x7f) return false;
    }
    return true;
}

bool wifi_network_valid(const wifi_network_t *network) {
    const size_t ssid = strnlen(network->ssid, sizeof(network->ssid));
    const size_t password = strnlen(network->password, sizeof(network->password));
    return ssid > 0 && ssid < sizeof(network->ssid) && password < sizeof(network->password) &&
           (password == 0 || password >= 8) && printable(network->ssid, ssid) && printable(network->password, password);
}

bool wifi_networks_valid(const wifi_networks_t *networks) {
    if (networks->count > WIFI_NETWORKS_MAX) return false;
    for (size_t i = 0; i < networks->count; ++i) {
        if (!wifi_network_valid(&networks->items[i]) || wifi_networks_find(networks, networks->items[i].ssid) != (int)i)
            return false;
    }
    return true;
}

int wifi_networks_find(const wifi_networks_t *networks, const char *ssid) {
    for (size_t i = 0; i < networks->count; ++i) {
        if (strcmp(networks->items[i].ssid, ssid) == 0) return (int)i;
    }
    return -1;
}

bool wifi_networks_put(wifi_networks_t *networks, const wifi_network_t *network) {
    if (!wifi_network_valid(network)) return false;
    int index = wifi_networks_find(networks, network->ssid);
    if (index < 0) {
        if (networks->count >= WIFI_NETWORKS_MAX) return false;
        index = networks->count++;
    }
    networks->items[index] = *network;
    return true;
}

void wifi_networks_remove(wifi_networks_t *networks, size_t index) {
    if (index >= networks->count) return;
    memmove(&networks->items[index], &networks->items[index + 1],
            (networks->count - index - 1) * sizeof(networks->items[0]));
    memset(&networks->items[--networks->count], 0, sizeof(networks->items[0]));
}

size_t wifi_networks_order(const wifi_networks_t *networks, const int8_t signal[WIFI_NETWORKS_MAX],
                           uint8_t order[WIFI_NETWORKS_MAX]) {
    for (size_t i = 0; i < networks->count; ++i) {
        size_t position = i;
        while (position > 0 && signal[order[position - 1]] < signal[i]) {
            order[position] = order[position - 1];
            --position;
        }
        order[position] = (uint8_t)i;
    }
    return networks->count;
}
