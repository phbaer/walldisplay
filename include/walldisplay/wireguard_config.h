#pragma once

#include <stddef.h>
#include <stdint.h>

#define WIREGUARD_TEXT_MAX_LEN 1536
#define WIREGUARD_KEY_LEN 44
#define WIREGUARD_HOST_MAX_LEN 63
#define WIREGUARD_MAX_ROUTES 4

/** Client settings from a WireGuard file. IPv4 values are in network order. */
typedef struct {
    char private_key[WIREGUARD_KEY_LEN + 1];
    char public_key[WIREGUARD_KEY_LEN + 1];
    char preshared_key[WIREGUARD_KEY_LEN + 1]; /* Empty when unused. */
    char host[WIREGUARD_HOST_MAX_LEN + 1];
    uint16_t port;
    uint32_t address;
    uint32_t dns; /* 0 when unused. */
    struct { uint32_t network, mask; } routes[WIREGUARD_MAX_ROUTES];
    size_t route_count;
} wireguard_settings_t;

/** Read the text of a WireGuard client file. Returns NULL on success, otherwise
 * a message for the user that never contains a value from the file. */
const char *wireguard_config_parse(const char *text, wireguard_settings_t *settings);
