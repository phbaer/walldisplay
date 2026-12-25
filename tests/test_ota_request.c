#include "walldisplay/ota_request.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define URL "https://git.example.org/m.json"

int main(void) {
    ota_request_t request;
    assert(!ota_request_parse(URL, &request) && !strcmp(request.manifest_url, URL) && !request.allow_downgrade);
    assert(!ota_request_parse("{\"url\":\"" URL "\"}", &request) && !request.allow_downgrade);
    assert(!ota_request_parse("{\"url\":\"" URL "\",\"allow_downgrade\":false}", &request) && !request.allow_downgrade);
    assert(!ota_request_parse("{\"url\":\"" URL "\",\"allow_downgrade\":true}", &request));
    assert(request.allow_downgrade && !strcmp(request.manifest_url, URL));
    /* An earlier override must not carry over. */
    assert(!ota_request_parse(URL, &request) && !request.allow_downgrade);

    static const char *const invalid[] = {
        NULL, "", "{", "{}", "[]", "https://", "{\"allow_downgrade\":true}", "{\"url\":\"https://\"}",
        "{\"url\":\"http://git.example.org/m.json\"}", "{\"url\":1}",
        "{\"url\":\"https://\",\"allow_downgrade\":1}",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        const char *error = ota_request_parse(invalid[i], &request);
        assert(error && strstr(error, "manifest URL") && !request.allow_downgrade);
    }
    static const char *const bad_override[] = {"\"true\"", "1", "null", "{}"};
    for (size_t i = 0; i < sizeof(bad_override) / sizeof(bad_override[0]); ++i) {
        char payload[128];
        snprintf(payload, sizeof(payload), "{\"url\":\"" URL "\",\"allow_downgrade\":%s}", bad_override[i]);
        const char *error = ota_request_parse(payload, &request);
        assert(error && strstr(error, "allow_downgrade") && !request.allow_downgrade);
    }
    char url[OTA_URL_MAX_LEN + 1];
    memset(url, 'a', sizeof(url));
    memcpy(url, "https://h/", 10);
    url[OTA_URL_MAX_LEN] = '\0';
    assert(ota_request_parse(url, &request));
    url[OTA_URL_MAX_LEN - 1] = '\0';
    assert(!ota_request_parse(url, &request));
    puts("OTA request tests passed");
}
