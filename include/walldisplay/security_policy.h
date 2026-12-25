#pragma once
#include <stdbool.h>
bool screenshot_authorized(const char *expected_token, const char *authorization);
bool mqtt_replayed_command(const char *base, const char *topic, bool retained);
bool json_depth_safe(const char *text);
/** True for a complete HTTPS URL: a host, then a non-empty path. Rejects a bare
 * scheme, an empty host, whitespace or control characters, and other schemes. */
bool update_manifest_url_valid(const char *url);
/** Compares two Semantic Versions, each with an optional leading "v". Sets
 * *order below, equal to or above zero as a sorts before, with or after b.
 * Returns false, leaving *order alone, when either one is not a version. */
bool firmware_version_compare(const char *a, const char *b, int *order);
/** True when candidate is the running version or a later one. A version that
 * cannot be compared counts as older. */
bool firmware_version_allowed(const char *running, const char *candidate);
