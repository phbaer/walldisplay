#pragma once

#include "esp_err.h"

#include <stdbool.h>

typedef esp_err_t (*ota_status_publish_cb_t)(const char *topic_suffix,
                                             const char *payload,
                                             bool retain);

esp_err_t ota_manager_init(ota_status_publish_cb_t publish_cb);
/** Takes the payload of cmd/update: an HTTPS manifest URL, or a JSON object
 * {"url": "https://...", "allow_downgrade": true} that also accepts firmware
 * older than the running one. Publishes the reason when it refuses. */
esp_err_t ota_manager_request(const char *payload);
esp_err_t ota_manager_mark_running_image_valid(void);
