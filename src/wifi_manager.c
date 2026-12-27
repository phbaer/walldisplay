#include "walldisplay/wifi_manager.h"

#include "walldisplay/app_config.h"
#include "walldisplay/network_client.h"
#include "walldisplay/setup_access.h"
#include "walldisplay/setup_portal.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_crt_bundle.h"
#include "mqtt_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static const char *TAG = "wifi_manager";
static bool s_wifi_started;
static esp_netif_t *s_sta_netif;
static esp_netif_t *s_ap_netif;
static bool s_ap_active;
static bool s_provisioning_mode;
static SemaphoreHandle_t s_ap_mutex;
static TaskHandle_t s_ap_timeout_task;
static EventGroupHandle_t s_station_events;
#define STA_GOT_IP_BIT BIT0
#define STA_DISCONNECTED_BIT BIT1
#define STA_GOT_IP6_BIT BIT2
#define STA_READY_BITS (STA_GOT_IP_BIT | STA_GOT_IP6_BIT)
static int64_t s_ap_last_activity_us;
static _Atomic int64_t s_ap_page_used_us; /* 0 until someone opens the setup page. */

/* Connecting, scanning and testing a candidate exclude each other. The setup
 * page announces itself first, which makes the connection task give way. */
static SemaphoreHandle_t s_station_mutex;
static atomic_int s_station_claims;
static TaskHandle_t s_connect_task;
static atomic_bool s_station_busy; /* The driver connects or is connected. */
static atomic_int s_disconnect_reason;
static atomic_int s_current_network = -1;
static bool s_candidate_held;

/* Time to associate and get an address, before another network is tried. */
#define CONNECT_TIMEOUT_MS 30000
#define CONNECT_POLL_MS 250
#define RETRY_DELAY_MS 5000
/* Each search takes the setup network off its channel for a moment. */
#define RETRY_DELAY_AP_MS 30000
/* How long the setup page keeps the panel from changing networks. */
#define PAGE_IN_USE_US (120LL * 1000LL * 1000LL)
#define SCAN_RECORDS 32

#define AP_IDLE_TIMEOUT_MS (15U * 60U * 1000U)
/* The setup network's password must not be derivable from anything the panel
 * broadcasts: its SSID and BSSID expose the MAC address. It is new after every
 * boot and shown only on the display and the serial console. Changing the
 * settings of a configured panel needs the setup code as well. */
static char s_ap_password[SETUP_CODE_LEN + 1];

static void ap_timeout_task(void *arg) {
    (void)arg;
    TickType_t wait_ticks = pdMS_TO_TICKS(AP_IDLE_TIMEOUT_MS);
    for (;;) {
        if (ulTaskNotifyTake(pdTRUE, wait_ticks) != 0) {
            wait_ticks = pdMS_TO_TICKS(AP_IDLE_TIMEOUT_MS);
            continue;
        }
        /* An unprovisioned panel has no other way to be configured, so its
         * setup AP stays up. The timeout applies to an AP enabled on demand. */
        if (s_ap_active && !s_provisioning_mode) {
            const int64_t idle_us = esp_timer_get_time() - s_ap_last_activity_us;
            if (idle_us >= (int64_t)AP_IDLE_TIMEOUT_MS * 1000LL) {
                ESP_LOGI(TAG, "Setup AP idle timeout reached; stopping AP");
                (void)wifi_manager_stop_ap();
                wait_ticks = pdMS_TO_TICKS(AP_IDLE_TIMEOUT_MS);
            } else {
                const int64_t remaining_us = (int64_t)AP_IDLE_TIMEOUT_MS * 1000LL - idle_us;
                wait_ticks = pdMS_TO_TICKS((uint32_t)((remaining_us + 999LL) / 1000LL));
            }
        } else {
            wait_ticks = pdMS_TO_TICKS(AP_IDLE_TIMEOUT_MS);
        }
    }
}

