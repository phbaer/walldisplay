/* Runs the setup page's request handlers. With a directory as its argument, it
 * also writes the pages there, to look at them in a browser. */
#include <assert.h>
#include <string.h>
#include "lwip/sockets.h"
static size_t test_strlcpy(char *dest, const char *source, size_t size) {
    const size_t length = strlen(source);
    if (size) {
        const size_t copied = length < size - 1 ? length : size - 1;
        memcpy(dest, source, copied);
        dest[copied] = 0;
    }
    return length;
}
#undef strlcpy
#define strlcpy test_strlcpy
static int test_getsockname(int socket, struct sockaddr *address, socklen_t *length);
#define getsockname test_getsockname
static const char *esp_err_to_name(int error) { (void)error; return "error"; }
#include "../src/setup_portal.c"

#define AP_ADDRESS 0x0104a8c0U /* 192.168.4.1 */
#define CODE "abcd-efgh-jk23"
#define SESSION "0123456789abcdef0123456789abcdef"

/* ---- The panel ----------------------------------------------------------- */
static app_config_t config = {.display_name = "Living Room", .mqtt_uri = "mqtts://broker:8883", .mqtt_username = "panel",
    .mqtt_password = "saved-mqtt-secret", .discovery_prefix = "homeassistant", .base_topic = "wd/living-room",
    .mqtt_ca_certificate = "", .screenshot_token = "saved-token-secret", .mqtt_require_tls = true};
static wifi_networks_t known, saved;
static char saved_mqtt_password[65], saved_wireguard[64], tested_ssid[33], tested_password[65];
static bool has_tunnel, wifi_works = true, broker_works = true, station_ready = true, uses_tunnel;
static int saves, restarts, erases, restores, broker_tests, activity;

const app_config_t *app_config_get(void) { return &config; }
const wifi_networks_t *app_config_get_networks(void) { return &known; }
bool app_config_get_wireguard(wireguard_settings_t *settings) {
    memset(settings, 0, sizeof(*settings));
    strcpy(settings->host, "vpn.example");
    return has_tunnel;
}
esp_err_t app_config_set_portal_config(const wifi_networks_t *networks, const char *name, const char *uri, const char *user,
                                       const char *password, bool tls, const char *prefix, const char *topic,
                                       const char *token, const char *ca, const char *wireguard) {
    (void)name; (void)uri; (void)user; (void)tls; (void)prefix; (void)topic; (void)ca;
    assert(strcmp(token, config.screenshot_token) == 0);
    saved = *networks;
    strcpy(saved_mqtt_password, password);
    strcpy(saved_wireguard, wireguard == NULL ? "(kept)" : wireguard[0] == '\0' ? "(removed)" : "(new)");
    ++saves;
    return ESP_OK;
}
esp_err_t app_config_reset_runtime(void) { ++erases; return ESP_OK; }
esp_err_t app_config_display_hostname(const char *name, char *hostname, size_t size) {
    (void)name;
    strlcpy(hostname, "living-room", size);
    return ESP_OK;
}
esp_err_t app_config_derive_base_topic(const char *prefix, const char *name, char *topic, size_t size) {
    snprintf(topic, size, "%s/living-room", prefix);
    return name[0] != '\0' ? ESP_OK : ESP_FAIL;
}
void wifi_manager_ap_activity(void) { ++activity; }
bool wifi_manager_ap_active(void) { return true; }
bool wifi_manager_station_ready(void) { return station_ready; }
bool wifi_manager_uses_tunnel(void) { return uses_tunnel; }
esp_err_t wifi_manager_test_station(const char *ssid, const char *password) {
    strcpy(tested_ssid, ssid);
    strcpy(tested_password, password);
    return wifi_works ? ESP_OK : ESP_FAIL;
}
void wifi_manager_restore_station(void) { ++restores; }
esp_err_t wifi_manager_test_mqtt(const char *uri, const char *user, const char *password, bool tls, const char *ca) {
    (void)uri; (void)user; (void)password; (void)tls; (void)ca;
    ++broker_tests;
    return broker_works ? ESP_OK : ESP_FAIL;
}
esp_err_t wifi_manager_scan(wifi_ap_record_t *records, uint16_t *count) {
    strcpy((char *)records[0].ssid, "Cafe \"1\"");
    strcpy((char *)records[1].ssid, "Cafe \"1\"");
    *count = 2;
    return ESP_OK;
}
bool setup_access_code_required(void) { return known.count > 0; }
const char *setup_access_code(void) { return CODE; }
setup_unlock_t setup_access_unlock(const char *typed, char session[SETUP_SESSION_LEN + 1]) {
    if (strcmp(typed, "later") == 0) return SETUP_TRY_LATER;
    if (strcmp(typed, CODE) != 0) return SETUP_WRONG_CODE;
    strcpy(session, SESSION);
    return SETUP_UNLOCKED;
}
bool setup_access_session_valid(const char *session) { return strcmp(session, SESSION) == 0; }
void esp_restart(void) { ++restarts; }
int64_t esp_timer_get_time(void) { static int64_t now; return now += 61000000; } /* Outside the rate limit. */
int xTaskCreate(void (*task)(void *), const char *name, unsigned stack, void *arg, unsigned priority, TaskHandle_t *handle) {
    (void)task; (void)name; (void)stack; (void)arg; (void)priority; (void)handle;
    return pdPASS;
}
void vTaskDelete(TaskHandle_t task) { (void)task; }
void vTaskDelay(unsigned ticks) { (void)ticks; }
esp_err_t esp_netif_get_ip_info(esp_netif_t *netif, esp_netif_ip_info_t *info) {
    (void)netif;
    info->ip.addr = AP_ADDRESS;
    return ESP_OK;
}

