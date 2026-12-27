#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WIFI_NETWORKS_MAX 5
#define WIFI_NETWORK_SSID_LEN 32
#define WIFI_NETWORK_PASSWORD_LEN 64
/** Signal of a network that the last scan did not report. */
#define WIFI_NETWORK_NOT_SEEN INT8_MIN

typedef struct {
    char ssid[WIFI_NETWORK_SSID_LEN + 1];
    char password[WIFI_NETWORK_PASSWORD_LEN + 1]; /* Empty for an open network. */
    bool uses_tunnel; /* Use the WireGuard tunnel, if one is configured. */
    bool tested;      /* The panel has connected to it from the setup page. */
} wifi_network_t;

/** The known networks. The first one is also what older firmware reads. */
typedef struct {
    uint8_t count;
    wifi_network_t items[WIFI_NETWORKS_MAX];
} wifi_networks_t;

/** Whether the name and password can belong to a real network. */
bool wifi_network_valid(const wifi_network_t *network);
/** Whether a list read from storage is complete and has only valid, distinct networks. */
bool wifi_networks_valid(const wifi_networks_t *networks);
/** Return the index of a network, or -1. */
int wifi_networks_find(const wifi_networks_t *networks, const char *ssid);
/** Add a network, or replace the one with the same name. Returns false when
 * the network is invalid or the list is full. */
bool wifi_networks_put(wifi_networks_t *networks, const wifi_network_t *network);
void wifi_networks_remove(wifi_networks_t *networks, size_t index);
/** Order the networks for connecting: the strongest first, then those the scan
 * did not report, because a hidden network never appears in one. */
size_t wifi_networks_order(const wifi_networks_t *networks, const int8_t signal[WIFI_NETWORKS_MAX],
                           uint8_t order[WIFI_NETWORKS_MAX]);
