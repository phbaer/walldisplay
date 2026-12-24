#pragma once

/* Frosted-glass surfaces over the static wallpaper.
 *
 * The wallpaper never changes, so instead of LVGL's backdrop blur (which
 * re-blurs on every redraw and needs an intermediate layer) the panel blurs it
 * once at start-up into two tinted copies in PSRAM. A glass object draws the
 * slice of a copy that lies under it, so it looks like blurred, translucent
 * glass while the renderer only copies opaque pixels. Only surfaces whose
 * backdrop is the wallpaper should use glass. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UI_GLASS_CLEAR, /* Lightly tinted: controls, cards, the active tab. */
    UI_GLASS_DIM,   /* Darker: bars, inactive tabs and large reading surfaces. */
    UI_GLASS_TAB,   /* CLEAR while checked, DIM otherwise. */
} ui_glass_t;

/* A glass surface. Use the presets below. */
typedef struct {
    ui_glass_t kind;
} ui_glass_style_t;

extern const ui_glass_style_t UI_GLASS_CONTROL;    /* Buttons. */
extern const ui_glass_style_t UI_GLASS_CARD;       /* Forecast cards. */
extern const ui_glass_style_t UI_GLASS_TAB_FACE;   /* One tab of the rail. */
extern const ui_glass_style_t UI_GLASS_BAR_TOP;    /* Top bars, casting downwards. */
extern const ui_glass_style_t UI_GLASS_BAR_BOTTOM; /* Bottom bars, casting upwards. */
extern const ui_glass_style_t UI_GLASS_SHEET;      /* The full-screen library. */

/* Builds both copies; without memory, glass falls back to a solid surface. */
void ui_glass_init(const lv_image_dsc_t *wallpaper);

/* Album-art backdrop. While media plays, a blurred, darkened copy of the
 * cover replaces the wallpaper and glass darkens its slice at draw time.
 *
 * Builds the backdrop from square RGB565 artwork into whichever of two PSRAM
 * buffers the UI has not been given. It makes no LVGL calls, so the artwork
 * worker runs it; that worker must be the only caller. Returns the buffer
 * index, or -1 without memory. */
int ui_glass_build_backdrop(const uint16_t *pixels, size_t size);
/* LVGL lock held: hands over a built backdrop, or -1 for none. */
void ui_glass_deliver_backdrop(int index);
/* LVGL lock held: selects the delivered backdrop (when `show`) or the
 * wallpaper, and returns the image the background should display. */
const lv_image_dsc_t *ui_glass_show_backdrop(bool show, const lv_image_dsc_t *wallpaper);

/* Draws glass beneath the object's own background, border and
 * children; give the object a transparent background so pressed and checked
 * fills still draw over it. Rounded corners follow the object's radius. The
 * style must outlive the object (use a preset). */
void ui_glass_apply(lv_obj_t *obj, const ui_glass_style_t *style);

#ifdef __cplusplus
}
#endif