/* ---- One request --------------------------------------------------------- */
static const char *body, *cookie, *origin;
static uint32_t arrived_at = AP_ADDRESS;
static char response[PORTAL_PAGE_MAX], headers[512];
static int status;

static int test_getsockname(int socket, struct sockaddr *address, socklen_t *length) {
    struct sockaddr_in local = {.sin_family = AF_INET, .sin_addr.s_addr = arrived_at};
    (void)socket;
    memcpy(address, &local, sizeof(local));
    *length = sizeof(local);
    return 0;
}
static const char *header(const char *name) {
    if (strcmp(name, "Host") == 0) return "192.168.4.1";
    if (strcmp(name, "Origin") == 0) return origin;
    return strcmp(name, "Content-Type") == 0 && body != NULL ? "application/x-www-form-urlencoded" : NULL;
}
int httpd_req_to_sockfd(httpd_req_t *req) { (void)req; return 3; }
size_t httpd_req_get_hdr_value_len(httpd_req_t *req, const char *name) {
    (void)req;
    return header(name) != NULL ? strlen(header(name)) : 0;
}
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *req, const char *name, char *value, size_t size) {
    (void)req;
    if (header(name) == NULL) return ESP_ERR_NOT_FOUND;
    return strlcpy(value, header(name), size) < size ? ESP_OK : ESP_FAIL;
}
esp_err_t httpd_req_get_cookie_val(httpd_req_t *req, const char *name, char *value, size_t *size) {
    (void)req;
    assert(strcmp(name, "wd_session") == 0);
    if (cookie == NULL) return ESP_ERR_NOT_FOUND;
    return strlcpy(value, cookie, *size) < *size ? ESP_OK : ESP_FAIL;
}
int httpd_req_recv(httpd_req_t *req, char *buffer, size_t size) {
    /* Bodies arrive in pieces. */
    static size_t sent;
    size_t part = req->content_len - sent < 100 ? req->content_len - sent : 100;
    if (part > size) part = size;
    memcpy(buffer, body + sent, part);
    sent = sent + part == req->content_len ? 0 : sent + part;
    return (int)part;
}
esp_err_t httpd_query_key_value(const char *query, const char *key, char *value, size_t size) {
    const size_t key_length = strlen(key);
    for (; query != NULL; query = strchr(query, '&') ? strchr(query, '&') + 1 : NULL) {
        if (strncmp(query, key, key_length) != 0 || query[key_length] != '=') continue;
        const size_t length = strcspn(query + key_length + 1, "&");
        if (length >= size) return ESP_FAIL;
        memcpy(value, query + key_length + 1, length);
        value[length] = '\0';
        return ESP_OK;
    }
    return ESP_ERR_NOT_FOUND;
}
esp_err_t httpd_resp_set_status(httpd_req_t *req, const char *text) { (void)req; status = atoi(text); return ESP_OK; }
esp_err_t httpd_resp_set_type(httpd_req_t *req, const char *type) { (void)req; (void)type; return ESP_OK; }
esp_err_t httpd_resp_set_hdr(httpd_req_t *req, const char *name, const char *value) {
    (void)req;
    strcat(strcat(strcat(strcat(headers, name), ": "), value), "\n");
    return ESP_OK;
}
esp_err_t httpd_resp_send(httpd_req_t *req, const char *text, ssize_t length) {
    (void)req;
    if (text != NULL) assert(length == HTTPD_RESP_USE_STRLEN || (size_t)length == strlen(text));
    strlcpy(response, text != NULL ? text : "", sizeof(response));
    return ESP_OK;
}
esp_err_t httpd_resp_send_err(httpd_req_t *req, httpd_err_code_t code, const char *message) {
    status = code;
    return httpd_resp_send(req, message, HTTPD_RESP_USE_STRLEN);
}
esp_err_t httpd_resp_sendstr_chunk(httpd_req_t *req, const char *text) {
    (void)req;
    if (text != NULL) strcat(response, text);
    return ESP_OK;
}
esp_err_t httpd_start(httpd_handle_t *server, const httpd_config_t *settings) { (void)settings; *server = &known; return ESP_OK; }
esp_err_t httpd_stop(httpd_handle_t server) { (void)server; return ESP_OK; }
esp_err_t httpd_register_uri_handler(httpd_handle_t server, const httpd_uri_t *uri) { (void)server; (void)uri; return ESP_OK; }