void wifi_manager_ap_activity(void) {
    s_ap_last_activity_us = esp_timer_get_time();
    atomic_store(&s_ap_page_used_us, s_ap_last_activity_us);
    if (s_ap_timeout_task != NULL) {
        xTaskNotifyGive(s_ap_timeout_task);
    }
}

bool wifi_manager_ap_in_use(void) {
    const int64_t used_us = atomic_load(&s_ap_page_used_us);
    return s_ap_active && used_us != 0 && esp_timer_get_time() - used_us < PAGE_IN_USE_US;
}

/* ESP32-S3 accepts quarter-dBm units; 78 is the 19.5 dBm driver maximum.
 * The active regulatory domain and AP may still enforce a lower value. */
#define WIFI_MAX_TX_POWER_QDBM 78

static void wifi_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data) {
    (void) arg;

    if (event_base == WIFI_EVENT) {
        switch (event_id) {
            case WIFI_EVENT_STA_START:
                ESP_LOGI(TAG, "Wi-Fi station started");
                break;
            case WIFI_EVENT_STA_CONNECTED:
                ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_create_ip6_linklocal(s_sta_netif));
                break;
            case WIFI_EVENT_STA_DISCONNECTED:
                if (s_station_events) xEventGroupClearBits(s_station_events, STA_READY_BITS);
                atomic_store(&s_disconnect_reason,
                             event_data != NULL ? ((const wifi_event_sta_disconnected_t *)event_data)->reason : 0);
                ESP_LOGW(TAG, "Wi-Fi disconnected, reason %d", atomic_load(&s_disconnect_reason));
                atomic_store(&s_station_busy, false);
                if (s_station_events) xEventGroupSetBits(s_station_events, STA_DISCONNECTED_BIT);
                break;
            default:
                break;
        }
    }

    if (event_base == IP_EVENT && event_id == IP_EVENT_GOT_IP6) {
        const ip_event_got_ip6_t *event = event_data;
        if (event->esp_netif != s_sta_netif) return;
        ESP_LOGI(TAG, "Wi-Fi IPv6: " IPV6STR, IPV62STR(event->ip6_info.ip));
        const esp_ip6_addr_type_t type = esp_netif_ip6_get_addr_type(&event->ip6_info.ip);
        if (s_station_events && (type == ESP_IP6_ADDR_IS_GLOBAL || type == ESP_IP6_ADDR_IS_UNIQUE_LOCAL)) {
            xEventGroupSetBits(s_station_events, STA_GOT_IP6_BIT);
        }
    }
    if (event_base == IP_EVENT && event_id == IP_EVENT_STA_LOST_IP) {
        if (s_station_events) xEventGroupClearBits(s_station_events, STA_GOT_IP_BIT);
    }
    if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = (const ip_event_got_ip_t *) event_data;
        if (event->esp_netif != s_sta_netif) return;
        ESP_LOGI(TAG, "Wi-Fi connected with IP: " IPSTR, IP2STR(&event->ip_info.ip));
        if (s_station_events) xEventGroupSetBits(s_station_events, STA_GOT_IP_BIT);
    }
}

/* ---- Station ------------------------------------------------------------- */

static bool station_claim(TickType_t timeout) {
    atomic_fetch_add(&s_station_claims, 1);
    if (s_station_mutex != NULL && xSemaphoreTake(s_station_mutex, timeout) == pdTRUE) return true;
    atomic_fetch_sub(&s_station_claims, 1);
    return false;
}

static void station_release(void) {
    xSemaphoreGive(s_station_mutex);
    atomic_fetch_sub(&s_station_claims, 1);
    if (s_connect_task != NULL) xTaskNotifyGive(s_connect_task);
}

