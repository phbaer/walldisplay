#pragma once

#include "esp_err.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Square size of the media page's cover art, in pixels. */
#define MEDIA_ARTWORK_SIZE 144
/* Largest square media-browser thumbnail the decoder produces. */
#define MEDIA_THUMBNAIL_MAX_SIZE 104

esp_err_t media_artwork_init(void);
esp_err_t media_artwork_request(const char *url);
/* Cancel in-flight artwork and thumbnails before a memory-intensive operation. */
esp_err_t media_artwork_cancel(void);

/*
 * Start a media-browser thumbnail generation. Queued requests from older
 * generations are discarded; an empty base URL disables thumbnails. Each
 * thumbnail is fetched from `<base_url><index>` with lower priority than cover
 * art and delivered through ui_set_media_browse_thumbnail().
 */
esp_err_t media_thumbnails_begin(uint32_t generation, const char *base_url);
esp_err_t media_thumbnail_request(uint32_t generation, uint32_t index, uint16_t size);

#ifdef __cplusplus
}
#endif
