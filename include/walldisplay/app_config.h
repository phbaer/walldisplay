#pragma once

#include "esp_err.h"
#include "page_manager.h"
#include "wifi_networks.h"
#include "wireguard_config.h"

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define APP_DEVICE_ID "guition-4848s040"
#define APP_DEVICE_NAME "Guition Wall Panel"
#define APP_DEVICE_MODEL "ESP32-4848S040"
#define APP_MANUFACTURER "Guition"
/* Generated from pyproject.toml by tools/sync_project_version.py.
 * Tagged release builds may override this at compile time with their exact
 * release tag, while the checked-in development version remains canonical. */
#ifndef APP_FW_VERSION
#define APP_FW_VERSION "1.4.0"
#endif
#ifndef APP_BUILD_ID
#define APP_BUILD_ID "unknown"
#endif
/* Increment whenever MQTT topics, payloads, or semantics change. */
#define APP_CONTRACT_VERSION "14"

#define APP_WIFI_MAX_SSID_LEN WIFI_NETWORK_SSID_LEN
#define APP_WIFI_MAX_PASSWORD_LEN WIFI_NETWORK_PASSWORD_LEN
#define APP_MQTT_URI_MAX_LEN 128
#define APP_MQTT_USERNAME_MAX_LEN 64
#define APP_MQTT_PASSWORD_MAX_LEN 64
#define APP_TOPIC_MAX_LEN 128
#define APP_DISPLAY_NAME_MAX_LEN 64
#define APP_SCREENSHOT_TOKEN_MAX_LEN 64
#define APP_MQTT_CA_MAX_LEN 3072

typedef enum {
    APP_DEFAULT_PAGE_WEATHER,
    APP_DEFAULT_PAGE_MEDIA,
    APP_DEFAULT_PAGE_BUTTONS,
    APP_DEFAULT_PAGE_ABOUT,
} app_default_page_t;

typedef struct {
    char wifi_ssid[APP_WIFI_MAX_SSID_LEN + 1];
    char wifi_password[APP_WIFI_MAX_PASSWORD_LEN + 1];
    char mqtt_uri[APP_MQTT_URI_MAX_LEN + 1];
    char mqtt_username[APP_MQTT_USERNAME_MAX_LEN + 1];
    char mqtt_password[APP_MQTT_PASSWORD_MAX_LEN + 1];
    char discovery_prefix[APP_TOPIC_MAX_LEN + 1];
    char base_topic[APP_TOPIC_MAX_LEN + 1];
    char display_name[APP_DISPLAY_NAME_MAX_LEN + 1];
    bool enable_discovery;
    bool mqtt_require_tls;
    const char *mqtt_ca_certificate;
    const char *screenshot_token;
    app_default_page_t default_page;
    panel_layout_t layout;
} app_config_t;

esp_err_t app_config_init(void);
/** Return the current configuration as an immutable snapshot. Safe on any
 * task; do not keep the pointer beyond the current call, because a later
 * update publishes a new snapshot and eventually reuses this one. */
const app_config_t *app_config_get(void);
esp_err_t app_config_set_base_topic(const char *base_topic);
esp_err_t app_config_set_default_page(const char *page_name);
const char *app_config_default_page_name(app_default_page_t page);

esp_err_t app_config_set_pages(const char *json);
/** Store a human-readable label; the Wi-Fi hostname is derived separately. */
esp_err_t app_config_set_display_name(const char *display_name);
/**
 * Atomically persist the complete browser provisioning candidate.  Empty MQTT
 * values are accepted so Wi-Fi can be configured before MQTT is available.
 * networks needs at least one entry. The panel must restart afterwards.
 * wireguard is the text of a WireGuard file, "" to remove the stored one, or
 * NULL to keep it.
 */
esp_err_t app_config_set_portal_config(const wifi_networks_t *networks,
                                       const char *display_name, const char *mqtt_uri,
                                       const char *mqtt_username, const char *mqtt_password,
                                       bool require_tls, const char *discovery_prefix,
                                       const char *base_topic, const char *screenshot_token,
                                       const char *mqtt_ca_certificate, const char *wireguard);
/** Return the known Wi-Fi networks. They change only in a portal save or a
 * factory reset, both of which restart the panel. */
const wifi_networks_t *app_config_get_networks(void);
/** Read or store the code that protects the setup page of a configured panel. */
esp_err_t app_config_get_setup_code(char *code, size_t size);
esp_err_t app_config_set_setup_code(const char *code);
/** Read the stored tunnel settings. They hold secrets, so they are not part of
 * the snapshot. Returns false when no tunnel is configured. */
bool app_config_get_wireguard(wireguard_settings_t *settings);
/** Persist an optional alphanumeric token used by the local screenshot server. */
esp_err_t app_config_set_screenshot_token(const char *token);
/** Erase both settings partitions, so that no secret stays readable in flash.
 * The panel must restart afterwards; it then starts the setup AP. */
esp_err_t app_config_reset_runtime(void);
/** Return the deterministic single-label hostname for a display label. */
esp_err_t app_config_display_hostname(const char *display_name, char *hostname, size_t hostname_size);
/** Build the MQTT base topic as <prefix>/<generated-hostname>. */
esp_err_t app_config_derive_base_topic(const char *prefix, const char *display_name,
                                       char *base_topic, size_t base_topic_size);