static void station_leave(void) {
    if (!atomic_load(&s_station_busy)) return;
    xEventGroupClearBits(s_station_events, STA_DISCONNECTED_BIT);
    if (esp_wifi_disconnect() == ESP_OK)
        (void)xEventGroupWaitBits(s_station_events, STA_DISCONNECTED_BIT, pdFALSE, pdFALSE, pdMS_TO_TICKS(1000));
    atomic_store(&s_station_busy, false);
}

/* Connect to one network and wait for an address. Call with the station mutex
 * held. With give_way, a waiting setup page ends the attempt. */
static bool station_join(const char *ssid, const char *password, bool give_way) {
    wifi_config_t config = {0};
    /* The driver's fields hold a full 32-byte SSID or 64-digit PSK without a
     * terminating NUL; the structure is zeroed for shorter values. */
    memcpy(config.sta.ssid, ssid, strnlen(ssid, sizeof(config.sta.ssid)));
    memcpy(config.sta.password, password, strnlen(password, sizeof(config.sta.password)));
    /* Open networks are valid and must not be filtered out by the default
     * threshold; with a password, a weaker network of the same name is refused. */
    config.sta.threshold.authmode = password[0] == '\0' ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    config.sta.pmf_cfg.capable = true;
    /* Of several access points with this name, take the strongest. */
    config.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    config.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    station_leave();
    if (esp_wifi_set_config(WIFI_IF_STA, &config) != ESP_OK) return false;
    /* A handshake can fail once on a good network; an absent one cannot succeed. */
    for (int attempt = 0; attempt < 2; ++attempt) {
        xEventGroupClearBits(s_station_events, STA_READY_BITS | STA_DISCONNECTED_BIT);
        atomic_store(&s_station_busy, true);
        if (esp_wifi_connect() != ESP_OK) {
            atomic_store(&s_station_busy, false);
            return false;
        }
        EventBits_t bits = 0;
        for (int waited = 0; waited < CONNECT_TIMEOUT_MS && !(bits & (STA_READY_BITS | STA_DISCONNECTED_BIT)); waited += CONNECT_POLL_MS) {
            if (give_way && atomic_load(&s_station_claims) > 0) break;
            bits = xEventGroupWaitBits(s_station_events, STA_READY_BITS | STA_DISCONNECTED_BIT, pdFALSE, pdFALSE,
                                       pdMS_TO_TICKS(CONNECT_POLL_MS));
        }
        if (!(bits & STA_DISCONNECTED_BIT)) {
            if ((bits & STA_READY_BITS) && network_station_ready()) return true;
            station_leave();
            return false;
        }
        if (atomic_load(&s_disconnect_reason) == WIFI_REASON_NO_AP_FOUND) return false;
    }
    return false;
}

static esp_err_t station_scan(wifi_ap_record_t *records, uint16_t *count) {
    const wifi_scan_config_t scan_config = {.scan_type = WIFI_SCAN_TYPE_ACTIVE, .show_hidden = false};
    const esp_err_t err = esp_wifi_scan_start(&scan_config, true);
    return err == ESP_OK ? esp_wifi_scan_get_ap_records(count, records) : err;
}

esp_err_t wifi_manager_scan(wifi_ap_record_t *records, uint16_t *count) {
    if (!station_claim(pdMS_TO_TICKS(5000))) return ESP_ERR_TIMEOUT;
    const esp_err_t err = station_scan(records, count);
    station_release();
    return err;
}

/* Order the known networks by what is in range. A single one needs no scan. */
static size_t networks_in_order(const wifi_networks_t *known, uint8_t order[WIFI_NETWORKS_MAX]) {
    int8_t signal[WIFI_NETWORKS_MAX];
    for (size_t i = 0; i < WIFI_NETWORKS_MAX; ++i) signal[i] = WIFI_NETWORK_NOT_SEEN;
    wifi_ap_record_t *records = known->count > 1 ? calloc(SCAN_RECORDS, sizeof(*records)) : NULL;
    uint16_t count = SCAN_RECORDS;
    if (records != NULL && station_scan(records, &count) == ESP_OK) {
        for (uint16_t i = 0; i < count; ++i) {
            const int index = wifi_networks_find(known, (const char *)records[i].ssid);
            if (index >= 0 && records[i].rssi > signal[index]) signal[index] = records[i].rssi;
        }
    }
    free(records);
    return wifi_networks_order(known, signal, order);
}

