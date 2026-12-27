#include <assert.h>
#include <string.h>
static size_t test_strlcpy(char *dest, const char *source, size_t size) {
    size_t length = strlen(source);
    if (size) {
        size_t copied = length < size - 1 ? length : size - 1;
        memcpy(dest, source, copied);
        dest[copied] = 0;
    }
    return length;
}
#define strlcpy test_strlcpy
#include "nvs.h"
esp_err_t nvs_set_u8(nvs_handle_t h, const char *key, uint8_t value);
esp_err_t nvs_erase_all(nvs_handle_t h);
esp_err_t nvs_erase_key(nvs_handle_t h, const char *key);
#include "../src/app_config.c"
static char saved[PANEL_LAYOUT_JSON_SIZE], pending[PANEL_LAYOUT_JSON_SIZE];
static int writes;
static bool portal_save;
static bool fail_commit;
static char tunnel[WIREGUARD_TEXT_MAX_LEN + 1];
static char stored_ssid[33], stored_password[65], erased[64];
static unsigned char stored_blob[sizeof(stored_networks_t)];
static size_t stored_blob_size;
esp_err_t nvs_flash_init_partition(const char *name) { return strcmp(name, "nvs") ? ESP_ERR_NOT_FOUND : ESP_OK; }
esp_err_t nvs_flash_deinit_partition(const char *name) { (void)name; return ESP_OK; }
esp_err_t nvs_flash_erase_partition(const char *name) {
    strcat(strcat(erased, name), " ");
    if (!strcmp(name, "nvs")) { stored_ssid[0] = stored_password[0] = tunnel[0] = 0; stored_blob_size = 0; }
    return strcmp(name, "nvs") ? ESP_ERR_NOT_FOUND : ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t h, const char *key, void *out, size_t *size) {
    (void)h; assert(!strcmp(key, "networks"));
    if (!stored_blob_size) return ESP_ERR_NVS_NOT_FOUND;
    assert(*size >= stored_blob_size); memcpy(out, stored_blob, stored_blob_size); *size = stored_blob_size; return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char *key, const void *value, size_t size) {
    (void)h; assert(!strcmp(key, "networks") && size <= sizeof(stored_blob));
    memcpy(stored_blob, value, size); stored_blob_size = size; return ESP_OK;
}
esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *handle) { (void)name; (void)mode; *handle=1; return ESP_OK; }
esp_err_t nvs_open_from_partition(const char *p, const char *n, int m, nvs_handle_t *h) { (void)p; (void)n; (void)m; (void)h; return ESP_ERR_NVS_NOT_FOUND; }
esp_err_t nvs_get_str(nvs_handle_t h, const char *key, char *out, size_t *size) {
    (void)h;
    if (!strcmp(key,"wireguard") && tunnel[0]) { assert(*size > strlen(tunnel)); strcpy(out,tunnel); return ESP_OK; }
    if (!strcmp(key,"wifi_ssid") && stored_ssid[0]) { strcpy(out,stored_ssid); return ESP_OK; }
    if (!strcmp(key,"wifi_pass") && stored_ssid[0]) { strcpy(out,stored_password); return ESP_OK; }
    if (strcmp(key,"pages") || !saved[0]) return ESP_ERR_NVS_NOT_FOUND;
    assert(*size > strlen(saved)); strcpy(out,saved); return ESP_OK;
}
esp_err_t nvs_get_u8(nvs_handle_t h, const char *key, uint8_t *value) { (void)h; (void)key; (void)value; return ESP_ERR_NVS_NOT_FOUND; }
esp_err_t nvs_set_str(nvs_handle_t h, const char *key, const char *value) {
    (void)h;
    if (!strcmp(key,"wireguard")) { strcpy(tunnel,value); return ESP_OK; }
    if (!strcmp(key,"wifi_ssid")) strcpy(stored_ssid,value);
    if (!strcmp(key,"wifi_pass")) strcpy(stored_password,value);
    if (portal_save) return ESP_OK;
    assert(!strcmp(key,"pages")); strcpy(pending,value); ++writes; return ESP_OK;
}
esp_err_t nvs_set_u8(nvs_handle_t h, const char *key, uint8_t value) { (void)h; (void)key; (void)value; return ESP_OK; }
esp_err_t nvs_erase_all(nvs_handle_t h) { (void)h; pending[0] = 0; return ESP_OK; }
esp_err_t nvs_erase_key(nvs_handle_t h, const char *key) { (void)h; if (!strcmp(key,"wireguard")) tunnel[0]=0; return ESP_ERR_NVS_NOT_FOUND; }
esp_err_t nvs_commit(nvs_handle_t h) { (void)h; if (fail_commit) return ESP_FAIL; strcpy(saved,pending); return ESP_OK; }
void nvs_close(nvs_handle_t h) { (void)h; pending[0]=0; }
static wifi_networks_t networks = {.count = 1, .items = {{.ssid = "wifi", .password = "password", .uses_tunnel = true}}};
static esp_err_t save(const char *wireguard) {
    return app_config_set_portal_config(&networks, "Panel", "", "", "", false, "homeassistant",
                                        "walldisplay/panel", "", "", wireguard);
}
static void test_tunnel_settings(void) {
    const char *file = "[Interface]\nPrivateKey=AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=\nAddress=10.0.0.2/32\n"
        "[Peer]\nPublicKey=BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBA=\nAllowedIPs=0.0.0.0/0\nEndpoint=vpn.example:51820\n";
    wireguard_settings_t settings;
    portal_save = true;
    assert(!app_config_get_wireguard(&settings));
    assert(save(file) == ESP_OK && app_config_get_wireguard(&settings) && !strcmp(settings.host, "vpn.example"));
    assert(save("[Interface]\n") == ESP_ERR_INVALID_ARG && app_config_get_wireguard(&settings));
    assert(save(NULL) == ESP_OK && app_config_get_wireguard(&settings));
    assert(save("") == ESP_OK && !app_config_get_wireguard(&settings));
}
static void restart(void) { s_initialized = false; assert(app_config_init() == ESP_OK); }
static void test_known_networks(void) {
    const wifi_networks_t *known = app_config_get_networks();
    /* A panel from before the list has only the single network. */
    stored_blob_size = 0;
    restart();
    assert(known->count == 1 && !strcmp(known->items[0].ssid, "wifi") && known->items[0].uses_tunnel);
    networks.count = 2;
    strcpy(networks.items[1].ssid, "away");
    networks.items[0].uses_tunnel = false;
    assert(save(NULL) == ESP_OK && !strcmp(stored_ssid, "wifi"));
    restart();
    assert(known->count == 2 && !known->items[0].uses_tunnel && !strcmp(known->items[1].ssid, "away"));
    /* A network that an older firmware stored meanwhile is not lost. */
    strcpy(stored_ssid, "older");
    restart();
    assert(known->count == 3 && !strcmp(known->items[2].ssid, "older"));
    strcpy(stored_ssid, "wifi");
    strcpy(stored_password, "new password");
    restart();
    assert(known->count == 2 && !strcmp(known->items[0].password, "new password") && !known->items[0].uses_tunnel);
    stored_blob[0] = 99;
    restart();
    assert(known->count == 1);
    networks.count = 0;
    assert(save(NULL) == ESP_ERR_INVALID_ARG);
    /* The template of the build configuration is no network. */
    strcpy(stored_ssid, "YOUR_WIFI_SSID");
    restart();
    assert(known->count == 0);
}
static void test_factory_reset(void) {
    networks.count = 1;
    assert(save(NULL) == ESP_OK && app_config_get_networks()->count == 1);
    assert(app_config_reset_runtime() == ESP_OK && !strcmp(erased, "appcfg nvs "));
    assert(!stored_ssid[0] && !stored_blob_size && app_config_get_networks()->count == 0);
    /* Only what was built into the firmware returns. */
    restart();
    assert(app_config_get_networks()->count == 1 && !strcmp(app_config_get_networks()->items[0].ssid, "test"));
}
/* Brokers disconnect a client that publishes to a topic with a wildcard. */
static void test_wildcards(void) {
    const char *const topics[][2] = {{"home+assistant", "panel/x"}, {"homeassistant/#", "panel/x"}, {"homeassistant", "panel/+"}};
    for (int i = 0; i < 3; ++i)
        assert(app_config_set_portal_config(&networks, "Panel", "mqtt://broker", "", "", false, topics[i][0], topics[i][1],
                                            "", "", NULL) == ESP_ERR_INVALID_ARG);
}
int main(void) {
    const char *buttons="{\"pages\":[\"buttons\"],\"default_page\":\"buttons\"}";
    assert(app_config_init()==ESP_OK);
    assert(app_config_set_pages(buttons)==ESP_OK && writes==1);
    assert(app_config_set_pages(buttons)==ESP_OK && writes==1);
    s_initialized=false; /* simulate restart with persistent NVS backend */
    assert(app_config_init()==ESP_OK);
    assert(app_config_get()->layout.count==1 && app_config_get()->default_page==APP_DEFAULT_PAGE_BUTTONS);
    fail_commit=true;
    assert(app_config_set_pages(APPCFG_DEFAULT_LAYOUT_JSON)==ESP_FAIL);
    assert(app_config_get()->default_page==APP_DEFAULT_PAGE_BUTTONS);
    s_initialized=false;
    assert(app_config_init()==ESP_OK && app_config_get()->default_page==APP_DEFAULT_PAGE_BUTTONS);
    assert(app_config_set_pages("invalid")==ESP_ERR_INVALID_ARG);
    fail_commit=false;
    test_tunnel_settings();
    test_known_networks();
    test_factory_reset();
    test_wildcards();
}
