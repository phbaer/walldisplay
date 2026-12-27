#include "walldisplay/setup_portal.h"

#include "walldisplay/app_config.h"
#include "walldisplay/setup_access.h"
#include "walldisplay/wifi_manager.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"
#include "sdkconfig.h"

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>

/* HTTP setup portal and captive DNS served to clients of the setup AP.
 * wifi_manager owns the AP, its password, and its idle timeout, and provides
 * the connection tests; setup_access owns the setup code; this module owns the page, the form handling, and the
 * rules for what a portal client may read or change. */

static const char *TAG = "setup_portal";
/* Page template (~14 KiB) plus worst-case HTML-escaped stored values, of
 * which the custom CA certificate is the largest. */
#define PORTAL_PAGE_MAX 32768
/* Characters grow to at most six when escaped for HTML. */
#define ESCAPED(length) ((length) * 6 + 1)
/* The rows of the known networks. */
#define PORTAL_NETWORKS_MAX (WIFI_NETWORKS_MAX * (2 * ESCAPED(APP_WIFI_MAX_SSID_LEN) + 420) + 1)
#define SESSION_COOKIE "wd_session"
/* The AP keeps ESP-IDF's default address. */
#define PORTAL_HOST "192.168.4.1"
#define PORTAL_ORIGIN "http://" PORTAL_HOST
static esp_netif_t *s_ap_netif;
static httpd_handle_t s_portal;
static TaskHandle_t s_dns_task;
static atomic_bool s_dns_stop;
static int s_portal_attempts;
static int64_t s_portal_window_us;

static void portal_activity(void) {
    wifi_manager_ap_activity();
}

#define DNS_RECEIVE_TIMEOUT_MS 500

static void dns_task(void *arg) {
    /* The task owns its socket and closes it itself: closing a socket from
     * another task while this one is blocked in recvfrom() is not safe in
     * lwIP and could leave it reading a reused descriptor. */
    const int dns_socket = (int)(intptr_t)arg;
    uint8_t packet[256];
    while (!atomic_load(&s_dns_stop)) {
        struct sockaddr_in peer;
        socklen_t peer_len = sizeof(peer);
        int length = recvfrom(dns_socket, packet, sizeof(packet), 0, (struct sockaddr *)&peer, &peer_len);
        if (length < 12 || length + 16 > (int)sizeof(packet)) continue;
        packet[length++] = 0xc0; packet[length++] = 0x0c;
        packet[length++] = 0x00; packet[length++] = 0x01;
        packet[length++] = 0x00; packet[length++] = 0x01;
        packet[length++] = 0x00; packet[length++] = 0x00; packet[length++] = 0x00; packet[length++] = 0x3c;
        packet[length++] = 0x00; packet[length++] = 0x04;
        packet[length++] = 192; packet[length++] = 168; packet[length++] = 4; packet[length++] = 1;
        packet[2] = 0x81; packet[3] = 0x80; packet[6] = 0; packet[7] = 1;
        sendto(dns_socket, packet, length, 0, (struct sockaddr *)&peer, peer_len);
    }
    close(dns_socket);
    s_dns_task = NULL;
    vTaskDelete(NULL);
}

static void dns_start(void) {
    if (s_dns_task != NULL) return;
    /* Only the setup AP gets the catch-all answers, never the home network. */
    esp_netif_ip_info_t ap = {0};
    if (s_ap_netif == NULL || esp_netif_get_ip_info(s_ap_netif, &ap) != ESP_OK || ap.ip.addr == 0) return;
    const int dns_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (dns_socket < 0) return;
    /* A bounded receive lets the task notice a stop request by itself. */
    const struct timeval timeout = {.tv_sec = 0, .tv_usec = DNS_RECEIVE_TIMEOUT_MS * 1000};
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = ap.ip.addr};
    atomic_store(&s_dns_stop, false);
    if (setsockopt(dns_socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0 ||
        bind(dns_socket, (struct sockaddr *)&address, sizeof(address)) != 0 ||
        xTaskCreate(dns_task, "wd_dns", 3072, (void *)(intptr_t)dns_socket, 4, &s_dns_task) != pdPASS) {
        close(dns_socket);
        s_dns_task = NULL;
    }
}

static void dns_stop(void) {
    atomic_store(&s_dns_stop, true);
    for (int i = 0; i < 20 && s_dns_task != NULL; ++i) vTaskDelay(pdMS_TO_TICKS(DNS_RECEIVE_TIMEOUT_MS / 5));
    if (s_dns_task != NULL) ESP_LOGW(TAG, "Setup DNS task did not stop in time");
}

static void html_escape(const char *input, char *output, size_t size) {
    size_t out = 0;
    for (size_t i = 0; input != NULL && input[i] != '\0' && out + 6 < size; ++i) {
        const char *replacement = NULL;
        switch (input[i]) { case '&': replacement = "&amp;"; break; case '<': replacement = "&lt;"; break; case '>': replacement = "&gt;"; break; case '"': replacement = "&quot;"; break; case '\'': replacement = "&#39;"; break; default: break; }
        if (replacement != NULL) { size_t n = strlen(replacement); memcpy(output + out, replacement, n); out += n; }
        else output[out++] = input[i];
    }
    output[out] = '\0';
}

static void json_escape(const char *input, char *output, size_t size) {
    size_t out = 0;
    for (size_t i = 0; input != NULL && input[i] != '\0' && out + 2 < size; ++i) {
        unsigned char c = (unsigned char)input[i];
        if (c == '\\' || c == '"') { output[out++] = '\\'; output[out++] = (char)c; }
        else if (c >= 0x20 && c != 0x7f) output[out++] = (char)c;
    }
    output[out] = '\0';
}