static bool join_known_network(size_t index) {
    const wifi_network_t *network = &app_config_get_networks()->items[index];
    if (!station_join(network->ssid, network->password, true)) return false;
    atomic_store(&s_current_network, (int)index);
    ESP_LOGI(TAG, "Joined known network %u of %u", (unsigned)index + 1, app_config_get_networks()->count);
    return true;
}

static bool join_any_known_network(void) {
    const wifi_networks_t *known = app_config_get_networks();
    const int current = atomic_load(&s_current_network);
    /* After a short outage the same network is usually back at once. */
    if (current >= 0 && join_known_network((size_t)current)) return true;
    uint8_t order[WIFI_NETWORKS_MAX];
    const size_t count = networks_in_order(known, order);
    for (size_t i = 0; i < count && atomic_load(&s_station_claims) == 0; ++i) {
        if (join_known_network(order[i])) return true;
    }
    return false;
}

static void connect_task(void *arg) {
    (void)arg;
    for (;;) {
        bool connected = false;
        /* Changing networks would move the setup network to another channel and
         * drop the phone of whoever uses the page. */
        if (!wifi_manager_ap_in_use() && atomic_load(&s_station_claims) == 0 &&
            xSemaphoreTake(s_station_mutex, portMAX_DELAY) == pdTRUE) {
            connected = atomic_load(&s_station_busy) || join_any_known_network();
            xSemaphoreGive(s_station_mutex);
        }
        if (connected) {
            (void)xEventGroupWaitBits(s_station_events, STA_DISCONNECTED_BIT, pdFALSE, pdFALSE, portMAX_DELAY);
        } else {
            (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(s_ap_active ? RETRY_DELAY_AP_MS : RETRY_DELAY_MS));
        }
    }
}

bool wifi_manager_uses_tunnel(void) {
    const int current = atomic_load(&s_current_network);
    return current >= 0 && app_config_get_networks()->items[current].uses_tunnel;
}

esp_err_t wifi_manager_start(void) {
    if (s_wifi_started) {
        ESP_LOGI(TAG, "Wi-Fi already started");
        return ESP_OK;
    }
    s_provisioning_mode = app_config_get_networks()->count == 0;

    s_sta_netif = esp_netif_create_default_wifi_sta();
    ESP_RETURN_ON_FALSE(s_sta_netif != NULL, ESP_ERR_NO_MEM, TAG, "Failed to create Wi-Fi station interface");
    ESP_RETURN_ON_ERROR(esp_netif_set_hostname(s_sta_netif, APP_DEVICE_ID), TAG, "Failed to set default hostname");

    wifi_init_config_t wifi_init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&wifi_init_cfg), TAG, "esp_wifi_init failed");
    /* The known networks are the only copy: no second one in the driver's own
     * storage, and no flash write for every attempt to connect. */
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "esp_wifi_set_storage failed");
    s_station_events = xEventGroupCreate();
    s_station_mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_station_events != NULL && s_station_mutex != NULL, ESP_ERR_NO_MEM, TAG, "station setup failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL), TAG, "wifi event register failed");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL), TAG, "ip event register failed");

    ESP_LOGI(TAG, "%s", s_provisioning_mode ? "Starting Wi-Fi provisioning AP" : "Starting Wi-Fi station");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(s_provisioning_mode ? WIFI_MODE_APSTA : WIFI_MODE_STA), TAG, "set mode failed");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "esp_wifi_start failed");

    const esp_err_t tx_power_err = esp_wifi_set_max_tx_power(WIFI_MAX_TX_POWER_QDBM);
    if (tx_power_err != ESP_OK) {
        ESP_LOGW(TAG, "Could not set maximum Wi-Fi transmit power: %s", esp_err_to_name(tx_power_err));
    } else {
        int8_t tx_power_qdbm = 0;
        if (esp_wifi_get_max_tx_power(&tx_power_qdbm) == ESP_OK) {
            ESP_LOGI(TAG, "Wi-Fi maximum transmit power: %.2f dBm", tx_power_qdbm / 4.0f);
        }
    }

    s_wifi_started = true;
    (void)setup_access_init(); /* Reports its own failure. */
    if (s_provisioning_mode) return wifi_manager_start_ap();
    ESP_RETURN_ON_FALSE(xTaskCreate(connect_task, "wd_wifi", 4096, NULL, 4, &s_connect_task) == pdPASS, ESP_ERR_NO_MEM,
                        TAG, "Wi-Fi task failed");
    /* Do not let app_main race ahead and permanently skip MQTT startup while
     * the station is still associating. A bounded wait preserves boot
     * recovery when no known network is available. */
    (void)xEventGroupWaitBits(s_station_events, STA_READY_BITS, pdFALSE, pdFALSE, pdMS_TO_TICKS(15000));
    return ESP_OK;
}

