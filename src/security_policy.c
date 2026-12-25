#include "walldisplay/security_policy.h"
#include <string.h>
bool screenshot_authorized(const char *token, const char *header) {
    if (!token || !token[0] || !header || strncmp(header, "Bearer ", 7)) return false;
    const char *value = header + 7;
    size_t length = strlen(token);
    if (strlen(value) != length) return false;
    unsigned difference = 0;
    for (size_t i = 0; i < length; ++i) difference |= (unsigned char)value[i] ^ (unsigned char)token[i];
    return difference == 0;
}
bool mqtt_replayed_command(const char *base, const char *topic, bool retained) {
    if (!base || !topic || !retained) return false;
    size_t length = strlen(base);
    return strncmp(base, topic, length) == 0 && strncmp(topic + length, "/cmd/", 5) == 0;
}

bool json_depth_safe(const char *text) {
    unsigned depth = 0;
    bool quoted = false, escaped = false;
    if (!text) return false;
    for (; *text; ++text) {
        if (quoted) {
            if (escaped) escaped = false;
            else if (*text == '\\') escaped = true;
            else if (*text == '"') quoted = false;
        } else if (*text == '"') quoted = true;
        else if (*text == '{' || *text == '[') {
            if (++depth > 16) return false;
        } else if ((*text == '}' || *text == ']') && depth) --depth;
    }
    return true;
}

bool update_manifest_url_valid(const char *url) {
    static const char prefix[] = "https://";
    const size_t prefix_length = sizeof(prefix) - 1;
    if (!url || strncmp(url, prefix, prefix_length) != 0) return false;
    for (const char *p = url; *p; ++p) {
        const unsigned char c = (unsigned char)*p;
        if (c <= 0x20 || c >= 0x7f) return false;
    }
    const char *host = url + prefix_length;
    size_t host_length = 0;
    while (host[host_length] != '\0' && host[host_length] != '/') {
        const char c = host[host_length];
        const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                             c == '.' || c == '-' || c == '[' || c == ']' || c == ':';
        if (!allowed) return false;
        ++host_length;
    }
    if (host_length == 0 || host_length > 253 || host[host_length] != '/') return false;
    return host[host_length + 1] != '\0';
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static bool is_identifier_char(char c) {
    return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-';
}

static size_t identifier_length(const char *text, bool *numeric) {
    size_t length = 0;
    *numeric = true;
    for (; is_identifier_char(text[length]); ++length) {
        if (!is_digit(text[length])) *numeric = false;
    }
    return length;
}

/* Dot-separated identifiers; returns the first character after them, or NULL. */
static const char *skip_identifiers(const char *text, bool prerelease) {
    while (true) {
        bool numeric;
        const size_t length = identifier_length(text, &numeric);
        if (length == 0 || (prerelease && numeric && length > 1 && text[0] == '0')) return NULL;
        text += length;
        if (*text != '.') return text;
        ++text;
    }
}

/* Points core at MAJOR.MINOR.PATCH and prerelease at what follows '-', or at
 * the end of the core when there is none. */
static bool parse_version(const char *text, const char **core, const char **prerelease) {
    if (!text) return false;
    if (*text == 'v') ++text;
    *core = text;
    for (int part = 0; part < 3; ++part) {
        const char *start = text;
        while (is_digit(*text)) ++text;
        if (text == start || (*start == '0' && text - start > 1)) return false;
        if (part < 2 && *text++ != '.') return false;
    }
    *prerelease = text;
    if (*text == '-') {
        *prerelease = ++text;
        text = skip_identifiers(text, true);
        if (!text) return false;
    }
    if (*text == '+') {
        text = skip_identifiers(text + 1, false);
        if (!text) return false;
    }
    return *text == '\0';
}

/* Numbers without leading zeros: the longer one is larger, at any size. */
static int compare_numbers(const char *a, size_t a_length, const char *b, size_t b_length) {
    if (a_length != b_length) return a_length < b_length ? -1 : 1;
    return memcmp(a, b, a_length);
}

static int compare_prereleases(const char *a, const char *b) {
    const bool a_present = is_identifier_char(*a), b_present = is_identifier_char(*b);
    /* A release sorts after its own prereleases. */
    if (!a_present || !b_present) return (int)b_present - (int)a_present;
    while (true) {
        bool a_numeric, b_numeric;
        const size_t a_length = identifier_length(a, &a_numeric), b_length = identifier_length(b, &b_numeric);
        int order;
        if (a_numeric != b_numeric) order = a_numeric ? -1 : 1;
        else if (a_numeric) order = compare_numbers(a, a_length, b, b_length);
        else {
            order = memcmp(a, b, a_length < b_length ? a_length : b_length);
            if (order == 0) order = (a_length > b_length) - (a_length < b_length);
        }
        if (order != 0) return order;
        a += a_length;
        b += b_length;
        if (*a != '.' || *b != '.') return (int)(*a == '.') - (int)(*b == '.');
        ++a;
        ++b;
    }
}

bool firmware_version_compare(const char *a, const char *b, int *order) {
    const char *a_core, *b_core, *a_prerelease, *b_prerelease;
    if (!order || !parse_version(a, &a_core, &a_prerelease) || !parse_version(b, &b_core, &b_prerelease)) return false;
    for (int part = 0; part < 3; ++part) {
        size_t a_length = 0, b_length = 0;
        while (is_digit(a_core[a_length])) ++a_length;
        while (is_digit(b_core[b_length])) ++b_length;
        const int difference = compare_numbers(a_core, a_length, b_core, b_length);
        if (difference != 0) {
            *order = difference;
            return true;
        }
        a_core += a_length + 1;
        b_core += b_length + 1;
    }
    *order = compare_prereleases(a_prerelease, b_prerelease);
    return true;
}

bool firmware_version_allowed(const char *running, const char *candidate) {
    int order;
    return firmware_version_compare(candidate, running, &order) && order >= 0;
}