static int hex_digit(unsigned char value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static void form_url_decode(char *value) {
    char *read = value, *write = value;
    while (*read != '\0') {
        if (*read == '+') {
            *write++ = ' ';
            read++;
        } else if (read[0] == '%' && read[1] != '\0' && read[2] != '\0') {
            const int high = hex_digit((unsigned char)read[1]);
            const int low = hex_digit((unsigned char)read[2]);
            if (high >= 0 && low >= 0) {
                *write++ = (char)((high << 4) | low);
                read += 3;
            } else {
                *write++ = *read++;
            }
        } else {
            *write++ = *read++;
        }
    }
    *write = '\0';
}

/* Read one form field. The encoded value is extracted into scratch, which is
 * as large as the request body and therefore cannot truncate, and is decoded
 * before its length is checked against the destination. A value that does not
 * fit is reported through too_long instead of being replaced by a stored one. */
static bool form_field(const char *body, const char *key, char *value, size_t value_size,
                       char *scratch, size_t scratch_size, bool *too_long) {
    value[0] = '\0';
    if (httpd_query_key_value(body, key, scratch, scratch_size) != ESP_OK) return false;
    form_url_decode(scratch);
    if (strlcpy(value, scratch, value_size) >= value_size) {
        value[0] = '\0';
        *too_long = true;
    }
    return true;
}

/* The portal listens on every interface, but only clients of the setup AP may
 * use it, and those of a configured panel need its setup code as well. Requests
 * that arrived through the station interface are refused. */
static bool portal_request_from_ap(httpd_req_t *req) {
    esp_netif_ip_info_t ap = {0};
    if (s_ap_netif == NULL || esp_netif_get_ip_info(s_ap_netif, &ap) != ESP_OK || ap.ip.addr == 0) return false;
    struct sockaddr_storage local = {0};
    socklen_t local_len = sizeof(local);
    if (getsockname(httpd_req_to_sockfd(req), (struct sockaddr *)&local, &local_len) != 0) return false;
    uint32_t address = 0;
    if (local.ss_family == AF_INET) {
        address = ((const struct sockaddr_in *)&local)->sin_addr.s_addr;
#if CONFIG_LWIP_IPV6
    } else if (local.ss_family == AF_INET6) {
        /* The server socket is dual-stack; IPv4 peers appear IPv4-mapped. */
        static const uint8_t mapped_prefix[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
        const uint8_t *bytes = ((const struct sockaddr_in6 *)&local)->sin6_addr.s6_addr;
        if (memcmp(bytes, mapped_prefix, sizeof(mapped_prefix)) != 0) return false;
        memcpy(&address, bytes + sizeof(mapped_prefix), sizeof(address));
#endif
    } else {
        return false;
    }
    return address == ap.ip.addr;
}

static esp_err_t portal_forbidden(httpd_req_t *req) {
    httpd_resp_set_status(req, "403 Forbidden");
    return httpd_resp_send(req, "The setup portal is available only through the setup access point", HTTPD_RESP_USE_STRLEN);
}

/* The setup DNS answers every name with the panel's address, so a page of
 * another site can reach the portal from a phone on the AP. Browsers name that
 * site in Origin; only the portal's own address may change settings. Clients
 * that send no Origin are not browsers acting for another site. */
static bool portal_origin_allowed(httpd_req_t *req) {
    const size_t length = httpd_req_get_hdr_value_len(req, "Origin");
    if (length == 0) return true;
    char origin[sizeof(PORTAL_ORIGIN)];
    return length < sizeof(origin) &&
           httpd_req_get_hdr_value_str(req, "Origin", origin, sizeof(origin)) == ESP_OK &&
           strcmp(origin, PORTAL_ORIGIN) == 0;
}

static esp_err_t portal_foreign_origin(httpd_req_t *req) {
    httpd_resp_set_status(req, "403 Forbidden");
    return httpd_resp_send(req, "Open " PORTAL_ORIGIN "/ to change the settings", HTTPD_RESP_USE_STRLEN);
}

/* A configured panel shows and changes nothing without its setup code. */
static bool portal_unlocked(httpd_req_t *req) {
    if (!setup_access_code_required()) return true;
    char session[SETUP_SESSION_LEN + 1];
    size_t size = sizeof(session);
    return httpd_req_get_cookie_val(req, SESSION_COOKIE, session, &size) == ESP_OK && setup_access_session_valid(session);
}

static esp_err_t portal_locked(httpd_req_t *req) {
    httpd_resp_set_status(req, "401 Unauthorized");
    return httpd_resp_send(req, "Reload the page and enter the setup code", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t portal_redirect(httpd_req_t *req);

/* snprintf() formats, so a percent sign is doubled. */
#define PORTAL_HEAD \
    "<!doctype html><html lang=en><head><meta charset=utf-8><meta name=viewport content=\"width=device-width,initial-scale=1\"><title>WallDisplay setup</title>" \
    "<style>*,*:before,*:after{box-sizing:border-box}html,body{overflow-x:hidden}body{font:16px system-ui,sans-serif;background:#f4f6f8;color:#18212b;margin:0;padding:clamp(10px,4vw,24px)}main{width:100%%;max-width:620px;min-width:0;margin:auto;background:white;padding:clamp(16px,4vw,28px);border-radius:14px;box-shadow:0 4px 18px #0001}h1{margin:0 0 6px;font-size:clamp(1.35rem,5vw,1.8rem)}h2{display:flex;align-items:center;gap:10px;font-size:1.1rem;border-bottom:1px solid #dde2e7;padding-bottom:8px;margin:28px 0 4px}h2 .n{display:inline-grid;place-items:center;width:1.6em;height:1.6em;border-radius:50%%;background:#1769aa;color:white;font-size:.85rem;flex:none}label{display:block;margin:14px 0 5px;font-weight:600}label.check{display:flex;gap:8px;align-items:center;font-weight:600}input,textarea{box-sizing:border-box;width:100%%;min-width:0;padding:10px;border:1px solid #b7c1ca;border-radius:7px;font:inherit}input:focus,textarea:focus{outline:2px solid #1769aa;outline-offset:1px}input[type=checkbox]{width:auto;flex:none}textarea{resize:vertical;max-width:100%%;font:13px ui-monospace,monospace}button{padding:10px 15px;border:0;border-radius:7px;background:#1769aa;color:white;font:inherit;cursor:pointer}button.secondary{background:#e4e9ee;color:#18212b}button.danger{background:none;color:#b42318;border:1px solid #e9b8b3}button:disabled{opacity:.6;cursor:wait}.row{display:flex;gap:8px;align-items:end;flex-wrap:wrap;min-width:0}.row input{min-width:0;flex:1 1 200px}.row button{white-space:nowrap}.hint{color:#5f6c78;font-size:.9rem;margin:6px 0}#networks{margin-top:8px;border:1px solid #edf0f2;border-radius:7px;max-height:240px;overflow-y:auto}#networks:empty{display:none}.network{display:flex;justify-content:space-between;gap:8px;padding:10px;border:0;border-bottom:1px solid #edf0f2;width:100%%;background:none;color:inherit;text-align:left;border-radius:0;overflow-wrap:anywhere}.network:last-child{border-bottom:0}.network:hover,.network.sel{background:#e6f0f8}.network .q{color:#5f6c78;white-space:nowrap}.status{display:grid;grid-template-columns:max-content minmax(0,1fr);gap:6px 12px;padding:12px;border-radius:7px;background:#eef5fa;margin:12px 0;overflow-wrap:anywhere}.status b{font-weight:700}.status code{overflow-wrap:anywhere}.known{margin:10px 0;padding:4px 12px 10px;border:1px solid #dde2e7;border-radius:7px;min-width:0;overflow-wrap:anywhere}.known legend{font-weight:600;padding:0 4px}.known .check{font-weight:400;margin:6px 0}.code{font-size:1.25rem;font-weight:700}details{margin-top:18px;border:1px solid #dde2e7;border-radius:7px;padding:0 12px}details[open]{padding-bottom:12px}summary{cursor:pointer;padding:12px 0;font-weight:600}.actions{margin-top:24px;padding-top:16px;border-top:1px solid #dde2e7}.error,.success{min-height:1.3em;margin:0 0 12px}.error{color:#b42318}.success{color:#167447}@media(max-width:420px){main{border-radius:10px}.row button{flex:1 1 auto}}</style></head><body><main>"
#define PORTAL_ERASE_FORM \
    "<form method=post action=/api/reset onsubmit=\"return confirm('Erase all saved settings and restart setup?')\"><button class=danger type=submit>Erase and start over</button></form>"

static esp_err_t portal_send_page(httpd_req_t *req, const char *body, ssize_t length) {
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store, no-cache, must-revalidate");
    return httpd_resp_send(req, body, length);
}

static esp_err_t portal_send_code_page(httpd_req_t *req, const char *problem) {
    static const char page[] = PORTAL_HEAD
        "<h1>WallDisplay setup</h1><p class=hint>This panel is already set up. Enter its setup code to change the settings. The panel showed the code when it was first set up, and Home Assistant can show it.</p>"
        "<form method=post action=/api/unlock><label for=code>Setup code</label><input id=code name=code maxlength=32 required autofocus autocapitalize=none autocorrect=off spellcheck=false autocomplete=off placeholder=\"xxxx-xxxx-xxxx\"><p class=error role=alert>%s</p><button type=submit>Continue</button></form>"
        "<h2>No code?</h2><p class=hint>Erase the panel and set it up again. This removes all networks, passwords and the setup code.</p>" PORTAL_ERASE_FORM "</main></body></html>";
    char *body = malloc(sizeof(page) + 96);
    if (body == NULL) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
    const int length = snprintf(body, sizeof(page) + 96, page, problem);
    const esp_err_t result = portal_send_page(req, body, length);
    free(body);
    return result;
}

/* One row for each known network. The index and name together identify it, so
 * that a page from before another change cannot affect the wrong network. */
static void portal_networks_html(char *output, size_t size) {
    const wifi_networks_t *known = app_config_get_networks();
    size_t used = 0;
    output[0] = '\0';
    for (size_t i = 0; i < known->count && used < size; ++i) {
        const wifi_network_t *network = &known->items[i];
        char ssid[ESCAPED(APP_WIFI_MAX_SSID_LEN)];
        html_escape(network->ssid, ssid, sizeof(ssid));
        const int written = snprintf(output + used, size - used,
            "<fieldset class=known><legend>%s</legend><input type=hidden name=known%u value=\"%s\">%s"
            "<label class=check><input type=checkbox name=tunnel%u value=ON%s> Use the WireGuard tunnel here</label>"
            "<label class=check><input type=checkbox name=remove%u value=ON> Remove this network</label></fieldset>",
            ssid, (unsigned)i, ssid, network->tested ? "" : "<p class=hint>Not tested yet</p>",
            (unsigned)i, network->uses_tunnel ? " checked" : "", (unsigned)i);
        used += written > 0 ? (size_t)written : 0;
    }
}

static esp_err_t portal_get(httpd_req_t *req) {
    if (!portal_request_from_ap(req)) return portal_forbidden(req);
    portal_activity();
    /* Under any other name the page could not submit its form. */
    char host[sizeof(PORTAL_HOST) + 3];
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK ||
        (strcmp(host, PORTAL_HOST) != 0 && strcmp(host, PORTAL_HOST ":80") != 0)) return portal_redirect(req);
    if (!portal_unlocked(req)) return portal_send_code_page(req, "");
    const app_config_t *config = app_config_get();
    char hostname[33] = "walldisplay";
    (void) app_config_display_hostname(config->display_name, hostname, sizeof(hostname));
    char name[APP_DISPLAY_NAME_MAX_LEN * 2 + 1];
    char mqtt_uri[APP_MQTT_URI_MAX_LEN * 2 + 1], mqtt_user[APP_MQTT_USERNAME_MAX_LEN * 2 + 1];
    char disc_pref[APP_TOPIC_MAX_LEN * 2 + 1], base_topic[APP_TOPIC_MAX_LEN * 2 + 1];
    char topic_prefix[APP_TOPIC_MAX_LEN + 1];
    char generated_topic[APP_TOPIC_MAX_LEN + 1], generated_topic_html[APP_TOPIC_MAX_LEN * 2 + 1];
    const size_t ca_certificate_size = APP_MQTT_CA_MAX_LEN * 2 + 1;
    char *ca_certificate = malloc(ca_certificate_size);
    if (ca_certificate == NULL) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
    html_escape(config->display_name, name, sizeof(name));
    html_escape(config->mqtt_uri, mqtt_uri, sizeof(mqtt_uri)); html_escape(config->mqtt_username, mqtt_user, sizeof(mqtt_user));
    strlcpy(topic_prefix, config->base_topic, sizeof(topic_prefix));
    char *suffix = strrchr(topic_prefix, '/');
    if (suffix != NULL && strcmp(suffix + 1, hostname) == 0) *suffix = '\0';
    if (app_config_derive_base_topic(topic_prefix, config->display_name, generated_topic, sizeof(generated_topic)) != ESP_OK)
        strlcpy(generated_topic, config->base_topic, sizeof(generated_topic));
    html_escape(generated_topic, generated_topic_html, sizeof(generated_topic_html));
    html_escape(config->discovery_prefix, disc_pref, sizeof(disc_pref)); html_escape(topic_prefix, base_topic, sizeof(base_topic));
    html_escape(config->mqtt_ca_certificate, ca_certificate, ca_certificate_size);
    /* The keys are never sent back; the parser limits the server name to harmless characters. */
    wireguard_settings_t wireguard;
    const bool has_wireguard = app_config_get_wireguard(&wireguard);
    char wireguard_status[160] = "None is set up.";
    if (has_wireguard) {
        const esp_ip4_addr_t address = {.addr = wireguard.address};
        snprintf(wireguard_status, sizeof(wireguard_status), "Saved: address " IPSTR ", server %s:%u.",
                 IP2STR(&address), wireguard.host, wireguard.port);
    }
    const bool configured = app_config_get_networks()->count > 0;
    char first_setup[320] = "";
    if (!configured) {
        snprintf(first_setup, sizeof(first_setup),
                 "<div class=status><b>Setup code</b><span class=code>%s</span></div><p class=hint><b>Write this code down.</b> "
                 "Once the panel is set up, this page asks for it. Home Assistant can also show it while the panel is connected.</p>",
                 setup_access_code()[0] != '\0' ? setup_access_code() : "unavailable");
    }
    char *networks = malloc(PORTAL_NETWORKS_MAX);
    char *body = malloc(PORTAL_PAGE_MAX);
    if (networks != NULL) portal_networks_html(networks, PORTAL_NETWORKS_MAX);
    if (body == NULL || networks == NULL) {
        free(body);
        free(networks);
        free(ca_certificate);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
    }
    const int body_length = snprintf(body, PORTAL_PAGE_MAX,
        PORTAL_HEAD
        "<h1>WallDisplay setup</h1><p class=hint>Connect this panel to your Wi-Fi, give it a name, and optionally link it to the MQTT broker that Home Assistant uses. Nothing is saved until you choose <b>Save and restart</b>.</p>%s"
        "<div class=status><b>Display name</b><span>%s</span><b>Hostname</b><code id=hostname>%s</code><b>MQTT topic</b><code id=mqtt_topic>%s</code></div>"
        "<form method=post action=/api/config novalidate><h2><span class=n>1</span>Wi-Fi networks</h2><p class=hint>The panel joins the strongest known network in range. It remembers up to five.</p>%s"
        "<label for=ssid>%s</label><div class=row><input id=ssid name=ssid maxlength=32%s autocapitalize=none autocorrect=off spellcheck=false><button type=button class=secondary id=scan onclick=scan()>Scan again</button></div><p id=scan_status class=hint role=status aria-live=polite></p><div id=networks></div>"
        "<label for=password>Wi-Fi password</label><div class=row><input id=password name=password type=password maxlength=64 autocomplete=off><button type=button class=secondary onclick=toggle('password',this)>Show</button></div><p id=password_hint class=hint>Leave blank for an open network or to keep the saved password of a known network.</p><label class=check><input id=tunnel name=tunnel type=checkbox value=ON checked> Use the WireGuard tunnel on this network, if one is set up</label>"
        "<h2><span class=n>2</span>Name this display</h2><label for=name>Display name</label><input id=name name=name maxlength=64 value=\"%s\" required placeholder=\"Living room\"><p class=hint>Shown in Home Assistant. Spaces and capitalization are kept; the hostname and MQTT topic above are derived from it.</p>"
        "<h2><span class=n>3</span><span>Home Assistant connection <small class=hint>(optional)</small></span></h2><p class=hint>Enter the MQTT broker that Home Assistant uses. You can leave this empty now and add it later from this page.</p>"
        "<label for=mqtt_uri>Broker address</label><input id=mqtt_uri name=mqtt_uri maxlength=128 value=\"%s\" placeholder=\"mqtts://broker.example:8883\" autocapitalize=none autocorrect=off spellcheck=false inputmode=url><p class=hint>Starts with <code>mqtts://</code> (encrypted) or <code>mqtt://</code>.</p>"
        "<label for=mqtt_user>Username</label><input id=mqtt_user name=mqtt_user maxlength=64 value=\"%s\" autocapitalize=none autocorrect=off spellcheck=false autocomplete=off><label for=mqtt_password>Password</label><div class=row><input id=mqtt_password name=mqtt_password type=password maxlength=64 autocomplete=off><button type=button class=secondary onclick=toggle('mqtt_password',this)>Show</button></div><p class=hint>Leave blank to keep the saved password for the same broker.</p>"
        "<details id=advanced><summary>Advanced MQTT and screenshot settings</summary><label for=disc_pref>Discovery prefix</label><input id=disc_pref name=disc_pref maxlength=128 value=\"%s\" autocapitalize=none autocorrect=off spellcheck=false><p class=hint>Home Assistant uses <code>homeassistant</code> unless you changed it.</p><label for=base_topic>MQTT topic prefix</label><input id=base_topic name=base_topic maxlength=128 value=\"%s\" autocapitalize=none autocorrect=off spellcheck=false><p class=hint>The panel topic is <code>prefix/hostname</code>, shown above.</p><label class=check><input name=mqtt_tls type=checkbox value=ON %s> Require an encrypted (TLS) connection</label><label for=ca_certificate>Custom CA certificate</label><textarea id=ca_certificate name=ca_certificate maxlength=3072 rows=6 placeholder=\"-----BEGIN CERTIFICATE-----\">%s</textarea><p class=hint>Only for a broker with a private certificate. Paste the PEM including the BEGIN/END lines; leave blank to use the built-in CA bundle.</p><label for=screenshot_token>Screenshot token</label><div class=row><input id=screenshot_token name=screenshot_token minlength=32 maxlength=64 pattern=\"[A-Za-z0-9]+\" type=password autocomplete=off placeholder=\"Leave blank to keep the current token\"><button type=button class=secondary onclick=generateToken()>Generate</button><button type=button class=secondary onclick=toggle('screenshot_token',this)>Show</button></div><p class=hint>32 to 64 letters and numbers; enter the same token in Home Assistant to preview the screen.</p></details>"
        "<details><summary>WireGuard tunnel</summary><p class=hint>For a panel outside the network of Home Assistant. %s</p><label for=wireguard>Client configuration</label><textarea id=wireguard name=wireguard maxlength=1536 rows=8 autocapitalize=none autocorrect=off spellcheck=false placeholder=\"%s\"></textarea><input id=wireguard_file type=file aria-label=\"WireGuard file\"><p class=hint>Paste the file from your WireGuard server or choose it here. Use a separate client for each panel. Networks can go without the tunnel; see the first step.</p>%s</details>"
        "<div class=actions><label class=check><input id=untested name=untested type=checkbox value=ON> Save without testing</label><p class=hint>For a network that is not in range right now.</p><p id=error class=error role=status aria-live=polite></p><div class=row><button type=submit name=action value=test class=secondary>Test connections</button><button type=submit name=action value=save>Save and restart</button></div><p class=hint>Test connections checks Wi-Fi and MQTT without saving. Saving tests again, unless you chose not to, and restarts the panel.</p></div></form>"
        PORTAL_ERASE_FORM "</main>"
        "<script>let $=id=>document.getElementById(id);function toggle(id,b){let e=$(id);e.type=e.type==='password'?'text':'password';b.textContent=e.type==='password'?'Show':'Hide'}function hostname(v){return v.toLowerCase().replace(/[^a-z0-9]+/g,'-').replace(/^-+|-+$/g,'').slice(0,32)}function updateTopic(){let h=hostname($('name').value),p=$('base_topic').value.replace(/\\/+$/,'');$('hostname').textContent=h||'(invalid)';$('mqtt_topic').textContent=h&&p?p+'/'+h:'(invalid)'}function generateToken(){let a=new Uint8Array(48);crypto.getRandomValues(a);let c='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789',t='';a.forEach(x=>t+=c[x%%c.length]);let e=$('screenshot_token');e.value=t;e.type='text'}function quality(r){return r>=-55?'Excellent':r>=-67?'Good':r>=-75?'Fair':'Weak'}function mark(){document.querySelectorAll('.network').forEach(d=>d.classList.toggle('sel',d.dataset.ssid===$('ssid').value))}async function scan(){let n=$('networks'),s=$('scan_status'),b=$('scan');s.textContent='Looking for networks...';b.disabled=true;try{let r=await fetch('/api/wifi/scan',{cache:'no-store'});if(!r.ok)throw Error();let a=await r.json();a.sort((x,y)=>y.rssi-x.rssi);n.textContent='';s.textContent=a.length?'Choose your network, or type its name if it is hidden.':'No networks found. Type the network name.';a.forEach(x=>{let d=document.createElement('button');d.type='button';d.className='network';d.dataset.ssid=x.ssid;d.innerHTML='<span></span><span class=q></span>';d.firstChild.textContent=x.ssid;d.lastChild.textContent=quality(x.rssi)+(x.security==='Open'?', open':', secured');d.onclick=()=>{$('ssid').value=x.ssid;mark();$('password_hint').textContent=x.security==='Open'?'This network is open; no password is needed.':'Leave blank to keep the saved password of this network.';$('password').focus()};n.appendChild(d)});mark()}catch(e){s.textContent='Scan failed. Type the network name.'}b.disabled=false}let form=document.querySelector('form');form.addEventListener('submit',async e=>{let status=$('error'),bad=form.querySelector(':invalid');if(bad){e.preventDefault();let d=bad.closest('details');if(d)d.open=true;bad.reportValidity();return}let buttons=form.querySelectorAll('button[type=submit]');if(e.submitter&&e.submitter.value==='test'){e.preventDefault();status.className='error';status.textContent='Testing connections...';buttons.forEach(b=>b.disabled=true);let params=new URLSearchParams(new FormData(form));params.set('action','test');try{let r=await fetch('/api/config',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:params});status.textContent=await r.text();status.className=r.ok?'success':'error'}catch(err){status.textContent='Connection test request failed';status.className='error'}buttons.forEach(b=>b.disabled=false)}else{status.className='success';status.textContent='Saving... the panel restarts and this page closes.'}});$('wireguard_file').addEventListener('change',async e=>{let f=e.target.files[0];if(f)$('wireguard').value=await f.text()});let used=Date.now();form.addEventListener('input',()=>{if(Date.now()-used>30000){used=Date.now();fetch('/api/status',{cache:'no-store'}).catch(()=>{})}});$('ssid').addEventListener('input',mark);$('name').addEventListener('input',updateTopic);$('base_topic').addEventListener('input',updateTopic);updateTopic();scan()</script></body></html>",
        first_setup, name, hostname, generated_topic_html, networks,
        configured ? "Add or change a network" : "Network name", configured ? "" : " required", name, mqtt_uri, mqtt_user, disc_pref, base_topic, config->mqtt_require_tls ? "checked" : "", ca_certificate,
        wireguard_status, has_wireguard ? "Leave blank to keep the saved tunnel" : "[Interface]",
        has_wireguard ? "<label class=check><input name=wireguard_remove type=checkbox value=ON> Remove the saved tunnel</label>" : "");
    free(networks);
    if (body_length < 0 || body_length >= PORTAL_PAGE_MAX) {
        free(body);
        free(ca_certificate);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Setup page too large");
    }
    const esp_err_t result = portal_send_page(req, body, body_length);
    free(body);
    free(ca_certificate);
    return result;
}

static esp_err_t portal_scan(httpd_req_t *req) {
    if (!portal_request_from_ap(req)) return portal_forbidden(req);
    if (!portal_unlocked(req)) return portal_locked(req);
    portal_activity();
    /* The HTTP server task has a small stack, so the records are on the heap. */
    uint16_t count = 32;
    wifi_ap_record_t *records = calloc(count, sizeof(*records));
    if (records == NULL) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Wi-Fi scan out of memory");
    esp_err_t err = wifi_manager_scan(records, &count);
    if (err != ESP_OK) {
        free(records);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Wi-Fi scan failed");
    }
    httpd_resp_set_type(req, "application/json"); httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr_chunk(req, "[");
    char item[192], escaped[APP_WIFI_MAX_SSID_LEN * 2 + 1];
    bool emitted = false;
    for (uint16_t i = 0; i < count; ++i) {
        if (records[i].ssid[0] == '\0') continue;
        bool duplicate = false;
        for (uint16_t j = 0; j < i; ++j) if (strcmp((char *)records[i].ssid, (char *)records[j].ssid) == 0) { duplicate = true; break; }
        if (duplicate) continue;
        json_escape((char *)records[i].ssid, escaped, sizeof(escaped));
        const char *security = records[i].authmode == WIFI_AUTH_OPEN ? "Open" : "Secured";
        snprintf(item, sizeof(item), "%s{\"ssid\":\"%s\",\"rssi\":%d,\"security\":\"%s\"}", emitted ? "," : "", escaped, records[i].rssi, security);
        httpd_resp_sendstr_chunk(req, item);
        emitted = true;
    }
    httpd_resp_sendstr_chunk(req, "]");
    err = httpd_resp_sendstr_chunk(req, NULL);
    free(records);
    return err;
}

static esp_err_t portal_status(httpd_req_t *req) {
    if (!portal_request_from_ap(req)) return portal_forbidden(req);
    if (!portal_unlocked(req)) return portal_locked(req);
    portal_activity();
    const app_config_t *config = app_config_get();
    char hostname[33] = "walldisplay";
    (void) app_config_display_hostname(config->display_name, hostname, sizeof(hostname));
    char body[192];
    snprintf(body, sizeof(body), "{\"hostname\":\"%s\",\"ap_active\":%s}",
             hostname, wifi_manager_ap_active() ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

/* Phones request these addresses by themselves, so they are no sign of use. */
static esp_err_t portal_redirect(httpd_req_t *req) {
    if (!portal_request_from_ap(req)) return portal_forbidden(req);
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", PORTAL_ORIGIN "/");
    return httpd_resp_send(req, NULL, 0);
}

/* The submitted form, with the values that a blank field keeps filled in. */
typedef struct {
    char ssid[APP_WIFI_MAX_SSID_LEN + 1], password[APP_WIFI_MAX_PASSWORD_LEN + 1];
    char name[APP_DISPLAY_NAME_MAX_LEN + 1];
    char mqtt_uri[APP_MQTT_URI_MAX_LEN + 1], mqtt_user[APP_MQTT_USERNAME_MAX_LEN + 1];
    char mqtt_password[APP_MQTT_PASSWORD_MAX_LEN + 1];
    char disc_pref[APP_TOPIC_MAX_LEN + 1], topic[APP_TOPIC_MAX_LEN + 1];
    char screenshot_token[APP_SCREENSHOT_TOKEN_MAX_LEN + 1];
    char ca_certificate[APP_MQTT_CA_MAX_LEN + 1];
    char wireguard[WIREGUARD_TEXT_MAX_LEN + 1];
    bool require_tls, test_only, untested, remove_wireguard;
    wifi_networks_t networks;
} portal_form_t;

/* Read a form body into a new string. Answers the request itself on failure. */
static char *portal_receive(httpd_req_t *req, size_t limit) {
    char content_type[64] = {0};
    if (httpd_req_get_hdr_value_str(req, "Content-Type", content_type, sizeof(content_type)) != ESP_OK ||
        strncasecmp(content_type, "application/x-www-form-urlencoded", 33) != 0) {
        httpd_resp_set_status(req, "415 Unsupported Media Type");
        (void)httpd_resp_send(req, "Form encoding required", HTTPD_RESP_USE_STRLEN);
        return NULL;
    }
    if (req->content_len == 0 || req->content_len >= limit) {
        (void)httpd_resp_send_err(req, HTTPD_413_CONTENT_TOO_LARGE, "Request too large");
        return NULL;
    }
    char *body = calloc(1, req->content_len + 1);
    if (body == NULL) {
        (void)httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return NULL;
    }
    for (size_t received = 0; received < req->content_len;) {
        const int n = httpd_req_recv(req, body + received, req->content_len - received);
        if (n <= 0) { free(body); return NULL; }
        received += (size_t)n;
    }
    return body;
}

/* Apply the check boxes of the known networks, then the added network. */
static const char *portal_read_networks(const char *body, portal_form_t *form, char *scratch, size_t scratch_size,
                                        bool *too_long) {
    const wifi_networks_t *known = app_config_get_networks();
    for (size_t i = 0; i < known->count; ++i) {
        wifi_network_t network = known->items[i];
        char key[12], value[APP_WIFI_MAX_SSID_LEN + 1];
        snprintf(key, sizeof(key), "known%u", (unsigned)i);
        if (!form_field(body, key, value, sizeof(value), scratch, scratch_size, too_long) || strcmp(value, network.ssid) != 0)
            return "The settings changed meanwhile; reload the page";
        snprintf(key, sizeof(key), "remove%u", (unsigned)i);
        if (form_field(body, key, value, sizeof(value), scratch, scratch_size, too_long)) continue;
        snprintf(key, sizeof(key), "tunnel%u", (unsigned)i);
        network.uses_tunnel = form_field(body, key, value, sizeof(value), scratch, scratch_size, too_long);
        (void)wifi_networks_put(&form->networks, &network);
    }
    if (form->ssid[0] == '\0') return form->networks.count > 0 ? NULL : "Keep or add at least one Wi-Fi network";
    char value[8];
    wifi_network_t added = {.uses_tunnel = form_field(body, "tunnel", value, sizeof(value), scratch, scratch_size, too_long)};
    const int index = wifi_networks_find(known, form->ssid);
    /* Browsers submit an untouched password field as an empty value. */
    if (form->password[0] == '\0' && index >= 0) {
        strlcpy(form->password, known->items[index].password, sizeof(form->password));
        added.tested = known->items[index].tested;
    }
    strlcpy(added.ssid, form->ssid, sizeof(added.ssid));
    strlcpy(added.password, form->password, sizeof(added.password));
    if (!wifi_network_valid(&added)) return "A Wi-Fi password has at least 8 characters";
    return wifi_networks_put(&form->networks, &added) ? NULL : "The panel remembers five networks; remove one first";
}

/* Fill form from the request body. Returns a message for the user on failure. */
static const char *portal_read_form(const char *body, portal_form_t *form) {
    const app_config_t *current = app_config_get();
    const size_t scratch_size = strlen(body) + 1;
    char *scratch = malloc(scratch_size);
    if (scratch == NULL) return "Out of memory";
    bool too_long = false;
    char value[16], prefix[APP_TOPIC_MAX_LEN + 1];
#define PORTAL_FIELD(key, buffer) form_field(body, key, buffer, sizeof(buffer), scratch, scratch_size, &too_long)
    (void) PORTAL_FIELD("ssid", form->ssid);
    (void) PORTAL_FIELD("password", form->password);
    (void) PORTAL_FIELD("mqtt_password", form->mqtt_password);
    (void) PORTAL_FIELD("wireguard", form->wireguard);
    const bool has_name = PORTAL_FIELD("name", form->name);
    if (!PORTAL_FIELD("ca_certificate", form->ca_certificate))
        strlcpy(form->ca_certificate, current->mqtt_ca_certificate, sizeof(form->ca_certificate));
    if (!PORTAL_FIELD("mqtt_uri", form->mqtt_uri)) strlcpy(form->mqtt_uri, current->mqtt_uri, sizeof(form->mqtt_uri));
    if (!PORTAL_FIELD("mqtt_user", form->mqtt_user)) strlcpy(form->mqtt_user, current->mqtt_username, sizeof(form->mqtt_user));
    if (!PORTAL_FIELD("disc_pref", form->disc_pref)) strlcpy(form->disc_pref, current->discovery_prefix, sizeof(form->disc_pref));
    if (!PORTAL_FIELD("base_topic", prefix)) strlcpy(prefix, current->base_topic, sizeof(prefix));
    if (!PORTAL_FIELD("screenshot_token", form->screenshot_token) || form->screenshot_token[0] == '\0')
        strlcpy(form->screenshot_token, current->screenshot_token, sizeof(form->screenshot_token));
    form->require_tls = PORTAL_FIELD("mqtt_tls", value);
    form->remove_wireguard = PORTAL_FIELD("wireguard_remove", value);
    form->test_only = PORTAL_FIELD("action", value) && strcmp(value, "test") == 0;
    form->untested = PORTAL_FIELD("untested", value) && !form->test_only;
#undef PORTAL_FIELD
    const char *problem = portal_read_networks(body, form, scratch, scratch_size, &too_long);
    free(scratch);
    if (too_long) return "A submitted value is too long";
    if (problem != NULL) return problem;
    if (!has_name || app_config_derive_base_topic(prefix, form->name, form->topic, sizeof(form->topic)) != ESP_OK)
        return "Invalid display name or MQTT topic prefix";
    if (form->wireguard[0] != '\0') {
        wireguard_settings_t tunnel;
        problem = wireguard_config_parse(form->wireguard, &tunnel);
        if (problem != NULL) return problem;
    }
    /* The saved password is only for the broker and user that it belongs to. */
    const bool same_broker = strcmp(form->mqtt_uri, current->mqtt_uri) == 0 && strcmp(form->mqtt_user, current->mqtt_username) == 0 &&
                             strcmp(form->ca_certificate, current->mqtt_ca_certificate) == 0 &&
                             (form->require_tls || !current->mqtt_require_tls);
    if (form->mqtt_password[0] == '\0' && current->mqtt_password[0] != '\0') {
        if (same_broker) strlcpy(form->mqtt_password, current->mqtt_password, sizeof(form->mqtt_password));
        else if (form->mqtt_uri[0] != '\0' && form->mqtt_user[0] != '\0') return "Enter the MQTT password again; the broker settings changed";
    }
    return NULL;
}

/* Try the added network, or else the one in use, and the broker behind it.
 * Returns a message for the user on failure. */
static const char *portal_test(portal_form_t *form, bool *broker_tested) {
    bool uses_tunnel = wifi_manager_uses_tunnel();
    if (form->ssid[0] != '\0') {
        const int index = wifi_networks_find(&form->networks, form->ssid);
        if (wifi_manager_test_station(form->ssid, form->password) != ESP_OK)
            return "Wi-Fi connection failed; nothing was saved";
        form->networks.items[index].tested = true;
        uses_tunnel = form->networks.items[index].uses_tunnel;
    } else if (!wifi_manager_station_ready()) {
        return "No known network is in range; nothing was saved";
    }
    wireguard_settings_t tunnel;
    const bool has_tunnel = form->wireguard[0] != '\0' || (!form->remove_wireguard && app_config_get_wireguard(&tunnel));
    /* The broker may be out of reach until the restart starts the tunnel. */
    *broker_tested = !(has_tunnel && uses_tunnel);
    if (*broker_tested && wifi_manager_test_mqtt(form->mqtt_uri, form->mqtt_user, form->mqtt_password, form->require_tls,
                                                 form->ca_certificate) != ESP_OK)
        return "MQTT connection failed; nothing was saved";
    return NULL;
}

static esp_err_t portal_apply(httpd_req_t *req, portal_form_t *form) {
    bool broker_tested = false;
    const char *problem = form->untested ? NULL : portal_test(form, &broker_tested);
    if (problem == NULL && !form->test_only) {
        /* A blank field keeps the saved tunnel; a pasted file wins over removal. */
        const char *wireguard = form->wireguard[0] != '\0' ? form->wireguard : form->remove_wireguard ? "" : NULL;
        const esp_err_t err = app_config_set_portal_config(
            &form->networks, form->name, form->mqtt_uri, form->mqtt_user, form->mqtt_password, form->require_tls,
            form->disc_pref, form->topic, form->screenshot_token, form->ca_certificate, wireguard);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Saving failed: %s", esp_err_to_name(err));
            problem = "Could not save; the previous settings were kept";
        }
    }
    ESP_LOGI(TAG, "Setup page: %s %s", form->test_only ? "test" : form->untested ? "save without testing" : "save",
             problem == NULL ? "succeeded" : problem);
    if (problem != NULL || form->test_only) wifi_manager_restore_station();
    if (problem != NULL) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, problem);
    httpd_resp_set_type(req, "text/plain");
    if (form->test_only) {
        return httpd_resp_send(req, broker_tested ? "Wi-Fi and MQTT connections succeeded; nothing was saved." :
            "Wi-Fi works; nothing was saved. MQTT and the tunnel start only after saving; see the About page then.", HTTPD_RESP_USE_STRLEN);
    }
    char message[112];
    snprintf(message, sizeof(message), "Saved. The panel restarts now.\n\nSetup code for later changes: %s", setup_access_code());
    (void)httpd_resp_send(req, message, HTTPD_RESP_USE_STRLEN);
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
    return ESP_OK;
}

static esp_err_t portal_post(httpd_req_t *req) {
    if (!portal_request_from_ap(req)) return portal_forbidden(req);
    if (!portal_unlocked(req)) return portal_locked(req);
    portal_activity();
    if (!portal_origin_allowed(req)) return portal_foreign_origin(req);
    const int64_t now = esp_timer_get_time();
    if (now - s_portal_window_us > 60LL * 1000LL * 1000LL) { s_portal_window_us = now; s_portal_attempts = 0; }
    if (++s_portal_attempts > 5) { httpd_resp_set_status(req, "429 Too Many Requests"); return httpd_resp_send(req, "Try again later", HTTPD_RESP_USE_STRLEN); }
    char *body = portal_receive(req, 12288);
    if (body == NULL) return ESP_FAIL;
    portal_form_t *form = calloc(1, sizeof(*form));
    const char *problem = form != NULL ? portal_read_form(body, form) : "Out of memory";
    free(body);
    const esp_err_t result = problem != NULL ? httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, problem) : portal_apply(req, form);
    free(form);
    return result;
}

static esp_err_t portal_unlock(httpd_req_t *req) {
    if (!portal_request_from_ap(req)) return portal_forbidden(req);
    if (!portal_origin_allowed(req)) return portal_foreign_origin(req);
    char *body = portal_receive(req, 256);
    if (body == NULL) return ESP_FAIL;
    char code[33], scratch[256], session[SETUP_SESSION_LEN + 1];
    bool too_long = false;
    (void)form_field(body, "code", code, sizeof(code), scratch, sizeof(scratch), &too_long);
    free(body);
    const setup_unlock_t result = setup_access_unlock(code, session);
    if (result == SETUP_TRY_LATER) return portal_send_code_page(req, "Too many wrong codes. Wait a minute, then try again.");
    if (result == SETUP_WRONG_CODE) return portal_send_code_page(req, "That code is not right.");
    portal_activity();
    char cookie[SETUP_SESSION_LEN + 64];
    snprintf(cookie, sizeof(cookie), SESSION_COOKIE "=%s; Path=/; HttpOnly; SameSite=Strict", session);
    httpd_resp_set_status(req, "303 See Other");
    httpd_resp_set_hdr(req, "Location", PORTAL_ORIGIN "/");
    httpd_resp_set_hdr(req, "Set-Cookie", cookie);
    return httpd_resp_send(req, NULL, 0);
}

/* Erasing needs no setup code: it removes every secret, and it is the only way
 * back for an owner who lost the code. */
static esp_err_t portal_reset(httpd_req_t *req) {
    if (!portal_request_from_ap(req)) return portal_forbidden(req);
    portal_activity();
    if (!portal_origin_allowed(req)) return portal_foreign_origin(req);
    if (req->content_len != 0) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Unexpected request body");
    const esp_err_t reset_err = app_config_reset_runtime();
    if (reset_err != ESP_OK) {
        char message[96];
        snprintf(message, sizeof(message), "Could not erase settings (%s)", esp_err_to_name(reset_err));
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, message);
    }
    httpd_resp_set_type(req, "text/plain");
    esp_err_t result = httpd_resp_send(req, "Settings erased. Rebooting to setup mode.", HTTPD_RESP_USE_STRLEN);
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
    return result;
}

esp_err_t setup_portal_start(esp_netif_t *ap_netif) {
    if (ap_netif == NULL) return ESP_ERR_INVALID_ARG;
    s_ap_netif = ap_netif;
    s_portal_attempts = 0;
    s_portal_window_us = esp_timer_get_time();
    if (s_portal != NULL) return ESP_OK;
    httpd_config_t server_config = HTTPD_DEFAULT_CONFIG();
    /* The screenshot server uses the HTTPD default control socket. */
    server_config.ctrl_port = 32769;
    /* The connection tests and the settings storage run in this task. */
    server_config.stack_size = 8192;
    server_config.max_uri_handlers = 12;
    const esp_err_t err = httpd_start(&s_portal, &server_config);
    if (err != ESP_OK) { s_portal = NULL; return err; }
    const httpd_uri_t get_uri = {.uri = "/", .method = HTTP_GET, .handler = portal_get};
    const httpd_uri_t status_uri = {.uri = "/api/status", .method = HTTP_GET, .handler = portal_status};
    const httpd_uri_t scan_uri = {.uri = "/api/wifi/scan", .method = HTTP_GET, .handler = portal_scan};
    const httpd_uri_t post_uri = {.uri = "/api/config", .method = HTTP_POST, .handler = portal_post};
    const httpd_uri_t unlock_uri = {.uri = "/api/unlock", .method = HTTP_POST, .handler = portal_unlock};
    const httpd_uri_t reset_uri = {.uri = "/api/reset", .method = HTTP_POST, .handler = portal_reset};
    const httpd_uri_t redirect_204 = {.uri = "/generate_204", .method = HTTP_GET, .handler = portal_redirect};
    const httpd_uri_t redirect_hotspot = {.uri = "/hotspot-detect.html", .method = HTTP_GET, .handler = portal_redirect};
    const httpd_uri_t redirect_connect = {.uri = "/connecttest.txt", .method = HTTP_GET, .handler = portal_redirect};
    const httpd_uri_t redirect_ncsi = {.uri = "/ncsi.txt", .method = HTTP_GET, .handler = portal_redirect};
    const esp_err_t get_err = httpd_register_uri_handler(s_portal, &get_uri);
    const esp_err_t status_err = httpd_register_uri_handler(s_portal, &status_uri);
    const esp_err_t scan_err = httpd_register_uri_handler(s_portal, &scan_uri);
    const esp_err_t post_err = httpd_register_uri_handler(s_portal, &post_uri);
    const esp_err_t unlock_err = httpd_register_uri_handler(s_portal, &unlock_uri);
    if (unlock_err != ESP_OK || get_err != ESP_OK || status_err != ESP_OK || scan_err != ESP_OK || post_err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to register setup portal API handlers");
    }
    httpd_register_uri_handler(s_portal, &redirect_204); httpd_register_uri_handler(s_portal, &redirect_hotspot);
    httpd_register_uri_handler(s_portal, &redirect_connect); httpd_register_uri_handler(s_portal, &redirect_ncsi);
    if (httpd_register_uri_handler(s_portal, &reset_uri) != ESP_OK)
        ESP_LOGE(TAG, "Failed to register reset endpoint");
    dns_start();
    return ESP_OK;
}

void setup_portal_stop(void) {
    if (s_portal != NULL) { httpd_stop(s_portal); s_portal = NULL; }
    dns_stop();
}
