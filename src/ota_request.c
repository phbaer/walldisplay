#include "walldisplay/ota_request.h"
#include "walldisplay/security_policy.h"

#include "cJSON.h"

#include <string.h>

static bool copy_url(const char *url, ota_request_t *request) {
    if (!update_manifest_url_valid(url) || strlen(url) >= sizeof(request->manifest_url)) return false;
    strcpy(request->manifest_url, url);
    return true;
}

const char *ota_request_parse(const char *payload, ota_request_t *request) {
    /* A bare scheme or a truncated paste is a request error, not a download
     * failure; say so, so the panel does not look stuck. */
    static const char no_url[] = "Update request has no complete manifest URL";
    memset(request, 0, sizeof(*request));
    if (payload == NULL) return no_url;
    if (payload[0] != '{') return copy_url(payload, request) ? NULL : no_url;
    cJSON *root = json_depth_safe(payload) ? cJSON_Parse(payload) : NULL;
    const cJSON *url = cJSON_GetObjectItemCaseSensitive(root, "url");
    const cJSON *allow_downgrade = cJSON_GetObjectItemCaseSensitive(root, "allow_downgrade");
    const char *error = NULL;
    if (!cJSON_IsString(url) || !copy_url(url->valuestring, request)) {
        error = no_url;
    } else if (allow_downgrade != NULL && !cJSON_IsBool(allow_downgrade)) {
        error = "allow_downgrade must be true or false, without quotes";
    } else {
        request->allow_downgrade = cJSON_IsTrue(allow_downgrade);
    }
    cJSON_Delete(root);
    return error;
}