esp_err_t wifi_manager_test_station(const char *ssid, const char *password) {
    if (!s_wifi_started || !ssid || !password) return ESP_ERR_INVALID_STATE;
    if (!s_candidate_held && !station_claim(pdMS_TO_TICKS(5000))) return ESP_ERR_TIMEOUT;
    s_candidate_held = true;
    if (station_join(ssid, password, false)) {
        ESP_LOGI(TAG, "Candidate Wi-Fi connection verified");
        return ESP_OK;
    }
    ESP_LOGW(TAG, "Candidate Wi-Fi connection failed");
    wifi_manager_restore_station();
    return ESP_ERR_TIMEOUT;
}

void wifi_manager_restore_station(void) {
    if (!s_candidate_held) return;
    station_leave();
    s_candidate_held = false;
    station_release();
}

typedef struct {
    EventGroupHandle_t events;
    bool connected;
    bool failed;
    network_family_t family;
    unsigned transport_failures;
    const char *uri;
} mqtt_probe_t;
static void mqtt_probe_handler(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)base;
    mqtt_probe_t *probe = arg;
    if (id == MQTT_EVENT_BEFORE_CONNECT) {
        network_mqtt_before_connect(((esp_mqtt_event_handle_t)data)->client, probe->uri, &probe->family);
    } else if (id == MQTT_EVENT_CONNECTED) {
        probe->connected = true;
        xEventGroupSetBits(probe->events, BIT0);
    } else if (id == MQTT_EVENT_ERROR) {
        esp_mqtt_event_handle_t event = data;
        if (event != NULL && event->error_handle != NULL) {
            const esp_mqtt_error_codes_t *error = event->error_handle;
            ESP_LOGW(TAG, "MQTT probe failed (type %d, broker code %d, TLS %s/%d, socket %d)",
                     error->error_type, error->connect_return_code,
                     esp_err_to_name(error->esp_tls_last_esp_err),
                     error->esp_tls_stack_err, error->esp_transport_sock_errno);
        } else {
            ESP_LOGW(TAG, "MQTT probe failed without error details");
        }
        if (event && event->error_handle && event->error_handle->error_type == MQTT_ERROR_TYPE_TCP_TRANSPORT &&
            ++probe->transport_failures < 2 && network_family_has_alternative(&probe->family)) {
            network_family_result(&probe->family, probe->uri, false);
        } else {
            probe->failed = true;
            xEventGroupSetBits(probe->events, BIT1);
        }
    }
}

