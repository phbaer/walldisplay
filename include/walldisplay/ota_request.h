#pragma once
#include <stdbool.h>

#define OTA_URL_MAX_LEN 384

typedef struct {
    char manifest_url[OTA_URL_MAX_LEN];
    bool allow_downgrade;
} ota_request_t;

/** Reads the payload of cmd/update: a complete HTTPS manifest URL, or a JSON
 * object with "url" and an optional boolean "allow_downgrade". Returns NULL, or
 * the reason why the request is refused. */
const char *ota_request_parse(const char *payload, ota_request_t *request);
