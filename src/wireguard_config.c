/* Reads the client file that WireGuard servers export (wg-quick format).
 * The tunnel carries IPv4 only, so IPv6 entries in lists are skipped. */
#include "walldisplay/wireguard_config.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <stdbool.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>

typedef struct { const char *start; size_t length; } span_t;

static span_t trim(const char *start, const char *end) {
    while (start < end && isspace((unsigned char)*start)) ++start;
    while (end > start && isspace((unsigned char)end[-1])) --end;
    return (span_t){start, (size_t)(end - start)};
}

static bool is(span_t span, const char *text) {
    return span.length == strlen(text) && strncasecmp(span.start, text, span.length) == 0;
}

static bool copy(span_t span, char *output, size_t size) {
    if (span.length >= size) return false;
    memcpy(output, span.start, span.length);
    output[span.length] = '\0';
    return true;
}

static bool number(span_t span, unsigned max, unsigned *value) {
    if (span.length == 0 || span.length > 5) return false;
    *value = 0;
    for (size_t i = 0; i < span.length; ++i) {
        if (!isdigit((unsigned char)span.start[i])) return false;
        *value = *value * 10 + (unsigned)(span.start[i] - '0');
    }
    return *value <= max;
}

/* 32 bytes in base64: 43 digits, the last with two unused zero bits, and "=". */
static bool key(span_t span, char output[WIREGUARD_KEY_LEN + 1]) {
    if (span.length != WIREGUARD_KEY_LEN || span.start[WIREGUARD_KEY_LEN - 1] != '=') return false;
    for (size_t i = 0; i < WIREGUARD_KEY_LEN - 1; ++i) {
        const char c = span.start[i];
        if (!isalnum((unsigned char)c) && c != '+' && c != '/') return false;
    }
    return strchr("AEIMQUYcgkosw048", span.start[WIREGUARD_KEY_LEN - 2]) != NULL &&
           copy(span, output, WIREGUARD_KEY_LEN + 1);
}

/* "address" or "address/prefix"; the prefix defaults to a single address. */
static bool ipv4(span_t span, uint32_t *address, uint32_t *mask) {
    const char *slash = memchr(span.start, '/', span.length);
    unsigned prefix = 32;
    if (slash != NULL) {
        const span_t digits = {slash + 1, span.length - (size_t)(slash + 1 - span.start)};
        if (!number(digits, 32, &prefix)) return false;
        span.length = (size_t)(slash - span.start);
    }
    char text[INET_ADDRSTRLEN];
    struct in_addr parsed;
    if (!copy(span, text, sizeof(text)) || inet_pton(AF_INET, text, &parsed) != 1) return false;
    *address = parsed.s_addr;
    *mask = prefix == 0 ? 0 : htonl(UINT32_MAX << (32 - prefix));
    return true;
}

static bool next_item(span_t *list, span_t *item) {
    if (list->length == 0) return false;
    const char *end = list->start + list->length;
    const char *comma = memchr(list->start, ',', list->length);
    *item = trim(list->start, comma != NULL ? comma : end);
    list->start = comma != NULL ? comma + 1 : end;
    list->length = (size_t)(end - list->start);
    return true;
}

static bool is_ipv6(span_t item) { return memchr(item.start, ':', item.length) != NULL; }

static const char *read_address(span_t list, wireguard_settings_t *settings) {
    span_t item;
    uint32_t mask;
    while (settings->address == 0 && next_item(&list, &item)) {
        if (!is_ipv6(item) && (!ipv4(item, &settings->address, &mask) || settings->address == 0))
            return "WireGuard: Address is not valid";
    }
    return NULL;
}

static const char *read_dns(span_t list, wireguard_settings_t *settings) {
    span_t item;
    uint32_t mask;
    /* Anything else in this list is a search domain, which the panel has no use for. */
    while (settings->dns == 0 && next_item(&list, &item)) (void)ipv4(item, &settings->dns, &mask);
    return NULL;
}