static int request(esp_err_t (*handler)(httpd_req_t *), const char *form) {
    httpd_req_t req = {.content_len = form != NULL ? strlen(form) : 0};
    body = form;
    response[0] = headers[0] = '\0';
    status = 200;
    (void)handler(&req);
    return status;
}
static bool shown(const char *text) { return strstr(response, text) != NULL; }
static void dump(const char *directory, const char *name) {
    char path[256];
    if (directory == NULL) return;
    snprintf(path, sizeof(path), "%s/%s.html", directory, name);
    FILE *file = fopen(path, "w");
    assert(file != NULL && fputs(response, file) >= 0 && fclose(file) == 0);
}
static wifi_network_t network(const char *ssid, const char *password, bool tunnel) {
    wifi_network_t result = {.uses_tunnel = tunnel, .tested = true};
    strcpy(result.ssid, ssid);
    strcpy(result.password, password);
    return result;
}

#define PANEL "&name=Living+Room&mqtt_uri=mqtts%3A%2F%2Fbroker%3A8883&mqtt_user=panel&mqtt_password=&base_topic=wd&mqtt_tls=ON"
#define KNOWN "known0=Home+%26+Garden&known1=Away&tunnel1=ON"

static void test_first_setup(const char *directory) {
    known.count = 0;
    assert(request(portal_get, NULL) == 200 && shown(CODE) && shown("Network name"));
    dump(directory, "first");
    assert(request(portal_post, "ssid=&password=" PANEL) == 400 && shown("at least one Wi-Fi network"));
    assert(request(portal_post, "ssid=Home&password=1234567" PANEL) == 400 && shown("at least 8 characters"));
    assert(request(portal_post, "ssid=Home&password=12345678&tunnel=ON" PANEL) == 200 && shown(CODE));
    assert(saves == 1 && restarts == 1 && saved.count == 1 && saved.items[0].tested && saved.items[0].uses_tunnel);
}

