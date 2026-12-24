#pragma once

#include "esp_err.h"
#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Full-screen Home Assistant media browser.
 *
 * Items render as a flat list with media-class icons and optional thumbnails,
 * or as a cover grid for album/artist-like folders that provide thumbnails.
 * The list scrolls continuously: pages are requested at the edges and at most
 * MEDIA_BROWSER_WINDOW items stay loaded.
 *
 * open/close/is_open run in LVGL context with the LVGL lock held. The other
 * functions take the LVGL lock themselves.
 */
#define MEDIA_BROWSER_WINDOW 24

typedef struct media_browser media_browser_t;

/* Where the browser starts. The favourites request uses this content type
 * and ID; Home Assistant maps it to the player's favourites folder and leaves
 * that folder out of the library root. */
#define MEDIA_BROWSER_FAVORITES_ID "favorites"
typedef enum { MEDIA_BROWSER_LIBRARY, MEDIA_BROWSER_FAVORITES } media_browser_section_t;

media_browser_t *media_browser_create(lv_obj_t *screen);
void media_browser_open(media_browser_t *browser, media_browser_section_t section);
void media_browser_close(media_browser_t *browser);
bool media_browser_is_open(const media_browser_t *browser);
esp_err_t media_browser_set_response(media_browser_t *browser, const char *json);
esp_err_t media_browser_set_thumbnail(media_browser_t *browser, uint32_t generation, uint32_t index,
                                      const uint16_t *pixels, uint16_t size);
esp_err_t media_browser_set_now_playing(media_browser_t *browser, const char *title, const char *artist,
                                        bool playing);

#ifdef __cplusplus
}
#endif