static const char *read_routes(span_t list, wireguard_settings_t *settings) {
    span_t item;
    while (next_item(&list, &item)) {
        if (item.length == 0 || is_ipv6(item)) continue;
        if (settings->route_count == WIREGUARD_MAX_ROUTES) return "WireGuard: AllowedIPs has more than 4 IPv4 networks";
        uint32_t address, mask;
        if (!ipv4(item, &address, &mask)) return "WireGuard: AllowedIPs is not valid";
        settings->routes[settings->route_count].network = address & mask;
        settings->routes[settings->route_count++].mask = mask;
    }
    return NULL;
}

static const char *read_endpoint(span_t value, wireguard_settings_t *settings) {
    static const char *const invalid = "WireGuard: Endpoint must be a name or IPv4 address with a port";
    const char *colon = memchr(value.start, ':', value.length);
    if (colon == NULL) return invalid;
    const span_t host = {value.start, (size_t)(colon - value.start)};
    const span_t digits = {colon + 1, value.length - host.length - 1};
    unsigned port;
    if (host.length == 0 || !number(digits, UINT16_MAX, &port) || port == 0) return invalid;
    for (size_t i = 0; i < host.length; ++i) {
        const char c = host.start[i];
        if (!isalnum((unsigned char)c) && c != '.' && c != '-') return invalid;
    }
    if (!copy(host, settings->host, sizeof(settings->host))) return "WireGuard: the Endpoint name is too long";
    settings->port = (uint16_t)port;
    return NULL;
}

static bool is_ignored(span_t name) {
    static const char *const names[] = {"ListenPort", "FwMark", "MTU", "Table", "PreUp", "PostUp", "PreDown",
                                        "PostDown", "SaveConfig", "PersistentKeepalive"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) if (is(name, names[i])) return true;
    return false;
}

static const char *read_line(span_t line, bool in_peer, wireguard_settings_t *settings) {
    const char *equals = memchr(line.start, '=', line.length);
    if (equals == NULL) return "WireGuard: a line is not \"Name = value\"";
    const span_t name = trim(line.start, equals), value = trim(equals + 1, line.start + line.length);
    if (!in_peer) {
        if (is(name, "PrivateKey")) return key(value, settings->private_key) ? NULL : "WireGuard: PrivateKey is not valid";
        if (is(name, "Address")) return read_address(value, settings);
        if (is(name, "DNS")) return read_dns(value, settings);
    } else {
        if (is(name, "PublicKey")) return key(value, settings->public_key) ? NULL : "WireGuard: PublicKey is not valid";
        if (is(name, "PresharedKey"))
            return key(value, settings->preshared_key) ? NULL : "WireGuard: PresharedKey is not valid";
        if (is(name, "AllowedIPs")) return read_routes(value, settings);
        if (is(name, "Endpoint")) return read_endpoint(value, settings);
    }
    return is_ignored(name) ? NULL : "WireGuard: the file has a setting this panel does not know";
}

const char *wireguard_config_parse(const char *text, wireguard_settings_t *settings) {
    enum { NO_SECTION, INTERFACE, PEER } section = NO_SECTION;
    memset(settings, 0, sizeof(*settings));
    while (*text != '\0') {
        const size_t length = strcspn(text, "\r\n");
        const span_t line = trim(text, text + strcspn(text, "#\r\n"));
        text += length;
        text += strspn(text, "\r\n");
        if (line.length == 0) continue;
        if (is(line, "[Interface]")) {
            section = INTERFACE;
        } else if (is(line, "[Peer]")) {
            if (section == PEER) return "WireGuard: only one [Peer] is supported";
            section = PEER;
        } else {
            if (section == NO_SECTION) return "WireGuard: the file must start with [Interface]";
            const char *error = read_line(line, section == PEER, settings);
            if (error != NULL) return error;
        }
    }
    if (settings->private_key[0] == '\0') return "WireGuard: PrivateKey is missing";
    if (settings->address == 0) return "WireGuard: an IPv4 Address is missing";
    if (settings->public_key[0] == '\0') return "WireGuard: PublicKey is missing";
    if (settings->host[0] == '\0') return "WireGuard: Endpoint is missing";
    if (settings->route_count == 0) return "WireGuard: AllowedIPs has no IPv4 network";
    return NULL;
}
