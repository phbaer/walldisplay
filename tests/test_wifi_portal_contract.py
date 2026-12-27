"""Static contract checks for the isolated Wi-Fi setup portal."""
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "src/setup_portal.c").read_text()
WIFI = (ROOT / "src/wifi_manager.c").read_text()
APP = (ROOT / "src/app_main.c").read_text()
HANDLERS = ("portal_get", "portal_scan", "portal_status", "portal_redirect", "portal_post", "portal_reset",
            "portal_unlock")


def _function(signature: str, source: str = SOURCE) -> str:
    """Return one top-level function, from its signature to its closing brace."""
    start = source.index(signature)
    return source[start:source.index("\n}\n", start) + 3]


def _handler(name: str) -> str:
    return _function(f"static esp_err_t {name}(httpd_req_t *req) {{")


class WifiPortalContractTests(unittest.TestCase):
    def test_use_of_the_page_refreshes_the_inactivity_window(self):
        for handler in HANDLERS:
            # Phones request the redirected addresses by themselves.
            self.assertEqual("portal_activity();" in _handler(handler), handler != "portal_redirect", handler)

    def test_a_configured_panel_needs_its_setup_code(self):
        for handler in ("portal_scan", "portal_status", "portal_post"):
            lines = [line.strip() for line in _handler(handler).splitlines()]
            self.assertEqual(lines[2], "if (!portal_unlocked(req)) return portal_locked(req);", handler)
        page = _handler("portal_get")
        self.assertLess(page.index('if (!portal_unlocked(req)) return portal_send_code_page(req, "");'),
                        page.index("app_config_get()"))
        self.assertIn("if (!setup_access_code_required()) return true;", _function("static bool portal_unlocked("))
        self.assertIn("HttpOnly; SameSite=Strict", _handler("portal_unlock"))
        self.assertIn("setup_access_end_session();", _function("esp_err_t wifi_manager_stop_ap(void)", WIFI))

    def test_saved_secrets_are_never_sent_to_the_page(self):
        for sender in (_handler("portal_get"), _function("static void portal_networks_html("), _handler("portal_status")):
            for secret in ("password)", "->mqtt_password", "->wifi_password", "->password", "config->screenshot_token"):
                self.assertNotIn(secret, sender)

    def test_setup_opens_by_itself_only_after_a_loss_of_power(self):
        self.assertIn("reason == ESP_RST_POWERON || reason == ESP_RST_BROWNOUT;", APP)
        self.assertIn("if (!wifi_manager_ap_active() && started_by_power() &&", APP)
        self.assertEqual(APP.count("wifi_manager_start_ap()"), 2)  # the watch and the Home Assistant switch
        self.assertEqual(APP.count("xTaskCreate(setup_watch_task"), 1)

    def test_the_setup_code_is_not_logged_or_retained(self):
        self.assertIn('publish_runtime_topic("state/config/setup_code", setup_access_code(), false)', APP)
        for source in (SOURCE, APP, (ROOT / "src/setup_access.c").read_text()):
            for line in source.splitlines():
                if "ESP_LOG" in line:
                    self.assertNotIn("s_code", line)
                    self.assertNotIn("setup_access_code", line)

    def test_all_portal_routes_are_limited_to_the_setup_ap(self):
        for handler in HANDLERS:
            first = _handler(handler).split("{", 1)[1].strip().splitlines()[0]
            self.assertEqual(first, "if (!portal_request_from_ap(req)) return portal_forbidden(req);", handler)

    def test_ap_password_is_random_and_protected_by_wpa3_where_possible(self):
        start = _function("esp_err_t wifi_manager_start_ap(void)", WIFI)
        self.assertIn("setup_access_random_code(s_ap_password);", start)
        self.assertIn("WIFI_AUTH_WPA2_WPA3_PSK", start)

    def test_idle_timeout_keeps_the_ap_of_an_unprovisioned_panel(self):
        self.assertIn("if (s_ap_active && !s_provisioning_mode) {", WIFI)

    def test_portal_never_logs_the_broker_uri(self):
        self.assertNotIn("'%s'\", mqtt_uri", SOURCE)

    def test_stored_mqtt_password_stays_with_its_broker(self):
        form = _function("static const char *portal_read_form(")
        trust = form[form.index("const bool same_broker"):]
        self.assertIn("if (same_broker) strlcpy(form->mqtt_password, current->mqtt_password", trust)
        for term in ("current->mqtt_uri", "current->mqtt_username", "current->mqtt_ca_certificate", "current->mqtt_require_tls"):
            self.assertIn(term, trust.split(";", 1)[0])

    def test_tunnel_keys_are_never_sent_back(self):
        page = _handler("portal_get")
        for secret in ("private_key", "preshared_key"):
            self.assertNotIn(secret, SOURCE)
        self.assertIn("None is set up.", page)

    def test_blank_passwords_keep_the_saved_ones(self):
        """Browsers submit an untouched password field as an empty value."""
        self.assertIn("if (form->password[0] == '\\0' && index >= 0)",
                      _function("static const char *portal_read_networks("))

    def test_full_length_credentials_reach_the_driver(self):
        self.assertNotIn("sta.ssid) - 1", WIFI)
        self.assertNotIn("sta.password) - 1", WIFI)

    def test_setup_dns_listens_only_on_the_ap(self):
        self.assertNotIn("INADDR_ANY", SOURCE)

    def test_only_the_portal_itself_may_change_settings(self):
        for handler in ("portal_post", "portal_reset", "portal_unlock"):
            self.assertIn("if (!portal_origin_allowed(req)) return portal_foreign_origin(req);", _handler(handler))
        defines = "".join(line + "\n" for line in SOURCE.splitlines() if line.startswith("#define PORTAL_"))
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <string.h>
#define ESP_OK 0
typedef struct { const char *origin; } httpd_req_t;
static size_t httpd_req_get_hdr_value_len(httpd_req_t *req, const char *name) {
    assert(strcmp(name, "Origin") == 0); return req->origin ? strlen(req->origin) : 0;
}
static int httpd_req_get_hdr_value_str(httpd_req_t *req, const char *name, char *value, size_t size) {
    assert(strcmp(name, "Origin") == 0 && strlen(req->origin) < size); strcpy(value, req->origin); return ESP_OK;
}
''' + defines + _function("static bool portal_origin_allowed(") + r'''
int main(void) {
    assert(portal_origin_allowed(&(httpd_req_t){NULL}));
    assert(portal_origin_allowed(&(httpd_req_t){"http://192.168.4.1"}));
    const char *foreign[] = {"null", "http://evil.example", "https://192.168.4.1", "http://192.168.4.10",
                             "http://192.168.4.1:8080", "http://192.168.4.1.evil.example"};
    for (size_t i = 0; i < sizeof(foreign) / sizeof(foreign[0]); ++i)
        assert(!portal_origin_allowed(&(httpd_req_t){foreign[i]}));
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            code = Path(directory) / "origin.c"
            code.write_text(harness)
            executable = Path(directory) / "origin"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", str(code), "-o", str(executable)], check=True)
            subprocess.run([str(executable)], check=True)

    def test_password_escaping_and_form_fields(self):
        """Compile the portal's pure helpers and exercise them on the host."""
        helpers = "".join(_function(name) for name in (
            "static void html_escape(",
            "static int hex_digit(", "static void form_url_decode(", "static bool form_field("))
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#define ESP_OK 0
static size_t strlcpy(char *dest, const char *source, size_t size) {
    const size_t length = strlen(source);
    if (size) { const size_t n = length < size - 1 ? length : size - 1; memcpy(dest, source, n); dest[n] = 0; }
    return length;
}
/* Same contract as ESP-IDF: exact key match, raw value, error when it does not fit. */
static int httpd_query_key_value(const char *query, const char *key, char *value, size_t size) {
    const size_t key_length = strlen(key);
    while (*query) {
        const char *end = strchr(query, '&');
        const size_t length = end ? (size_t)(end - query) : strlen(query);
        if (length > key_length && query[key_length] == '=' && strncmp(query, key, key_length) == 0) {
            const size_t value_length = length - key_length - 1;
            if (value_length >= size) return 1;
            memcpy(value, query + key_length + 1, value_length); value[value_length] = 0;
            return ESP_OK;
        }
        if (!end) break;
        query = end + 1;
    }
    return 1;
}
''' + helpers + r'''
int main(void) {
    /* A heap buffer must be escaped with its real size, not sizeof(pointer). */
    const size_t size = 64;
    char *escaped = malloc(size);
    html_escape("-----BEGIN <CERTIFICATE>-----", escaped, size);
    assert(strcmp(escaped, "-----BEGIN &lt;CERTIFICATE&gt;-----") == 0);
    html_escape("\"&'", escaped, 8);
    assert(strlen(escaped) < 8);
    free(escaped);

    const char *body = "ssid=Home+Net&password=&ca_certificate=%2D%2D%2B%2F%0D%0A&name=abcdefgh&mqtt_tls=ON";
    char scratch[128], value[16];
    bool too_long = false;
    assert(form_field(body, "ssid", value, sizeof(value), scratch, sizeof(scratch), &too_long));
    assert(strcmp(value, "Home Net") == 0 && !too_long);
    /* An encoded value longer than the destination still fits once decoded. */
    assert(form_field(body, "ca_certificate", value, sizeof(value), scratch, sizeof(scratch), &too_long));
    assert(strcmp(value, "--+/\r\n") == 0 && !too_long);
    assert(form_field(body, "password", value, sizeof(value), scratch, sizeof(scratch), &too_long));
    assert(value[0] == 0 && !too_long);
    assert(!form_field(body, "mqtt_password", value, sizeof(value), scratch, sizeof(scratch), &too_long) && !too_long);
    /* A value that does not fit is reported, never silently dropped. */
    assert(form_field(body, "name", value, 8, scratch, sizeof(scratch), &too_long));
    assert(too_long && value[0] == 0);
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as directory:
            code = Path(directory) / "portal.c"
            code.write_text(harness)
            executable = Path(directory) / "portal"
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", str(code), "-o", str(executable)], check=True)
            subprocess.run([str(executable)], check=True)

    def test_status_does_not_include_stored_secrets(self):
        start = SOURCE.index("static esp_err_t portal_status")
        end = SOURCE.index("static esp_err_t portal_redirect", start)
        body = SOURCE[start:end]
        self.assertNotIn("wifi_password", body)
        self.assertNotIn("mqtt_password", body)

    def test_filling_in_the_form_counts_as_activity(self):
        # Otherwise the panel looks for its networks again and the phone loses the page.
        page = SOURCE[SOURCE.index("<script>"):]
        self.assertIn("form.addEventListener('input',()=>{if(Date.now()-used>30000)", page)
        self.assertIn("fetch('/api/status',{cache:'no-store'})", page)
        self.assertIn("portal_activity();", _function("static esp_err_t portal_status(httpd_req_t *req)"))

    def test_timeout_is_activity_based(self):
        self.assertIn("wifi_manager_ap_activity();", _function("static void portal_activity(void)"))
        self.assertIn("s_ap_last_activity_us", _function("void wifi_manager_ap_activity(void)", WIFI))
        self.assertIn("idle_us >= (int64_t)AP_IDLE_TIMEOUT_MS * 1000LL", WIFI)


if __name__ == "__main__":
    unittest.main()
