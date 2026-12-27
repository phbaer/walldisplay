#include "walldisplay/wireguard_config.h"

#include <arpa/inet.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define KEY_A "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA="
#define KEY_B "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBA="
#define INTERFACE "[Interface]\nPrivateKey = " KEY_A "\nAddress = 10.9.0.4/32\n"
#define PEER_KEY "[Peer]\nPublicKey = " KEY_B "\n"
#define ENDPOINT "Endpoint = vpn.example:51820\n"
#define ALL "AllowedIPs = 0.0.0.0/0\n"

static wireguard_settings_t s;

static void rejected(const char *text, const char *part) {
    const char *error = wireguard_config_parse(text, &s);
    if (error == NULL || strstr(error, part) == NULL) fprintf(stderr, "%s -> %s\n", part, error ? error : "accepted");
    assert(error != NULL && strstr(error, part) != NULL);
    assert(strstr(error, "AAAA") == NULL);
}

int main(void) {
    /* What a UniFi console exports, with Windows line ends and comments. */
    assert(wireguard_config_parse(
        "# client\r\n[Interface]\r\nPrivateKey = " KEY_A "\r\nAddress = 10.9.0.4/32,fd00::3/128\r\n"
        "DNS = 10.9.0.1,fd00::1\r\nMTU = 1420\r\n\r\n[Peer]\r\nPublicKey = " KEY_B " # server\r\n"
        "PresharedKey=" KEY_A "\r\nAllowedIPs = 0.0.0.0/0,::/0\r\nEndpoint = vpn.example:51822\r\n", &s) == NULL);
    assert(!strcmp(s.private_key, KEY_A) && !strcmp(s.public_key, KEY_B) && !strcmp(s.preshared_key, KEY_A));
    assert(s.address == inet_addr("10.9.0.4") && s.dns == inet_addr("10.9.0.1"));
    assert(!strcmp(s.host, "vpn.example") && s.port == 51822);
    assert(s.route_count == 1 && s.routes[0].network == 0 && s.routes[0].mask == 0);

    /* Several networks, over several lines; host bits are cleared. */
    assert(wireguard_config_parse(INTERFACE "DNS = home.example, 10.0.0.1" "\n" PEER_KEY ENDPOINT
        "allowedips = 10.0.5.7/16, 192.168.1.0/24\nAllowedIPs = 172.16.0.9", &s) == NULL);
    assert(s.route_count == 3 && s.preshared_key[0] == 0 && s.dns == inet_addr("10.0.0.1"));
    assert(s.routes[0].network == inet_addr("10.0.0.0") && s.routes[0].mask == inet_addr("255.255.0.0"));
    assert(s.routes[2].network == inet_addr("172.16.0.9") && s.routes[2].mask == UINT32_MAX);

    rejected("", "PrivateKey is missing");
    rejected("hello", "start with [Interface]");
    rejected("[Interface]\nPrivateKey = short\n", "PrivateKey");
    rejected("[Interface]\nPrivateKey = AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAB=\n", "PrivateKey");
    rejected("[Interface]\nPrivateKey = " KEY_A "\nAddress = fd00::3/128\n" PEER_KEY ENDPOINT ALL, "IPv4 Address");
    rejected("[Interface]\nAddress = 10.0.0.300\n", "Address");
    rejected("[Interface]\nAddress = 10.0.0.3/33\n", "Address");
    rejected(INTERFACE "nonsense\n", "Name = value");
    rejected(INTERFACE "PublicKey = " KEY_A "\n", "does not know");
    rejected(INTERFACE ENDPOINT, "does not know");
    rejected(INTERFACE "[Peer]\n" ENDPOINT ALL, "PublicKey is missing");
    rejected(INTERFACE PEER_KEY ALL, "Endpoint is missing");
    rejected(INTERFACE PEER_KEY ENDPOINT "AllowedIPs = ::/0\n", "no IPv4 network");
    rejected(INTERFACE PEER_KEY ENDPOINT "AllowedIPs = 10.0.0.0/8/8\n", "AllowedIPs");
    rejected(INTERFACE PEER_KEY ENDPOINT "AllowedIPs = 10.1.0.0/16,10.2.0.0/16,10.3.0.0/16,10.4.0.0/16,10.5.0.0/16\n", "more than 4");
    rejected(INTERFACE PEER_KEY ENDPOINT ALL PEER_KEY, "one [Peer]");
    const char *endpoints[] = {"vpn.example", "vpn.example:", "vpn.example:0", "vpn.example:70000", ":51820",
                               "[fd00::1]:51820", "<b>:51820", "a b:51820"};
    for (size_t i = 0; i < sizeof(endpoints) / sizeof(endpoints[0]); ++i) {
        char text[256];
        snprintf(text, sizeof(text), INTERFACE PEER_KEY "Endpoint = %s\n", endpoints[i]);
        rejected(text, "Endpoint must be");
    }
    char text[256] = INTERFACE PEER_KEY "Endpoint = ";
    memset(text + strlen(text), 'a', 64);
    strcat(text, ":51820\n");
    rejected(text, "too long");
    return 0;
}
