#pragma once

#include "esp_err.h"
#include "mqtt_client.h"

typedef void (*mqtt_connected_cb_t)(esp_mqtt_client_handle_t client, void *user_ctx);
/* Runs after a lost session and after every failed attempt to reconnect. */
typedef void (*mqtt_disconnected_cb_t)(void *user_ctx);
typedef void (*mqtt_message_cb_t)(const char *topic, const char *payload, bool retained, void *user_ctx);

esp_err_t mqtt_app_start(mqtt_connected_cb_t on_connected, mqtt_disconnected_cb_t on_disconnected,
                         mqtt_message_cb_t on_message, void *user_ctx);
/* Temporarily stop/restart the client while a memory-intensive HTTPS OTA runs. */
esp_err_t mqtt_app_stop(void);
esp_err_t mqtt_app_restart(void);
esp_mqtt_client_handle_t mqtt_app_client(void);
esp_err_t mqtt_app_publish(const char *topic, const char *payload, bool retain);
/* Safe to call from LVGL event callbacks; publishing happens in a worker task. */
esp_err_t mqtt_app_publish_async(const char *topic, const char *payload, bool retain);
/* Run job on that worker task, which may wait while the client reconnects. */
esp_err_t mqtt_app_run(void (*job)(void));