esp_err_t wifi_manager_test_mqtt(const char *uri, const char *username, const char *password,
                                        bool require_tls, const char *ca_certificate) {
    if (!uri || uri[0] == '\0') return ESP_OK;
    const bool tls = strncmp(uri, "mqtts://", 8) == 0;
    if (!tls && (require_tls || strncmp(uri, "mqtt://", 7) != 0)) {
        ESP_LOGW(TAG, "MQTT probe rejected: URI/security mismatch (URI must be mqtts://, or mqtt:// with TLS disabled)");
        return ESP_ERR_INVALID_ARG;
    }
    mqtt_probe_t probe = {.events = xEventGroupCreate(), .uri = uri};
    if (!probe.events) {
        ESP_LOGW(TAG, "MQTT probe could not allocate its event group");
        return ESP_ERR_NO_MEM;
    }
    esp_mqtt_client_config_t config = {
        .broker.address.uri = uri,
        .network.timeout_ms = 8000,
        .network.reconnect_timeout_ms = 100,
        .broker.verification.certificate = tls && ca_certificate && ca_certificate[0] ? ca_certificate : NULL,
        .broker.verification.crt_bundle_attach = tls && (!ca_certificate || !ca_certificate[0]) ? esp_crt_bundle_attach : NULL,
        .credentials.username = username,
        .credentials.authentication.password = password,
    };
    esp_mqtt_client_handle_t client = esp_mqtt_client_init(&config);
    esp_err_t err = client ? ESP_OK : ESP_ERR_NO_MEM;
    if (client == NULL) {
        ESP_LOGW(TAG, "MQTT probe client initialization failed: %s", esp_err_to_name(err));
    }
    if (err == ESP_OK) {
        err = esp_mqtt_client_register_event(client, ESP_EVENT_ANY_ID, mqtt_probe_handler, &probe);
        if (err != ESP_OK) ESP_LOGW(TAG, "MQTT probe event registration failed: %s", esp_err_to_name(err));
    }
    if (err == ESP_OK) {
        err = esp_mqtt_client_start(client);
        if (err != ESP_OK) ESP_LOGW(TAG, "MQTT probe start failed: %s", esp_err_to_name(err));
    }
    if (err == ESP_OK) {
        const EventBits_t bits = xEventGroupWaitBits(probe.events, BIT0 | BIT1, pdTRUE, pdFALSE,
                                                     pdMS_TO_TICKS(30000));
        if ((bits & BIT0) == 0) {
            err = (bits & BIT1) ? ESP_FAIL : ESP_ERR_TIMEOUT;
            ESP_LOGW(TAG, "MQTT probe did not connect: %s", esp_err_to_name(err));
        }
    }
    if (client) { (void)esp_mqtt_client_stop(client); (void)esp_mqtt_client_destroy(client); }
    vEventGroupDelete(probe.events);
    return err;
}

