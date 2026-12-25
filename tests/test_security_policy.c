#include "walldisplay/security_policy.h"
#include <assert.h>
#include <stddef.h>
#include <string.h>
int main(void) {
    assert(json_depth_safe("{\"label\":\"[[[[[[[[[[[[[[[[[[[[[\"}"));
    assert(!json_depth_safe("[[[[[[[[[[[[[[[[["));
    assert(!screenshot_authorized("", "Bearer "));
    assert(!screenshot_authorized("secret", 0));
    assert(!screenshot_authorized("secret", "Basic secret"));
    assert(!screenshot_authorized("secret", "Bearer secreu"));
    assert(!screenshot_authorized("secret", "Bearer secret_extra"));
    assert(screenshot_authorized("secret", "Bearer secret"));
    assert(mqtt_replayed_command("panel/a", "panel/a/cmd/update", true));
    assert(!mqtt_replayed_command("panel/a", "panel/a/cmd/update", false));
    assert(!mqtt_replayed_command("panel/a", "panel/a/set/pages", true));
    assert(!mqtt_replayed_command("panel/a", "panel/abc/cmd/update", true));
    assert(!mqtt_replayed_command("panel/a", "panel", true));
    /* Update manifests: the bare scheme and partial URLs must be refused. */
    assert(update_manifest_url_valid("https://git.example.org/releases/download/v1.3.0/walldisplay-v1.3.0.json"));
    assert(update_manifest_url_valid("https://192.168.1.10:8443/manifest.json"));
    assert(update_manifest_url_valid("https://[fd12::10]/manifest.json"));
    assert(!update_manifest_url_valid("https://"));
    assert(!update_manifest_url_valid("https:///manifest.json"));
    assert(!update_manifest_url_valid("https://git.example.org"));
    assert(!update_manifest_url_valid("https://git.example.org/"));
    assert(!update_manifest_url_valid("http://git.example.org/manifest.json"));
    assert(!update_manifest_url_valid("ftp://git.example.org/manifest.json"));
    assert(!update_manifest_url_valid("https://git example.org/manifest.json"));
    assert(!update_manifest_url_valid("https://git.example.org/manifest.json\n"));
    assert(!update_manifest_url_valid("https://git.example.org/a\x7f"));
    assert(!update_manifest_url_valid("https://user@git.example.org/manifest.json"));
    assert(!update_manifest_url_valid(NULL));
    /* Every version sorts before all later ones in this list. */
    static const char *const ordered[] = {
        "0.9.9", "1.0.0-1", "1.0.0-alpha", "v1.0.0-alpha.1", "1.0.0-alpha.beta", "1.0.0-beta", "1.0.0-beta.2",
        "1.0.0-beta.11", "1.0.0-rc.1", "1.0.0", "1.4.0-pr.45.6000.1", "v1.4.0-rc.4", "1.4.0-rc.4.1", "1.4.0-rc.16",
        "v1.4.0", "1.10.0", "10.0.0", "99999999999999999999.0.0",
    };
    const size_t count = sizeof(ordered) / sizeof(ordered[0]);
    for (size_t i = 0; i < count; ++i) {
        for (size_t j = 0; j < count; ++j) {
            int order = 99;
            assert(firmware_version_compare(ordered[i], ordered[j], &order));
            assert((order > 0) - (order < 0) == (i > j) - (i < j));
            assert(firmware_version_allowed(ordered[i], ordered[j]) == (j >= i));
        }
    }
    int order = 99;
    assert(firmware_version_compare("v1.4.0", "1.4.0+build.007", &order) && order == 0);
    assert(firmware_version_compare("1.4.0-rc.1+a", "1.4.0-rc.1", &order) && order == 0);
    static const char *const invalid[] = {
        "", "v", "1", "1.4", "1.4.0.1", "01.4.0", "1.4.0-", "1.4.0-rc..1", "1.4.0-rc.01", "1.4.0+", "1.4.0 ",
        "V1.4.0", "dev-0123456789ab", "1.4.0-rc_1", NULL,
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        order = 99;
        assert(!firmware_version_compare(invalid[i], "1.4.0", &order) && order == 99);
        assert(!firmware_version_allowed("1.4.0", invalid[i]));
        assert(!firmware_version_allowed(invalid[i], "1.4.0"));
    }
}