static void test_locked(const char *directory) {
    static esp_err_t (*const handlers[])(httpd_req_t *) = {portal_scan, portal_status, portal_post};
    const char *const wrong[] = {NULL, "", "0123456789abcdef0123456789abcdee"};
    for (size_t i = 0; i < 3; ++i) {
        cookie = wrong[i];
        for (size_t j = 0; j < 3; ++j) assert(request(handlers[j], KNOWN "&ssid=" PANEL) == 401);
        assert(request(portal_get, NULL) == 200 && shown("Setup code"));
        const char *const secrets[] = {CODE, "Garden", "Away", "broker", "Living Room", "secret", "vpn.example"};
        for (size_t j = 0; j < sizeof(secrets) / sizeof(secrets[0]); ++j) assert(!shown(secrets[j]));
    }
    dump(directory, "locked");
    assert(saves == 1 && activity > 0);
    activity = 0;
    assert(request(portal_unlock, "code=nope") == 200 && shown("not right") && headers[0] != '\0' && !strstr(headers, "wd_session"));
    assert(request(portal_unlock, "code=later") == 200 && shown("Wait a minute"));
    assert(activity == 0);
    origin = "http://evil.example";
    assert(request(portal_unlock, "code=" CODE) == 403 && request(portal_reset, NULL) == 403 && erases == 0);
    origin = "http://192.168.4.1";
    assert(request(portal_unlock, "code=" CODE) == 303 && strstr(headers, "wd_session=" SESSION "; Path=/; HttpOnly"));
    /* The home network cannot use the page, not even with a session. */
    cookie = SESSION;
    arrived_at = 0x0a00000a;
    assert(request(portal_get, NULL) == 403 && request(portal_unlock, "code=" CODE) == 403 && request(portal_reset, NULL) == 403);
    arrived_at = AP_ADDRESS;
}

static void test_known_networks(const char *directory) {
    assert(request(portal_get, NULL) == 200 && shown("Home &amp; Garden") && shown("Add or change a network"));
    assert(shown("name=tunnel0 value=ON>") && shown("name=tunnel1 value=ON checked>") && !shown(CODE) && !shown("secret"));
    dump(directory, "configured");
    assert(request(portal_scan, NULL) == 200);
    assert(strcmp(response, "[{\"ssid\":\"Cafe \\\"1\\\"\",\"rssi\":0,\"security\":\"Open\"}]") == 0);

    /* Nothing changes when a page from before another change is sent. */
    saves = 0;
    assert(request(portal_post, "known0=Other&known1=Away&ssid=" PANEL) == 400 && shown("reload the page"));
    assert(request(portal_post, "known0=Home+%26+Garden&ssid=" PANEL) == 400 && saves == 0);

    /* Only check boxes: the network in use and its broker are tested. */
    broker_tests = 0;
    tested_ssid[0] = '\0';
    assert(request(portal_post, "known0=Home+%26+Garden&tunnel0=ON&known1=Away&remove1=ON&ssid=" PANEL) == 200);
    assert(saves == 1 && saved.count == 1 && saved.items[0].uses_tunnel && broker_tests == 1 && tested_ssid[0] == '\0');
    assert(!strcmp(saved.items[0].password, "home-wifi-secret") && !strcmp(saved_mqtt_password, "saved-mqtt-secret"));

    /* Adding one keeps the broker's password. */
    assert(request(portal_post, KNOWN "&ssid=Hotel&password=guest+wifi" PANEL) == 200 && saves == 2 && saved.count == 3);
    assert(!strcmp(tested_password, "guest wifi") && !saved.items[2].uses_tunnel && saved.items[2].tested);
    assert(!strcmp(saved_mqtt_password, "saved-mqtt-secret"));

    /* A known network keeps its password when the field is blank. */
    assert(request(portal_post, KNOWN "&ssid=Away&password=" PANEL) == 200 && !strcmp(tested_password, "away-wifi-secret"));
    assert(saves == 3 && saved.count == 2);

    /* Out of range: only saved on request, and marked as not tested. */
    wifi_works = station_ready = false;
    assert(request(portal_post, KNOWN "&ssid=Hotel&password=guest+wifi" PANEL) == 400 && shown("nothing was saved"));
    assert(request(portal_post, KNOWN "&ssid=" PANEL) == 400 && shown("No known network is in range") && saves == 3);
    assert(request(portal_post, KNOWN "&ssid=Hotel&password=guest+wifi&untested=ON" PANEL) == 200);
    assert(saves == 4 && !saved.items[2].tested && saved.items[0].tested);
    /* "Test connections" never saves, whatever else is ticked. */
    wifi_works = station_ready = true;
    restores = 0;
    assert(request(portal_post, KNOWN "&ssid=Hotel&password=guest+wifi&untested=ON&action=test" PANEL) == 200);
    assert(saves == 4 && restores == 1 && shown("nothing was saved"));
    known.items[2] = network("3", "", false);
    known.items[3] = network("4", "", false);
    known.items[4] = network("5", "", false);
    known.count = 5;
    assert(request(portal_post, KNOWN "&known2=3&known3=4&known4=5&ssid=6&password=" PANEL) == 400 && shown("remove one first"));
    assert(request(portal_post, KNOWN "&known2=3&known3=4&known4=5&remove4=ON&ssid=6&password=" PANEL) == 200 && saved.count == 5);
    known.count = 2;
}

