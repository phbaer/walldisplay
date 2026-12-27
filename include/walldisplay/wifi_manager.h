#pragma once

#include "esp_err.h"
#include "esp_wifi_types.h"
#include <stdbool.h>
#include <stddef.h>

/** Start Wi-Fi and keep the panel connected to the strongest known network. A
 * panel without one starts the setup AP instead. */
esp_err_t wifi_manager_start(void);
/** Apply the configured panel hostname to the station network interface. */
esp_err_t wifi_manager_set_hostname(const char *hostname);
/** Persist a human-readable label and apply its generated station hostname. */
esp_err_t wifi_manager_set_display_name(const char *display_name);
esp_err_t wifi_manager_start_ap(void);
esp_err_t wifi_manager_stop_ap(void);
bool wifi_manager_ap_active(void);
/** Whether someone used the setup page in the last two minutes. */
bool wifi_manager_ap_in_use(void);
bool wifi_manager_station_ready(void);
/** Whether the network joined last is set to use the WireGuard tunnel. */
bool wifi_manager_uses_tunnel(void);
esp_err_t wifi_manager_get_ap_credentials(char *ssid, size_t ssid_size, char *password, size_t password_size);

/* Used by the setup portal. */

/** Record setup-portal activity; restarts the idle timeout of an on-demand AP. */
void wifi_manager_ap_activity(void);
/** Scan for networks. records must have room for *count entries. */
esp_err_t wifi_manager_scan(wifi_ap_record_t *records, uint16_t *count);
/** Connect the station to a candidate network without storing it. After a
 * success the candidate stays connected until wifi_manager_restore_station(),
 * which the same task must call, or a restart. */
esp_err_t wifi_manager_test_station(const char *ssid, const char *password);
/** Return from a tested candidate to the known networks. */
void wifi_manager_restore_station(void);
/** Try to connect to a broker with candidate settings. An empty URI passes. */
esp_err_t wifi_manager_test_mqtt(const char *uri, const char *username, const char *password,
                                 bool require_tls, const char *ca_certificate);
