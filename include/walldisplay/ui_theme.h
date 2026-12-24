#pragma once
#include "lvgl.h"
#include "ui_font_noto_16.h"
#include "ui_font_noto_13.h"
#include "ui_font_noto_22.h"
#include "ui_font_temperature_28_bold.h"
#include "ui_font_weather_symbols_14.h"
#include "ui_icons.h"
#include "ui_glass.h"

/* Screen geometry: attached top and bottom bars frame the content area, and
 * page tabs hang from the right edge so the screen bezel guides the finger. */
#define UI_SCREEN_SIZE 480
#define UI_TOP_BAR_HEIGHT 64
#define UI_BOTTOM_BAR_HEIGHT 56  /* One touch target high. */
#define UI_TAB_RAIL_WIDTH 72
#define UI_CONTENT_WIDTH (UI_SCREEN_SIZE - UI_TAB_RAIL_WIDTH)
#define UI_CONTENT_HEIGHT (UI_SCREEN_SIZE - UI_TOP_BAR_HEIGHT - UI_BOTTOM_BAR_HEIGHT)
#define UI_CONTENT_FULL_HEIGHT (UI_SCREEN_SIZE - UI_TOP_BAR_HEIGHT)
#define UI_CONTENT_PAD 16
/* Minimum comfortable touch target on the 480 px / 72 mm panel (about 8 mm). */
#define UI_TOUCH_TARGET 56

#define UI_COLOR_SURFACE 0x0C0D10
#define UI_COLOR_SURFACE_ALT 0x111418  /* Opaque full-screen surfaces (library, update screen). */
#define UI_COLOR_CONTROL 0x1A1F26
#define UI_COLOR_CONTROL_PRESSED 0x34414F
#define UI_COLOR_BORDER 0x252B33
#define UI_COLOR_TEXT 0xF2F2F2
#define UI_COLOR_TEXT_MUTED 0xA4ACB8
#define UI_COLOR_ACCENT 0x4BA3DE
#define UI_COLOR_ACCENT_FILL 0x1F5A80
#define UI_COLOR_OK 0x2B8A3E
#define UI_COLOR_WARN 0xA67E34
#define UI_COLOR_ALERT 0x9F2E3A

static inline const lv_font_t *font_ui_13(void) { return &ui_font_noto_13; }
static inline const lv_font_t *font_ui_14(void) { return &ui_font_noto_16; }
static inline const lv_font_t *font_ui_16(void) { return &ui_font_noto_16; }
static inline const lv_font_t *font_ui_22(void) { return &ui_font_noto_22; }
static inline const lv_font_t *font_ui_24(void) { return &ui_font_temperature_28_bold; }
static inline const lv_font_t *font_icons_24(void) { return &ui_font_icons_24; }
static inline const lv_font_t *font_symbols_32(void) { return &ui_font_symbols_32; }
static inline const lv_font_t *font_chip_symbols_14(void) { return &ui_font_chip_symbols_14; }
static inline const lv_font_t *font_weather_symbols_14(void) { return &ui_font_weather_symbols_14; }

static inline void style_panel(lv_obj_t *object, uint32_t color, int radius) {
    lv_obj_remove_style_all(object);
    lv_obj_set_style_bg_color(object, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(object, LV_OPA_90, 0);
    lv_obj_set_style_border_width(object, 1, 0);
    lv_obj_set_style_border_color(object, lv_color_hex(UI_COLOR_BORDER), 0);
    lv_obj_set_style_radius(object, radius, 0);
}

/* An attached surface fills its area edge to edge, without a frame. */
static inline void style_attached(lv_obj_t *object, uint32_t color) {
    lv_obj_remove_style_all(object);
    lv_obj_set_style_bg_color(object, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, 0);
}

static inline void style_scrollbar(lv_obj_t *object) {
    lv_obj_set_scrollbar_mode(object, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_width(object, 4, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(object, 2, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(object, 2, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(object, lv_color_hex(UI_COLOR_TEXT_MUTED), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(object, LV_OPA_70, LV_PART_SCROLLBAR);
}

/* Shared touch feedback: a clearly brighter pressed fill with an accent edge,
 * an accent fill for "on", and a faded look for unavailable controls. */
static inline void style_touch_states(lv_obj_t *object) {
    const lv_style_selector_t pressed = (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_PRESSED;
    const lv_style_selector_t checked = (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_CHECKED;
    const lv_style_selector_t disabled = (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_DISABLED;
    lv_obj_set_style_bg_color(object, lv_color_hex(UI_COLOR_CONTROL_PRESSED), pressed);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, pressed);
    lv_obj_set_style_border_color(object, lv_color_hex(UI_COLOR_ACCENT), pressed);
    lv_obj_set_style_bg_color(object, lv_color_hex(UI_COLOR_ACCENT_FILL), checked);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, checked);
    lv_obj_set_style_border_color(object, lv_color_hex(UI_COLOR_ACCENT), checked);
    lv_obj_set_style_opa(object, LV_OPA_40, disabled);
}

static inline void style_button(lv_obj_t *button) {
    lv_obj_remove_style_all(button);
    /* Frosted glass over the wallpaper; pressed and checked fills draw on top. */
    lv_obj_set_style_bg_color(button, lv_color_hex(UI_COLOR_CONTROL), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(button, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(button, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(button, lv_color_hex(0x3A4452), LV_PART_MAIN);
    lv_obj_set_style_radius(button, 12, LV_PART_MAIN);
    style_touch_states(button);
    ui_glass_apply(button, &UI_GLASS_CONTROL);
}

/* Borderless control: only the pressed and checked states draw a fill. */
static inline void style_flat_button(lv_obj_t *button) {
    lv_obj_remove_style_all(button);
    lv_obj_set_style_bg_opa(button, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_radius(button, 10, LV_PART_MAIN);
    style_touch_states(button);
    lv_obj_set_style_border_width(button, 0, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_PRESSED);
}

static inline lv_obj_t *create_icon_label(lv_obj_t *parent, const char *icon, uint32_t color) {
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, icon);
    lv_obj_set_style_text_font(label, font_icons_24(), 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_remove_flag(label, LV_OBJ_FLAG_CLICKABLE);
    return label;
}
