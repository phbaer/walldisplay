#pragma once

#include "esp_err.h"

#include <stdbool.h>

typedef esp_err_t (*device_info_publish_cb_t)(const char *topic_suffix, const char *payload, bool retain);

/** Run job on a task that may wait for the network. */
typedef esp_err_t (*device_info_defer_cb_t)(void (*job)(void));

esp_err_t device_info_init(device_info_publish_cb_t publish_cb, device_info_defer_cb_t defer_cb);
void device_info_log_memory(void);
esp_err_t device_info_publish(void);
bool device_info_set_blueprint_info(const char *version, const char *contract_version);