esp_err_t wifi_manager_set_hostname(const char *hostname) {
    if (s_sta_netif == NULL || hostname == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t length = strnlen(hostname, 33);
    if (length == 0 || length > 32 || hostname[0] == '-' || hostname[length - 1] == '-') {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < length; ++i) {
        const unsigned char character = (unsigned char) hostname[i];
        if (!((character >= 'a' && character <= 'z') ||
              (character >= '0' && character <= '9') || character == '-')) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    return esp_netif_set_hostname(s_sta_netif, hostname);
}

esp_err_t wifi_manager_set_display_name(const char *display_name) {
    char hostname[33];
    esp_err_t err = app_config_display_hostname(display_name, hostname, sizeof(hostname));
    if (err != ESP_OK) return err;
    err = app_config_set_display_name(display_name);
    if (err != ESP_OK) return err;
    return wifi_manager_set_hostname(hostname);
}

esp_err_t wifi_manager_start_ap(void) {
    if (s_ap_mutex == NULL) {
        s_ap_mutex = xSemaphoreCreateMutex();
        if (s_ap_mutex == NULL) return ESP_ERR_NO_MEM;
    }
    xSemaphoreTake(s_ap_mutex, portMAX_DELAY);
    if (s_ap_active) {
        xSemaphoreGive(s_ap_mutex);
        return ESP_OK;
    }
    if (s_ap_netif == NULL) s_ap_netif = esp_netif_create_default_wifi_ap();
    if (s_ap_netif == NULL) { xSemaphoreGive(s_ap_mutex); return ESP_ERR_NO_MEM; }
    uint8_t mac[6] = {0};
    esp_err_t err = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    if (err != ESP_OK) { xSemaphoreGive(s_ap_mutex); return err; }
    wifi_config_t config = {0};
    snprintf((char *) config.ap.ssid, sizeof(config.ap.ssid), "WallDisplay-%02X%02X", mac[4], mac[5]);
    if (s_ap_password[0] == '\0') setup_access_random_code(s_ap_password);
    strlcpy((char *) config.ap.password, s_ap_password, sizeof(config.ap.password));
    config.ap.ssid_len = strlen((char *) config.ap.ssid);
    config.ap.channel = 1; config.ap.max_connection = 2;
    /* With WPA3, someone who reads the password on the display cannot decrypt
     * what another phone sends. Older phones still connect with WPA2. */
    config.ap.authmode = WIFI_AUTH_WPA2_WPA3_PSK;
    config.ap.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    config.ap.pmf_cfg.capable = true;
    err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err != ESP_OK) { xSemaphoreGive(s_ap_mutex); return err; }
    err = esp_wifi_set_config(WIFI_IF_AP, &config);
    if (err != ESP_OK) { xSemaphoreGive(s_ap_mutex); return err; }
    err = setup_portal_start(s_ap_netif);
    if (err != ESP_OK) { xSemaphoreGive(s_ap_mutex); return err; }
    if (s_ap_timeout_task == NULL) {
        if (xTaskCreate(ap_timeout_task, "wd_ap_timeout", 3072, NULL, 3, &s_ap_timeout_task) != pdPASS) {
            ESP_LOGW(TAG, "Could not create setup AP timeout task");
        }
    }
    atomic_store(&s_ap_page_used_us, 0);
    s_ap_active = true;
    s_ap_last_activity_us = esp_timer_get_time();
    ESP_LOGI(TAG, "Setup AP enabled (SSID %s, password %s)", config.ap.ssid, config.ap.password);
    xSemaphoreGive(s_ap_mutex);
    return ESP_OK;
}

esp_err_t wifi_manager_stop_ap(void) {
    if (s_ap_mutex != NULL) xSemaphoreTake(s_ap_mutex, portMAX_DELAY);
    if (s_ap_timeout_task != NULL && s_ap_timeout_task != xTaskGetCurrentTaskHandle()) {
        xTaskNotifyGive(s_ap_timeout_task);
    }
    setup_portal_stop();
    setup_access_end_session();
    s_ap_active = false;
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (s_ap_mutex != NULL) xSemaphoreGive(s_ap_mutex);
    return err;
}

bool wifi_manager_ap_active(void) { return s_ap_active; }
bool wifi_manager_station_ready(void) { return network_station_ready(); }

esp_err_t wifi_manager_get_ap_credentials(char *ssid, size_t ssid_size,
                                          char *password, size_t password_size) {
    if (!ssid || !password || ssid_size < 14 || password_size <= SETUP_CODE_LEN) return ESP_ERR_INVALID_ARG;
    if (s_ap_password[0] == '\0') return ESP_ERR_INVALID_STATE;
    uint8_t mac[6] = {0};
    esp_err_t err = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    if (err != ESP_OK) return err;
    int n = snprintf(ssid, ssid_size, "WallDisplay-%02X%02X", mac[4], mac[5]);
    if (n < 0 || (size_t)n >= ssid_size) return ESP_ERR_INVALID_SIZE;
    strlcpy(password, s_ap_password, password_size);
    return ESP_OK;
}