static void test_broker_and_tunnel(void) {
    /* The saved password never goes to another broker or user. */
    saves = 0;
    assert(request(portal_post, KNOWN "&ssid=&name=x&mqtt_uri=mqtts%3A%2F%2Fevil&mqtt_user=panel&mqtt_password=&base_topic=wd&mqtt_tls=ON") == 400);
    assert(shown("Enter the MQTT password again"));
    assert(request(portal_post, KNOWN "&ssid=&untested=ON&name=x&mqtt_uri=mqtts%3A%2F%2Fbroker%3A8883&mqtt_user=panel&mqtt_password=&base_topic=wd") == 400);
    assert(saves == 0);
    broker_works = false;
    assert(request(portal_post, KNOWN "&ssid=" PANEL) == 400 && shown("MQTT connection failed") && saves == 0);
    /* Behind a tunnel the broker is out of reach until the restart, but only
     * on a network that uses the tunnel. */
    has_tunnel = true;
    assert(request(portal_post, KNOWN "&ssid=Away&password=&tunnel=ON" PANEL) == 200 && saves == 1 && !strcmp(saved_wireguard, "(kept)"));
    assert(request(portal_post, KNOWN "&ssid=Away&password=" PANEL) == 400 && saves == 1);
    uses_tunnel = true;
    assert(request(portal_post, KNOWN "&ssid=" PANEL) == 200 && saves == 2);
    assert(request(portal_post, KNOWN "&ssid=&wireguard_remove=ON" PANEL) == 400 && saves == 2);
    broker_works = true;
    assert(request(portal_post, KNOWN "&ssid=&wireguard_remove=ON" PANEL) == 200 && !strcmp(saved_wireguard, "(removed)"));
    assert(request(portal_post, KNOWN "&ssid=&wireguard=%5BInterface%5D" PANEL) == 400 && saves == 3);
}

/* The longest possible values still fit on the page. */
static void test_longest_page(void) {
    static char certificate[APP_MQTT_CA_MAX_LEN + 1];
    memset(certificate, '"', sizeof(certificate) - 1);
    memset(config.display_name, '"', sizeof(config.display_name) - 1);
    memset(config.mqtt_uri, '"', sizeof(config.mqtt_uri) - 1);
    config.mqtt_ca_certificate = certificate;
    known.count = 5;
    for (int i = 0; i < 5; ++i) {
        memset(known.items[i].ssid, '"', WIFI_NETWORK_SSID_LEN);
        known.items[i].tested = false;
    }
    assert(request(portal_get, NULL) == 200 && shown("name=remove4") && shown("</html>"));
}

int main(int argc, char **argv) {
    const char *directory = argc > 1 ? argv[1] : NULL;
    assert(setup_portal_start((esp_netif_t *)&known) == ESP_OK);
    test_first_setup(directory);
    known.items[0] = network("Home & Garden", "home-wifi-secret", false);
    known.items[1] = network("Away", "away-wifi-secret", true);
    known.count = 2;
    test_locked(directory);
    test_known_networks(directory);
    test_broker_and_tunnel();
    test_longest_page();
    assert(request(portal_reset, NULL) == 200 && erases == 1);
    cookie = NULL; /* An owner without the code can still start over. */
    assert(request(portal_reset, NULL) == 200 && erases == 2);
    return 0;
}
