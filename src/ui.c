#include "walldisplay/network_client.h"
#include "walldisplay/network_time.h"
#include "walldisplay/tunnel.h"
#include "walldisplay/ui.h"
#include "walldisplay/mqtt_app.h"

#include "walldisplay/app_config.h"
#include "walldisplay/display_dimming.h"
#include "esp_lvgl_port.h"
#include "esp_log.h"
#include "lvgl.h"
#include "lvgl.h"  /* Includes the QR code widget when LV_USE_QRCODE is on. */
#include "cJSON.h"
#include "walldisplay/ui_actions.h"
#include "walldisplay/ui_theme.h"
#include "walldisplay/weather_widget.h"
#include "walldisplay/buttons_widget.h"
#include "walldisplay/media_artwork.h"
#include "walldisplay/media_browser.h"
#include "walldisplay/media_widget.h"
#include "walldisplay/ui_assets.h"

#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_ip_addr.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "walldisplay/wifi_manager.h"
#include "walldisplay/ui_symbols.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define UI_MAX_DYNAMIC_BUTTONS 5
#define UI_MAX_MEASUREMENT_CHIPS 4
#define UI_MEDIA_PAD 12
#define UI_MEDIA_ROW 48
#define UI_MEDIA_GAP 8
/* Top bar: the clock block, the link column and the chip grid share one
 * inset, so the clock sits as far from the left edge as from the top. Chips
 * keep fixed slots in a 2x2 grid (1 2 / 3 4); an empty slot leaves a gap
 * instead of moving the others. */
#define UI_BAR_INSET 8
#define UI_LINK_COLUMN_WIDTH 22
#define UI_LINK_ICON_INSET 4   /* The link icons draw about 14 px wide, centred in the column. */
#define UI_CHIP_HEIGHT 24
#define UI_CHIP_WIDTH 146
#define UI_CHIP_GAP_X 6
#define UI_CHIP_GAP_Y 4
#define UI_CHIP_PAD 7
#define UI_CHIP_GRID_RIGHT (UI_SCREEN_SIZE - UI_BAR_INSET - (UI_LINK_COLUMN_WIDTH - 2 * UI_LINK_ICON_INSET) - 12)
#define UI_CHIP_GRID_LEFT (UI_CHIP_GRID_RIGHT - 2 * UI_CHIP_WIDTH - UI_CHIP_GAP_X)

typedef enum { UI_LINK_OK, UI_LINK_CONNECTING, UI_LINK_FAILED } ui_link_state_t;
enum { UI_LINK_WIFI, UI_LINK_MQTT, UI_LINK_HA, UI_LINK_COUNT };

typedef enum {
    ABOUT_NAME, ABOUT_FIRMWARE, ABOUT_BUILD, ABOUT_CONTRACT, ABOUT_MODEL, ABOUT_UPTIME, ABOUT_RESET,
    ABOUT_HOSTNAME, ABOUT_IPV4, ABOUT_IPV6, ABOUT_IPV6_LL, ABOUT_MAC, ABOUT_WIFI, ABOUT_WIFI_CREDENTIALS,
    ABOUT_MQTT, ABOUT_TIME, ABOUT_TIME_SERVER, ABOUT_TIME_SYNC, ABOUT_AP_SSID, ABOUT_AP_PASSWORD, ABOUT_AP_PORTAL,
    ABOUT_TUNNEL, ABOUT_TUNNEL_ADDRESS, ABOUT_TUNNEL_SERVER, ABOUT_TUNNEL_HANDSHAKE, ABOUT_ROW_COUNT,
} about_row_t;

static const char *TAG = "ui";
static lv_obj_t *s_media_play_label;
static lv_obj_t *s_media_volume_slider;
static lv_obj_t *s_media_volume_column;
static media_widget_t *s_media_widget;
static media_browser_t *s_media_browser;
static lv_obj_t *s_main_area;
static weather_widget_t *s_weather_widget;
static buttons_widget_t *s_buttons_widget;
static lv_obj_t *s_media_page;
static lv_obj_t *s_media_power_button;
static lv_obj_t *s_about_page;
static lv_obj_t *s_pages[PANEL_PAGE_COUNT];
static lv_obj_t *s_page_nav;
static lv_obj_t *s_page_nav_buttons[PANEL_MAX_PAGES];
static lv_obj_t *s_page_nav_labels[PANEL_MAX_PAGES];
static lv_obj_t *s_page_nav_titles[PANEL_MAX_PAGES];
static panel_page_id_t s_page_nav_targets[PANEL_MAX_PAGES];
static panel_layout_t s_layout;
static panel_page_id_t s_current_page;
static char s_panel_name[128];
static lv_obj_t *s_footer;
static lv_obj_t *s_clock_label;
static lv_obj_t *s_date_label;
static lv_obj_t *s_link_label;
static lv_obj_t *s_background;
static bool s_media_playing;
static lv_obj_t *s_wifi_icon;
static lv_obj_t *s_home_icon;  /* MQTT and Home Assistant together. */
static ui_link_state_t s_link_states[UI_LINK_COUNT];
static int s_wifi_level = -1;  /* Lit signal arcs 0..3 while connected; -1 when unknown. */
static lv_timer_t *s_wifi_level_timer;
static lv_obj_t *s_about_values[ABOUT_ROW_COUNT];
static lv_obj_t *s_about_ap_section;
static lv_obj_t *s_about_tunnel_section;
static lv_obj_t *s_about_qr;
static bool s_about_qr_ap_active;
static lv_timer_t *s_about_refresh_timer;
static lv_timer_t *s_idle_timer;
static bool s_idle_reset_done;
static lv_obj_t *s_update_screen;
static lv_obj_t *s_update_detail_label;
static lv_obj_t *s_update_progress_bar;
static lv_obj_t *s_measurement_chips[UI_MAX_MEASUREMENT_CHIPS];
static lv_obj_t *s_measurement_chip_labels[UI_MAX_MEASUREMENT_CHIPS];
static lv_obj_t *s_measurement_chip_icons[UI_MAX_MEASUREMENT_CHIPS];
static lv_obj_t *s_dynamic_buttons[UI_MAX_DYNAMIC_BUTTONS];
static lv_obj_t *s_dynamic_button_labels[UI_MAX_DYNAMIC_BUTTONS];
static lv_obj_t *s_dynamic_button_indicators[UI_MAX_DYNAMIC_BUTTONS];
static lv_obj_t *s_dynamic_button_symbols[UI_MAX_DYNAMIC_BUTTONS];
static bool s_dynamic_button_has_label[UI_MAX_DYNAMIC_BUTTONS];
static bool s_dynamic_button_has_symbol[UI_MAX_DYNAMIC_BUTTONS];
static int s_dynamic_button_slots[UI_MAX_DYNAMIC_BUTTONS];

static void show_page_locked(panel_page_id_t id);

/* LVGL's private-use LV_SYMBOL_* glyphs are supplied by Montserrat. */
static const lv_font_t *font_symbols_14(void) { return &lv_font_montserrat_14; }
static const lv_font_t *font_time(void) { return &lv_font_montserrat_28; }

static const char *const s_page_nav_symbols[PANEL_PAGE_COUNT] = {
    UI_ICON_WEATHER, UI_ICON_MUSIC, UI_ICON_GRID, UI_ICON_INFO,
};

/* ---- Touch handling ------------------------------------------------------ */

static void touch_activity_event_cb(lv_event_t *event) {
    /* A tap on a dark panel only wakes it: it must not press whatever control
     * is invisible underneath. A dimmed (still visible) panel stays usable. */
    const bool was_off = display_dimming_brightness() == 0;
    display_dimming_wake();
    if (was_off) {
        lv_indev_t *indev = lv_event_get_indev(event);
        lv_indev_stop_processing(indev);
        lv_indev_wait_release(indev);
    }
}

static void content_gesture_event_cb(lv_event_t *event) {
    LV_UNUSED(event);
    lv_indev_t *indev = lv_indev_active();
    if (indev == NULL || s_layout.count <= 1) return;
    const lv_dir_t direction = lv_indev_get_gesture_dir(indev);
    if (direction != LV_DIR_LEFT && direction != LV_DIR_RIGHT) return;
    /* A swipe must not also click the control it started on. */
    lv_indev_wait_release(indev);
    show_page_locked(direction == LV_DIR_LEFT ? panel_layout_next(&s_layout, s_current_page)
                                              : panel_layout_previous(&s_layout, s_current_page));
}

/* Return to the default page, and close the library, once the panel dims. */
static void idle_timer_cb(lv_timer_t *timer) {
    LV_UNUSED(timer);
    if (display_dimming_brightness() == 100) {
        s_idle_reset_done = false;
        return;
    }
    if (s_idle_reset_done) return;
    s_idle_reset_done = true;
    media_browser_close(s_media_browser);
    /* The setup AP keeps About (and its credentials) on screen. */
    if (s_current_page != s_layout.default_page && !wifi_manager_ap_active()) show_page_locked(s_layout.default_page);
}

const char *ui_current_page_name(void) {
    return panel_page_name(s_current_page);
}

/* ---- Top bar ------------------------------------------------------------- */

/* A chip is a quiet field: a muted symbol and the value, tinted in the state
 * colour; a neutral reading keeps the plain field. */
static lv_obj_t *create_measurement_chip(lv_obj_t *parent, size_t index) {
    lv_obj_t *chip = lv_obj_create(parent);
    lv_obj_remove_style_all(chip);
    lv_obj_set_size(chip, UI_CHIP_WIDTH, UI_CHIP_HEIGHT);
    lv_obj_set_style_pad_hor(chip, UI_CHIP_PAD, 0);
    lv_obj_set_style_bg_color(chip, lv_color_hex(UI_COLOR_CONTROL), 0);
    lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(chip, 1, 0);
    lv_obj_set_style_border_color(chip, lv_color_hex(UI_COLOR_BORDER), 0);
    lv_obj_set_style_radius(chip, 6, 0);
    lv_obj_set_scrollable(chip, false);
    lv_obj_set_layout(chip, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(chip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(chip, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(chip, 6, 0);
    const int column = (int) (index % 2), row = (int) (index / 2);
    lv_obj_set_pos(chip, UI_CHIP_GRID_LEFT + column * (UI_CHIP_WIDTH + UI_CHIP_GAP_X),
                   (UI_TOP_BAR_HEIGHT - 2 * UI_CHIP_HEIGHT - UI_CHIP_GAP_Y) / 2 + row * (UI_CHIP_HEIGHT + UI_CHIP_GAP_Y));

    lv_obj_t *icon = lv_label_create(chip);
    lv_label_set_text(icon, "");
    lv_obj_set_style_text_font(icon, font_chip_symbols_14(), 0);
    lv_obj_set_style_text_color(icon, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
    lv_obj_set_width(icon, 18);  /* Glyphs differ in width; a fixed slot lines the values up. */
    lv_obj_set_style_text_align(icon, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_hidden(icon, true);

    lv_obj_t *label = lv_label_create(chip);
    lv_label_set_text(label, "--");
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(label, 1);  /* Takes the rest of the field; long values end in "...". */
    lv_obj_set_style_text_font(label, font_ui_14(), 0);
    lv_obj_set_height(label, lv_font_get_line_height(font_ui_14()));  /* One line; overflow ends in "...". */
    lv_obj_set_style_text_color(label, lv_color_hex(UI_COLOR_TEXT), 0);

    s_measurement_chip_icons[index] = icon;
    s_measurement_chip_labels[index] = label;
    return chip;
}

static bool string_equals_ci(const char *a, const char *b) {
    if (a == NULL || b == NULL) return false;
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char) *a) != tolower((unsigned char) *b)) return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static bool parse_hex_color(const char *text, lv_color_t *out) {
    if (text == NULL || out == NULL || text[0] != '#' || strlen(text) != 7) return false;
    int digits[6];
    for (int i = 0; i < 6; ++i) {
        digits[i] = hex_value(text[i + 1]);
        if (digits[i] < 0) return false;
    }
    *out = lv_color_make((uint8_t) ((digits[0] << 4) | digits[1]), (uint8_t) ((digits[2] << 4) | digits[3]),
                         (uint8_t) ((digits[4] << 4) | digits[5]));
    return true;
}

static lv_color_t measurement_chip_color_from_text(const char *color_text) {
    lv_color_t parsed;
    if (parse_hex_color(color_text, &parsed)) return parsed;
    if (string_equals_ci(color_text, "ok") || string_equals_ci(color_text, "green")) return lv_color_hex(UI_COLOR_OK);
    if (string_equals_ci(color_text, "warn") || string_equals_ci(color_text, "warning") ||
        string_equals_ci(color_text, "amber") || string_equals_ci(color_text, "yellow")) return lv_color_hex(UI_COLOR_WARN);
    if (string_equals_ci(color_text, "alert") || string_equals_ci(color_text, "alarm") ||
        string_equals_ci(color_text, "red") || string_equals_ci(color_text, "error")) return lv_color_hex(UI_COLOR_ALERT);
    if (string_equals_ci(color_text, "blue")) return lv_color_hex(0x2D7FB8);
    return lv_color_hex(0x171B21);
}

/* Named states use the bright link colours, mixed into the dark surface for
 * the tint; custom #RRGGBB colours are used as given. */
static lv_color_t measurement_chip_tint(const char *color_text) {
    if (string_equals_ci(color_text, "ok") || string_equals_ci(color_text, "green")) return lv_color_hex(0x4FBF6A);
    if (string_equals_ci(color_text, "warn") || string_equals_ci(color_text, "warning") ||
        string_equals_ci(color_text, "amber") || string_equals_ci(color_text, "yellow")) return lv_color_hex(0xE8B860);
    if (string_equals_ci(color_text, "alert") || string_equals_ci(color_text, "alarm") ||
        string_equals_ci(color_text, "red") || string_equals_ci(color_text, "error")) return lv_color_hex(0xF07A85);
    if (string_equals_ci(color_text, "blue")) return lv_color_hex(UI_COLOR_ACCENT);
    return measurement_chip_color_from_text(color_text);
}

static esp_err_t set_measurement_chip_color_locked(size_t index, const char *color_text) {
    if (index >= UI_MAX_MEASUREMENT_CHIPS || color_text == NULL) return ESP_ERR_INVALID_ARG;
    lv_obj_t *chip = s_measurement_chips[index];
    if (chip == NULL) return ESP_ERR_INVALID_STATE;
    if (string_equals_ci(color_text, "neutral") || color_text[0] == '\0') {
        lv_obj_set_style_bg_color(chip, lv_color_hex(UI_COLOR_CONTROL), 0);
        lv_obj_set_style_border_color(chip, lv_color_hex(UI_COLOR_BORDER), 0);
        return ESP_OK;
    }
    /* A faint fill and a stronger border of the state colour keep the white
     * value readable while the whole field shows the state. */
    const lv_color_t tint = measurement_chip_tint(color_text), surface = lv_color_hex(UI_COLOR_SURFACE);
    lv_obj_set_style_bg_color(chip, lv_color_mix(tint, surface, LV_OPA_20), 0);
    lv_obj_set_style_border_color(chip, lv_color_mix(tint, surface, LV_OPA_40), 0);
    return ESP_OK;
}

static ui_link_state_t link_state_from_text(const char *state_text) {
    if (state_text == NULL) return UI_LINK_CONNECTING;
    if (strstr(state_text, "ok") != NULL || strstr(state_text, "online") != NULL) return UI_LINK_OK;
    if (strstr(state_text, "...") != NULL || strstr(state_text, "connecting") != NULL) return UI_LINK_CONNECTING;
    return UI_LINK_FAILED;
}

/* Connection problems replace the date with words and an icon, so the state
 * is not conveyed by colour alone. Healthy links show nothing. */
static uint32_t link_color(ui_link_state_t state) {
    return state == UI_LINK_OK ? 0x4FBF6A : state == UI_LINK_CONNECTING ? 0xE8B860 : 0xF07A85;
}

static void render_link_status_locked(void) {
    /* Short enough for the space left of the chips (at most about 125 px in
     * the 14 px font, symbol included), so a message stays on one line. */
    static const char *const connecting[UI_LINK_COUNT] = {"Joining Wi-Fi", "Linking MQTT", "Waiting for HA"};
    static const char *const offline[UI_LINK_COUNT] = {"Wi-Fi offline", "MQTT offline", "HA offline"};
    lv_obj_set_style_text_color(s_wifi_icon, lv_color_hex(link_color(s_link_states[UI_LINK_WIFI])), 0);
    lv_obj_invalidate(s_wifi_icon);
    /* Home Assistant is reached through MQTT, so the home symbol shows the
     * broker's state until it is up, then Home Assistant's. */
    const ui_link_state_t home = s_link_states[UI_LINK_MQTT] != UI_LINK_OK ? s_link_states[UI_LINK_MQTT]
                                                                          : s_link_states[UI_LINK_HA];
    lv_obj_set_style_text_color(s_home_icon, lv_color_hex(link_color(home)), 0);
    /* Links depend on each other in this order, so the first unhealthy one
     * explains the rest: HA is necessarily unreachable while MQTT is down. */
    int worst = -1;
    for (int link = 0; link < UI_LINK_COUNT && worst < 0; ++link)
        if (s_link_states[link] != UI_LINK_OK) worst = link;
    if (worst < 0) {
        lv_obj_set_hidden(s_link_label, true);
        lv_obj_set_hidden(s_date_label, false);
        return;
    }
    const bool failed = s_link_states[worst] == UI_LINK_FAILED;
    lv_label_set_text_fmt(s_link_label, "%s %s", failed ? LV_SYMBOL_WARNING : LV_SYMBOL_REFRESH,
                          failed ? offline[worst] : connecting[worst]);
    lv_obj_set_style_text_color(s_link_label, lv_color_hex(link_color(s_link_states[worst])), 0);
    lv_obj_set_hidden(s_link_label, false);
    lv_obj_set_hidden(s_date_label, true);
}

/* Signal arcs from the received strength, in the bands phones commonly use:
 * three from -60 dBm, two from -70, one from -80, none (only the dot) below. */
static int wifi_level_from_rssi(int rssi) {
    return rssi >= -60 ? 3 : rssi >= -70 ? 2 : rssi >= -80 ? 1 : 0;
}

/* Draws the Wi-Fi fan: a dot and three arcs. While the link is up, arcs above
 * the signal level are muted; otherwise the whole icon takes the link colour. */
static void wifi_icon_draw_cb(lv_event_t *event) {
    lv_obj_t *icon = lv_event_get_target_obj(event);
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t area;
    lv_obj_get_coords(icon, &area);
    const lv_color_t lit = lv_obj_get_style_text_color(icon, 0);
    const lv_color_t dim = lv_color_hex(0x4A525C);
    const bool connected = s_link_states[UI_LINK_WIFI] == UI_LINK_OK && s_wifi_level >= 0;
    const lv_point_t centre = {(area.x1 + area.x2 + 1) / 2, area.y2 - 1};

    lv_draw_rect_dsc_t dot;
    lv_draw_rect_dsc_init(&dot);
    dot.bg_color = lit;
    dot.radius = LV_RADIUS_CIRCLE;
    const lv_area_t dot_area = {centre.x - 2, centre.y - 2, centre.x + 1, centre.y + 1};
    lv_draw_rect(layer, &dot, &dot_area);

    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.center = centre;
    arc.width = 2;
    arc.rounded = 1;
    arc.start_angle = 225;
    arc.end_angle = 315;
    for (int i = 0; i < 3; ++i) {
        arc.radius = (uint16_t) (6 + 4 * i);
        arc.color = !connected || i < s_wifi_level ? lit : dim;
        lv_draw_arc(layer, &arc);
    }
}

static void refresh_wifi_level_locked(void) {
    int level = -1;
    wifi_ap_record_t ap_info = {0};
    if (s_link_states[UI_LINK_WIFI] == UI_LINK_OK && esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK)
        level = wifi_level_from_rssi(ap_info.rssi);
    if (level != s_wifi_level) {
        s_wifi_level = level;
        lv_obj_invalidate(s_wifi_icon);
    }
}

/* Also notices a lost or restored access point while running, because the
 * application reports Wi-Fi only once, at startup. */
static void wifi_level_timer_cb(lv_timer_t *timer) {
    (void) timer;
    static bool lost;
    wifi_ap_record_t ap_info = {0};
    const bool associated = esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK;
    if (s_link_states[UI_LINK_WIFI] == UI_LINK_OK ? !associated : lost && associated) {
        lost = !associated;
        s_link_states[UI_LINK_WIFI] = associated ? UI_LINK_OK : UI_LINK_CONNECTING;
        render_link_status_locked();
    }
    refresh_wifi_level_locked();
}

static esp_err_t set_link_state(int link, const char *state_text) {
    if (state_text == NULL) return ESP_ERR_INVALID_ARG;
    if (!lvgl_port_lock(0)) return ESP_FAIL;
    s_link_states[link] = link_state_from_text(state_text);
    render_link_status_locked();
    if (link == UI_LINK_WIFI) {
        lv_obj_invalidate(s_wifi_icon);
        refresh_wifi_level_locked();
    }
    lvgl_port_unlock();
    return ESP_OK;
}

static void create_top_bar(lv_obj_t *screen) {
    lv_obj_t *bar = lv_obj_create(screen);
    style_attached(bar, UI_COLOR_SURFACE);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, 0);
    ui_glass_apply(bar, &UI_GLASS_BAR_TOP);
    lv_obj_set_size(bar, UI_SCREEN_SIZE, UI_TOP_BAR_HEIGHT);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(bar, 1, 0);
    lv_obj_set_style_border_color(bar, lv_color_hex(UI_COLOR_BORDER), 0);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_scrollable(bar, false);

    s_clock_label = lv_label_create(bar);
    lv_label_set_text(s_clock_label, "--:--");
    lv_obj_set_style_text_font(s_clock_label, font_time(), 0);
    lv_obj_set_style_text_color(s_clock_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_align(s_clock_label, LV_ALIGN_TOP_LEFT, UI_BAR_INSET, 3);

    s_date_label = lv_label_create(bar);
    lv_label_set_text(s_date_label, "");
    lv_obj_set_style_text_font(s_date_label, font_ui_16(), 0);
    lv_obj_set_style_text_color(s_date_label, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
    lv_obj_align(s_date_label, LV_ALIGN_TOP_LEFT, UI_BAR_INSET, 37);

    s_link_label = lv_label_create(bar);
    lv_obj_set_style_text_font(s_link_label, font_symbols_14(), 0);
    lv_label_set_long_mode(s_link_label, LV_LABEL_LONG_DOT);
    lv_obj_set_size(s_link_label, UI_CHIP_GRID_LEFT - 2 * UI_BAR_INSET, lv_font_get_line_height(font_symbols_14()));
    lv_obj_align(s_link_label, LV_ALIGN_TOP_LEFT, UI_BAR_INSET, 41);
    /* Wi-Fi, MQTT and HA stand in a column at the right edge; the message in
     * place of the date names a problem in words. */
    lv_obj_t *link_row = lv_obj_create(bar);
    lv_obj_remove_style_all(link_row);
    lv_obj_set_size(link_row, UI_LINK_COLUMN_WIDTH, UI_TOP_BAR_HEIGHT - 2 * UI_LINK_ICON_INSET);
    lv_obj_set_layout(link_row, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(link_row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(link_row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    /* Glyph boxes carry about 4 px of space, so this puts the visible icons
     * at the same 8 px inset as the clock. */
    lv_obj_align(link_row, LV_ALIGN_TOP_RIGHT, -(UI_BAR_INSET - UI_LINK_ICON_INSET), UI_LINK_ICON_INSET);
    lv_obj_set_scrollable(link_row, false);
    for (int link = 0; link < UI_LINK_COUNT; ++link) s_link_states[link] = UI_LINK_CONNECTING;
    /* Wi-Fi is drawn rather than a glyph, so the arcs can show the signal. */
    s_wifi_icon = lv_obj_create(link_row);
    lv_obj_remove_style_all(s_wifi_icon);
    lv_obj_set_size(s_wifi_icon, 22, 16);
    lv_obj_set_clickable(s_wifi_icon, false);
    lv_obj_add_event_cb(s_wifi_icon, wifi_icon_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    s_home_icon = lv_label_create(link_row);
    lv_label_set_text(s_home_icon, LV_SYMBOL_HOME);
    lv_obj_set_style_text_font(s_home_icon, font_symbols_14(), 0);
    render_link_status_locked();

    for (size_t i = 0; i < UI_MAX_MEASUREMENT_CHIPS; ++i) {
        s_measurement_chips[i] = create_measurement_chip(bar, i);
        set_measurement_chip_color_locked(i, "neutral");
        lv_obj_set_hidden(s_measurement_chips[i], true);
    }
}

/* ---- Media page ---------------------------------------------------------- */

static esp_err_t publish_media_command(const char *command) {
    static const char *const names[] = {"previous", "play_pause", "next", "power_off", "volume_down", "volume_up"};
    for (size_t i = 0; i < 6; ++i) if (strcmp(command, names[i]) == 0)
        return ui_actions_emit((ui_action_t){UI_ACTION_PREVIOUS + i, 0});
    return ESP_ERR_INVALID_ARG;
}

static void media_control_event_cb(lv_event_t *event) {
    const char *command = lv_event_get_user_data(event);
    const lv_event_code_t code = lv_event_get_code(event);
    if ((code == LV_EVENT_CLICKED || code == LV_EVENT_LONG_PRESSED_REPEAT) && publish_media_command(command) != ESP_OK) {
        ESP_LOGW(TAG, "Media command publish failed");
    }
}

static void media_volume_event_cb(lv_event_t *event) {
    if (lv_event_get_code(event) == LV_EVENT_RELEASED &&
        ui_actions_emit((ui_action_t){UI_ACTION_VOLUME, (int) lv_slider_get_value(lv_event_get_target(event))}) != ESP_OK) {
        ESP_LOGW(TAG, "Media volume publish failed");
    }
}

static void media_browse_open_event_cb(lv_event_t *event) {
    const media_browser_section_t *section = lv_event_get_user_data(event);
    media_browser_open(s_media_browser, section != NULL ? *section : MEDIA_BROWSER_LIBRARY);
}

static lv_obj_t *create_icon_button(lv_obj_t *parent, const char *icon, int32_t width, int32_t height,
                                    void *user_data, lv_event_cb_t callback, bool flat) {
    lv_obj_t *button = lv_button_create(parent);
    if (flat) style_flat_button(button);
    else style_button(button);
    lv_obj_set_size(button, width, height);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, user_data);
    lv_obj_t *label = create_icon_label(button, icon, UI_COLOR_TEXT);
    lv_obj_center(label);
    return button;
}

/* Accent-tinted glass for the transport row; play/pause is the strongest. */
static void tint_transport_button(lv_obj_t *button, lv_opa_t opa) {
    lv_obj_set_style_bg_color(button, lv_color_hex(UI_COLOR_ACCENT_FILL), 0);
    lv_obj_set_style_bg_opa(button, opa, 0);
}

static lv_obj_t *create_media_row(int32_t width, int32_t y) {
    lv_obj_t *row = lv_obj_create(s_media_page);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, width, UI_MEDIA_ROW);
    lv_obj_set_layout(row, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, UI_MEDIA_GAP, 0);
    lv_obj_set_scrollable(row, false);
    lv_obj_align(row, LV_ALIGN_BOTTOM_LEFT, 0, y);
    return row;
}

static void create_media_page(void) {
    s_media_page = lv_obj_create(s_main_area);
    style_attached(s_media_page, UI_COLOR_SURFACE_ALT);
    lv_obj_set_style_bg_opa(s_media_page, LV_OPA_TRANSP, 0);
    lv_obj_set_size(s_media_page, UI_CONTENT_WIDTH, UI_CONTENT_HEIGHT);
    lv_obj_set_style_pad_all(s_media_page, UI_MEDIA_PAD, 0);
    lv_obj_set_scrollable(s_media_page, false);
    s_media_widget = media_widget_create(s_media_page);

    /* Two rows of equal buttons at the bottom: transport (accent-tinted) and,
     * above it, favourites and library. The cover card and a vertical volume
     * control share the space above (see place_media_row_locked). */
    const int32_t inner = UI_CONTENT_WIDTH - 2 * UI_MEDIA_PAD;
    lv_obj_t *transport = create_media_row(inner, 0);
    static const char *const transport_icons[] = {UI_ICON_PREVIOUS, UI_ICON_PLAY, UI_ICON_NEXT};
    static const char *const transport_commands[] = {"previous", "play_pause", "next"};
    for (size_t i = 0; i < 3; ++i) {
        lv_obj_t *button = create_icon_button(transport, transport_icons[i], 0, UI_MEDIA_ROW,
                                              (void *) transport_commands[i], media_control_event_cb, false);
        lv_obj_set_flex_grow(button, 1);
        tint_transport_button(button, i == 1 ? LV_OPA_70 : LV_OPA_30);
        if (i == 1) {
            lv_obj_set_style_border_color(button, lv_color_hex(UI_COLOR_ACCENT), 0);
            s_media_play_label = lv_obj_get_child(button, 0);
            media_widget_set_play_label(s_media_widget, s_media_play_label);
        }
    }
    s_media_power_button = create_icon_button(transport, UI_ICON_POWER, UI_MEDIA_ROW, UI_MEDIA_ROW,
                                              "power_off", media_control_event_cb, false);
    tint_transport_button(s_media_power_button, LV_OPA_30);
    lv_obj_set_hidden(s_media_power_button, true);

    /* The player's own favourites and its library, opened in the browser. */
    lv_obj_t *browse = create_media_row(inner, -(UI_MEDIA_ROW + UI_MEDIA_GAP));
    static const media_browser_section_t sections[] = {MEDIA_BROWSER_FAVORITES, MEDIA_BROWSER_LIBRARY};
    static const char *const icons[] = {UI_ICON_STAR, UI_ICON_PLAYLIST};
    static const char *const texts[] = {"Favourites", "Library"};
    for (size_t i = 0; i < 2; ++i) {
        lv_obj_t *button = lv_button_create(browse);
        style_button(button);
        lv_obj_set_size(button, 0, UI_MEDIA_ROW);
        lv_obj_set_flex_grow(button, 1);
        lv_obj_set_layout(button, LV_LAYOUT_FLEX);
        lv_obj_set_flex_align(button, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(button, 8, 0);
        lv_obj_add_event_cb(button, media_browse_open_event_cb, LV_EVENT_CLICKED, (void *) &sections[i]);
        create_icon_label(button, icons[i], UI_COLOR_TEXT);
        lv_obj_t *label = lv_label_create(button);
        lv_label_set_text(label, texts[i]);
        lv_obj_set_style_text_font(label, font_ui_16(), 0);
        lv_obj_set_style_text_color(label, lv_color_hex(UI_COLOR_TEXT), 0);
    }

    /* Vertical volume beside the cover card: tap or hold + and -, or drag. */
    s_media_volume_column = lv_obj_create(s_media_page);
    lv_obj_remove_style_all(s_media_volume_column);
    lv_obj_set_width(s_media_volume_column, MEDIA_WIDGET_SIDE_RESERVE - UI_MEDIA_GAP);
    lv_obj_set_scrollable(s_media_volume_column, false);
    lv_obj_align(s_media_volume_column, LV_ALIGN_TOP_RIGHT, 0, 0);
    const int32_t column = MEDIA_WIDGET_SIDE_RESERVE - UI_MEDIA_GAP;
    lv_obj_t *volume_up = create_icon_button(s_media_volume_column, UI_ICON_VOLUME_UP, column, UI_TOUCH_TARGET - 12, "volume_up", media_control_event_cb, true);
    lv_obj_add_event_cb(volume_up, media_control_event_cb, LV_EVENT_LONG_PRESSED_REPEAT, "volume_up");
    lv_obj_align(volume_up, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_t *volume_down = create_icon_button(s_media_volume_column, UI_ICON_VOLUME_DOWN, column, UI_TOUCH_TARGET - 12, "volume_down", media_control_event_cb, true);
    lv_obj_add_event_cb(volume_down, media_control_event_cb, LV_EVENT_LONG_PRESSED_REPEAT, "volume_down");
    lv_obj_align(volume_down, LV_ALIGN_BOTTOM_MID, 0, 0);

    s_media_volume_slider = lv_slider_create(s_media_volume_column);
    lv_slider_set_range(s_media_volume_slider, 0, 100);
    lv_slider_set_value(s_media_volume_slider, 50, LV_ANIM_OFF);
    lv_obj_set_ext_click_area(s_media_volume_slider, 16);
    /* Dragging the slider must not be taken for a page swipe. */
    lv_obj_set_gesture_bubble(s_media_volume_slider, false);
    lv_obj_set_style_bg_color(s_media_volume_slider, lv_color_hex(0x1B3E57), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_media_volume_slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_media_volume_slider, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_media_volume_slider, lv_color_hex(UI_COLOR_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_media_volume_slider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_media_volume_slider, 4, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_media_volume_slider, lv_color_hex(UI_COLOR_TEXT), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s_media_volume_slider, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_radius(s_media_volume_slider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_media_volume_slider, 8, LV_PART_KNOB);
    lv_obj_set_style_border_color(s_media_volume_slider, lv_color_hex(UI_COLOR_ACCENT), LV_PART_KNOB);
    lv_obj_set_style_border_width(s_media_volume_slider, 2, LV_PART_KNOB);
    lv_obj_add_event_cb(s_media_volume_slider, media_volume_event_cb, LV_EVENT_RELEASED, NULL);
}

/* The cover card and volume take the space above the two button rows, which
 * grows when the footer is hidden; the card is centred in it. */
static void place_media_row_locked(int32_t page_height) {
    const int32_t area = page_height - 2 * UI_MEDIA_PAD - 2 * (UI_MEDIA_ROW + UI_MEDIA_GAP);
    media_widget_set_top(s_media_widget, LV_MAX(0, (area - MEDIA_ARTWORK_SIZE) / 2));
    if (s_media_volume_column == NULL) return;
    lv_obj_set_height(s_media_volume_column, area);
    /* Between the + and - buttons, with room for the knob at both ends. */
    const int32_t track = area - 2 * (UI_TOUCH_TARGET - 12) - 2 * 18;
    lv_obj_set_size(s_media_volume_slider, 8, LV_MAX(24, track));
    lv_obj_center(s_media_volume_slider);
}

/* ---- About page ---------------------------------------------------------- */

static const char *reset_reason_name(esp_reset_reason_t reason) {
    switch (reason) {
        case ESP_RST_POWERON: return "power_on";
        case ESP_RST_EXT: return "external";
        case ESP_RST_SW: return "software";
        case ESP_RST_PANIC: return "panic";
        case ESP_RST_INT_WDT: return "interrupt_watchdog";
        case ESP_RST_TASK_WDT: return "task_watchdog";
        case ESP_RST_WDT: return "watchdog";
        case ESP_RST_DEEPSLEEP: return "deep_sleep";
        case ESP_RST_BROWNOUT: return "brownout";
        case ESP_RST_SDIO: return "sdio";
        default: return "unknown";
    }
}

static void format_ipv6_address(const esp_ip6_addr_t *address, char *output, size_t output_size) {
    if (address == NULL || output == NULL || output_size == 0) return;
    snprintf(output, output_size, IPV6STR, IPV62STR(*address));
}

static const char *configuration_state(const char *value, const char *placeholder) {
    return value != NULL && value[0] != '\0' &&
                   (placeholder == NULL || strcmp(value, placeholder) != 0)
               ? "configured"
               : "not configured";
}

static lv_obj_t *create_about_section(lv_obj_t *parent, const char *title) {
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, title);
    lv_obj_set_style_text_font(label, font_ui_16(), 0);
    lv_obj_set_style_text_color(label, lv_color_hex(UI_COLOR_ACCENT), 0);
    lv_obj_set_style_pad_top(label, 8, 0);
    return label;
}

/* A section with its rows in one object, to show and hide them together. */
static lv_obj_t *create_about_group(lv_obj_t *parent, const char *title) {
    lv_obj_t *group = lv_obj_create(parent);
    lv_obj_remove_style_all(group);
    lv_obj_set_size(group, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_layout(group, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(group, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(group, 3, 0);
    lv_obj_set_scrollable(group, false);
    create_about_section(group, title);
    return group;
}

static lv_obj_t *create_about_row(lv_obj_t *parent, const char *key) {
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_scrollable(row, false);
    lv_obj_t *key_label = lv_label_create(row);
    lv_label_set_text(key_label, key);
    lv_obj_set_width(key_label, 132);
    lv_obj_set_style_text_font(key_label, font_ui_14(), 0);
    lv_obj_set_style_text_color(key_label, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
    lv_obj_t *value = lv_label_create(row);
    lv_label_set_text(value, "");
    lv_obj_set_width(value, LV_PCT(100));
    lv_obj_set_style_pad_left(value, 136, 0);
    lv_label_set_long_mode(value, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(value, font_ui_14(), 0);
    lv_obj_set_style_text_color(value, lv_color_hex(UI_COLOR_TEXT), 0);
    return value;
}

static void create_about_page(void) {
    s_about_page = lv_obj_create(s_main_area);
    style_attached(s_about_page, UI_COLOR_SURFACE_ALT);
    lv_obj_set_style_bg_opa(s_about_page, LV_OPA_TRANSP, 0);
    lv_obj_set_size(s_about_page, UI_CONTENT_WIDTH, UI_CONTENT_HEIGHT);
    lv_obj_set_style_pad_all(s_about_page, UI_CONTENT_PAD, 0);
    lv_obj_set_style_pad_top(s_about_page, 4, 0);
    lv_obj_set_style_pad_row(s_about_page, 3, 0);
    lv_obj_set_layout(s_about_page, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(s_about_page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_about_page, LV_DIR_VER);
    style_scrollbar(s_about_page);

    /* The setup access point section comes first while it is active. */
    s_about_ap_section = create_about_group(s_about_page, "Setup access point");
    s_about_qr = lv_qrcode_create(s_about_ap_section);
    if (s_about_qr != NULL) lv_qrcode_set_size(s_about_qr, 128);
    s_about_values[ABOUT_AP_SSID] = create_about_row(s_about_ap_section, "SSID");
    s_about_values[ABOUT_AP_PASSWORD] = create_about_row(s_about_ap_section, "Password");
    s_about_values[ABOUT_AP_PORTAL] = create_about_row(s_about_ap_section, "Portal");
    lv_label_set_text(s_about_values[ABOUT_AP_PORTAL], "192.168.4.1");
    lv_obj_set_hidden(s_about_ap_section, true);

    static const struct { about_row_t row; const char *key; } system_rows[] = {
        {ABOUT_NAME, "Panel"}, {ABOUT_FIRMWARE, "Firmware"}, {ABOUT_BUILD, "Build"},
        {ABOUT_CONTRACT, "MQTT contract"}, {ABOUT_MODEL, "Model"}, {ABOUT_UPTIME, "Uptime"},
        {ABOUT_RESET, "Reset"},
    };
    static const struct { about_row_t row; const char *key; } network_rows[] = {
        {ABOUT_HOSTNAME, "Hostname"}, {ABOUT_IPV4, "IPv4"}, {ABOUT_IPV6, "IPv6"}, {ABOUT_IPV6_LL, "IPv6 LL"},
        {ABOUT_MAC, "MAC"}, {ABOUT_WIFI, "Wi-Fi"}, {ABOUT_WIFI_CREDENTIALS, "Wi-Fi credentials"},
        {ABOUT_MQTT, "MQTT"},
    };
    create_about_section(s_about_page, "System");
    for (size_t i = 0; i < sizeof(system_rows) / sizeof(system_rows[0]); ++i)
        s_about_values[system_rows[i].row] = create_about_row(s_about_page, system_rows[i].key);
    create_about_section(s_about_page, "Network");
    for (size_t i = 0; i < sizeof(network_rows) / sizeof(network_rows[0]); ++i)
        s_about_values[network_rows[i].row] = create_about_row(s_about_page, network_rows[i].key);
    create_about_section(s_about_page, "Network time");
    s_about_values[ABOUT_TIME] = create_about_row(s_about_page, "Time (UTC)");
    s_about_values[ABOUT_TIME_SERVER] = create_about_row(s_about_page, "Server");
    s_about_values[ABOUT_TIME_SYNC] = create_about_row(s_about_page, "Last update");
    s_about_tunnel_section = create_about_group(s_about_page, "WireGuard");
    s_about_values[ABOUT_TUNNEL] = create_about_row(s_about_tunnel_section, "Tunnel");
    s_about_values[ABOUT_TUNNEL_ADDRESS] = create_about_row(s_about_tunnel_section, "Address");
    s_about_values[ABOUT_TUNNEL_SERVER] = create_about_row(s_about_tunnel_section, "Server");
    s_about_values[ABOUT_TUNNEL_HANDSHAKE] = create_about_row(s_about_tunnel_section, "Last handshake");
    lv_obj_set_hidden(s_about_tunnel_section, true);
}

static void set_about_value(about_row_t row, const char *text) {
    if (s_about_values[row] != NULL && strcmp(lv_label_get_text(s_about_values[row]), text) != 0)
        lv_label_set_text(s_about_values[row], text);
}

static void format_age(int age_s, char *text, size_t size) {
    if (age_s < 0) snprintf(text, size, "none yet");
    else if (age_s < 60) snprintf(text, size, "%d s ago", age_s);
    else snprintf(text, size, "%d min ago", age_s / 60);
}

static void refresh_about_time(void) {
    network_time_status_t status;
    network_time_get_status(&status);
    char now_text[24] = "not set", age[32];
    if (status.valid) {
        const time_t now = time(NULL);
        struct tm utc;
        gmtime_r(&now, &utc);
        strftime(now_text, sizeof(now_text), "%Y-%m-%d %H:%M", &utc);
    }
    format_age(status.sync_age_s, age, sizeof(age));
    set_about_value(ABOUT_TIME, now_text);
    set_about_value(ABOUT_TIME_SERVER, status.server[0] ? status.server : "none yet");
    set_about_value(ABOUT_TIME_SYNC, age);
}

static void refresh_about_tunnel(void) {
    static const char *const states[] = {"off", "not used on this network", "waiting for the time", "connecting", "connected", "failed"};
    tunnel_status_t tunnel;
    tunnel_get_status(&tunnel);
    lv_obj_set_hidden(s_about_tunnel_section, tunnel.state == TUNNEL_OFF);
    if (tunnel.state == TUNNEL_OFF) return;
    char handshake[32];
    format_age(tunnel.handshake_age_s, handshake, sizeof(handshake));
    set_about_value(ABOUT_TUNNEL, states[tunnel.state]);
    set_about_value(ABOUT_TUNNEL_ADDRESS, tunnel.address);
    set_about_value(ABOUT_TUNNEL_SERVER, tunnel.server);
    set_about_value(ABOUT_TUNNEL_HANDSHAKE, handshake);
}

static void refresh_about_page(void) {
    if (s_about_page == NULL) return;
    refresh_about_time();
    refresh_about_tunnel();

    char mac_text[18] = "unknown";
    uint8_t mac[6] = {0};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
        snprintf(mac_text, sizeof(mac_text), "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }

    char ipv4_text[16] = "unavailable";
    char ipv6_global_text[40] = "unavailable";
    char ipv6_linklocal_text[40] = "unavailable";
    char wifi_text[64] = "unavailable";
    char hostname_text[64] = "unavailable";
    const app_config_t *config = app_config_get();
    const bool ap_active = wifi_manager_ap_active();
    if (ap_active) {
        char ap_ssid[33], ap_password[65];
        if (wifi_manager_get_ap_credentials(ap_ssid, sizeof(ap_ssid), ap_password, sizeof(ap_password)) == ESP_OK) {
            set_about_value(ABOUT_AP_SSID, ap_ssid);
            set_about_value(ABOUT_AP_PASSWORD, ap_password);
            if (s_about_qr != NULL && !s_about_qr_ap_active) {
                char qr_data[140];
                snprintf(qr_data, sizeof(qr_data), "WIFI:T:WPA;S:%s;P:%s;;", ap_ssid, ap_password);
                lv_qrcode_update(s_about_qr, qr_data, strlen(qr_data));
            }
            lv_obj_set_hidden(s_about_ap_section, false);
        }
    } else if (s_about_qr_ap_active) {
        lv_obj_set_hidden(s_about_ap_section, true);
    }
    s_about_qr_ap_active = ap_active;
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif != NULL) {
        esp_netif_ip_info_t ip_info = {0};
        if (esp_netif_get_ip_info(netif, &ip_info) == ESP_OK && ip_info.ip.addr != 0) {
            esp_ip4addr_ntoa(&ip_info.ip, ipv4_text, sizeof(ipv4_text));
        }
        const char *hostname = NULL;
        if (esp_netif_get_hostname(netif, &hostname) == ESP_OK && hostname != NULL && hostname[0] != '\0') {
            snprintf(hostname_text, sizeof(hostname_text), "%s", hostname);
        }
        esp_ip6_addr_t ipv6 = {0};
        if (network_get_ip6_address(netif, &ipv6) == ESP_OK) {
            format_ipv6_address(&ipv6, ipv6_global_text, sizeof(ipv6_global_text));
        }
        if (esp_netif_get_ip6_linklocal(netif, &ipv6) == ESP_OK) {
            format_ipv6_address(&ipv6, ipv6_linklocal_text, sizeof(ipv6_linklocal_text));
        }
        wifi_ap_record_t ap_info = {0};
        if (esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK) {
            snprintf(wifi_text, sizeof(wifi_text), "%s (%d dBm, ch %u)",
                     (const char *) ap_info.ssid, ap_info.rssi, ap_info.primary);
        }
    }

    const uint64_t uptime_s = (uint64_t) (esp_timer_get_time() / 1000000LL);
    char uptime_text[32];
    snprintf(uptime_text, sizeof(uptime_text), "%ud %02u:%02u:%02u", (unsigned) (uptime_s / 86400U),
             (unsigned) ((uptime_s / 3600U) % 24U), (unsigned) ((uptime_s / 60U) % 60U), (unsigned) (uptime_s % 60U));
    /* Abbreviate the commit like Git does, but keep a "-dirty" marker; MQTT reports the full hash. */
    static const char build_id[] = APP_BUILD_ID;
    char build_text[16];
    snprintf(build_text, sizeof(build_text), "%.7s%s", build_id, build_id + strcspn(build_id, "-"));
    set_about_value(ABOUT_NAME, s_panel_name[0] ? s_panel_name : "unnamed");
    set_about_value(ABOUT_FIRMWARE, APP_FW_VERSION);
    set_about_value(ABOUT_BUILD, build_text);
    set_about_value(ABOUT_CONTRACT, APP_CONTRACT_VERSION);
    set_about_value(ABOUT_MODEL, APP_DEVICE_MODEL);
    set_about_value(ABOUT_UPTIME, uptime_text);
    set_about_value(ABOUT_RESET, reset_reason_name(esp_reset_reason()));
    set_about_value(ABOUT_HOSTNAME, hostname_text);
    set_about_value(ABOUT_IPV4, ipv4_text);
    set_about_value(ABOUT_IPV6, ipv6_global_text);
    set_about_value(ABOUT_IPV6_LL, ipv6_linklocal_text);
    set_about_value(ABOUT_MAC, mac_text);
    set_about_value(ABOUT_WIFI, wifi_text);
    set_about_value(ABOUT_WIFI_CREDENTIALS, app_config_get_networks()->count > 0 ? "configured" : "not configured");
    set_about_value(ABOUT_MQTT, configuration_state(config->mqtt_uri, "mqtts://YOUR_MQTT_BROKER"));
}

static void about_refresh_timer_cb(lv_timer_t *timer) {
    LV_UNUSED(timer);
    refresh_about_page();
}

/* ---- Pages, tabs and footer --------------------------------------------- */

static void show_page_locked(panel_page_id_t id) {
    for (size_t i = 0; i < PANEL_PAGE_COUNT; ++i) {
        lv_obj_set_hidden(s_pages[i], i != (size_t)id);
    }
    s_current_page = id;
    char page_topic[APP_TOPIC_MAX_LEN + 16];
    snprintf(page_topic, sizeof(page_topic), "%s/state/page", app_config_get()->base_topic);
    if (mqtt_app_client() != NULL) (void)mqtt_app_publish_async(page_topic, panel_page_name(id), true);
    for (size_t i = 0; i < PANEL_MAX_PAGES; ++i) {
        if (s_page_nav_buttons[i] == NULL) continue;
        const bool active = s_page_nav_targets[i] == id;
        if (active) lv_obj_add_state(s_page_nav_buttons[i], LV_STATE_CHECKED);
        else lv_obj_clear_state(s_page_nav_buttons[i], LV_STATE_CHECKED);
        lv_obj_set_style_text_color(s_page_nav_labels[i], lv_color_hex(active ? UI_COLOR_ACCENT : UI_COLOR_TEXT_MUTED), 0);
        lv_obj_set_style_text_color(s_page_nav_titles[i], lv_color_hex(active ? UI_COLOR_TEXT : UI_COLOR_TEXT_MUTED), 0);
        lv_obj_set_style_text_opa(s_page_nav_labels[i], active ? LV_OPA_COVER : LV_OPA_50, 0);
        lv_obj_set_style_text_opa(s_page_nav_titles[i], active ? LV_OPA_COVER : LV_OPA_60, 0);
        /* No style depends on the checked state, so LVGL would not redraw
         * the glass and accent bar by itself. */
        lv_obj_invalidate(s_page_nav_buttons[i]);
    }
}

/* The accent bar is drawn, not a border, so the tab keeps its dividers. */
static void tab_accent_draw_cb(lv_event_t *event) {
    lv_obj_t *button = lv_event_get_current_target(event);
    if (!lv_obj_has_state(button, LV_STATE_CHECKED)) return;
    lv_area_t bar;
    lv_obj_get_coords(button, &bar);
    bar.x1 = bar.x2 - 3;
    lv_draw_rect_dsc_t rect;
    lv_draw_rect_dsc_init(&rect);
    rect.bg_color = lv_color_hex(UI_COLOR_ACCENT);
    lv_draw_rect(lv_event_get_layer(event), &rect, &bar);
}

static void page_nav_event_cb(lv_event_t *event) {
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    const panel_page_id_t *target = lv_event_get_user_data(event);
    if (target != NULL && panel_layout_contains(&s_layout, *target)) show_page_locked(*target);
}

esp_err_t ui_show_page(const char *page_name) {
    panel_page_id_t id;
    if (!panel_page_parse(page_name, &id)) return ESP_ERR_INVALID_ARG;
    if (!lvgl_port_lock(pdMS_TO_TICKS(1000))) return ESP_ERR_TIMEOUT;
    if (!panel_layout_contains(&s_layout, id)) { lvgl_port_unlock(); return ESP_ERR_INVALID_ARG; }
    show_page_locked(id);
    lvgl_port_unlock();
    return ESP_OK;
}

/* Size the content area: the tab rail takes the right edge when there is more
 * than one page, and the footer takes the bottom when it has buttons. */
static void update_content_layout_locked(void) {
    size_t visible_buttons = 0;
    lv_obj_t *last_visible = NULL;
    for (size_t i = 0; i < UI_MAX_DYNAMIC_BUTTONS; ++i) {
        if (s_dynamic_buttons[i] != NULL && !lv_obj_is_hidden(s_dynamic_buttons[i])) {
            ++visible_buttons;
            lv_obj_set_style_border_width(s_dynamic_buttons[i], 1, 0);
            last_visible = s_dynamic_buttons[i];
        }
    }
    if (last_visible != NULL) lv_obj_set_style_border_width(last_visible, 0, 0);
    /* Segments share the bar equally; keep each text within 90% of its
     * segment, less the symbol beside it, so long labels end in "…". */
    const int32_t segment = visible_buttons > 0 ? UI_SCREEN_SIZE / (int32_t) visible_buttons : UI_SCREEN_SIZE;
    for (size_t i = 0; i < UI_MAX_DYNAMIC_BUTTONS; ++i) {
        if (s_dynamic_button_labels[i] == NULL) continue;
        const int32_t symbol = s_dynamic_button_has_symbol[i] ? 24 + 8 : 0;
        lv_obj_set_style_max_width(s_dynamic_button_labels[i], segment * 9 / 10 - symbol, 0);
    }

    const bool footer_hidden = visible_buttons == 0;
    const bool nav_hidden = s_layout.count <= 1;
    const int32_t height = footer_hidden ? UI_CONTENT_FULL_HEIGHT : UI_CONTENT_HEIGHT;
    const int32_t width = nav_hidden ? UI_SCREEN_SIZE : UI_CONTENT_WIDTH;
    lv_obj_set_size(s_main_area, width, height);
    place_media_row_locked(height);
    for (size_t i = 0; i < PANEL_PAGE_COUNT; ++i) {
        if (s_pages[i] != NULL) lv_obj_set_size(s_pages[i], width, height);
    }
    if (s_page_nav != NULL) {
        /* The footer's top border already closes the last tab; a bottom
         * border of its own would double the line. */
        for (size_t i = 0; i < PANEL_MAX_PAGES; ++i)
            lv_obj_set_style_border_side(s_page_nav_buttons[i],
                                         !footer_hidden && i + 1 == s_layout.count
                                             ? LV_BORDER_SIDE_LEFT
                                             : LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_height(s_page_nav, height);
        lv_obj_set_hidden(s_page_nav, nav_hidden);
    }
    if (s_footer != NULL) {
        lv_obj_set_hidden(s_footer, footer_hidden);
    }
}

static void apply_layout_locked(void) {
    s_layout = app_config_get()->layout;
    /* Keep the About page available for setup diagnostics even when a custom
     * layout omits it. It is appended after all user-selected pages. */
    panel_layout_add_about(&s_layout);
    for (size_t i = 0; i < PANEL_MAX_PAGES; ++i) {
        if (i < s_layout.count) {
            s_page_nav_targets[i] = s_layout.order[i];
            lv_label_set_text(s_page_nav_labels[i], s_page_nav_symbols[s_page_nav_targets[i]]);
            lv_label_set_text(s_page_nav_titles[i], s_layout.titles[s_page_nav_targets[i]]);
            /* Icons only by default; the layout's tab_titles adds the titles. */
            lv_obj_set_hidden(s_page_nav_titles[i], !s_layout.tab_titles);
            lv_obj_set_hidden(s_page_nav_buttons[i], false);
        } else {
            lv_obj_set_hidden(s_page_nav_buttons[i], true);
        }
    }
    update_content_layout_locked();
    show_page_locked(s_layout.default_page);
}

esp_err_t ui_apply_page_layout(void) {
    if (!lvgl_port_lock(0)) return ESP_ERR_TIMEOUT;
    char current[PANEL_LAYOUT_JSON_SIZE], next[PANEL_LAYOUT_JSON_SIZE];
    if (!panel_layout_json(&s_layout, current, sizeof(current)) ||
        !panel_layout_json(&app_config_get()->layout, next, sizeof(next)) || strcmp(current, next) != 0)
        apply_layout_locked();
    lvgl_port_unlock();
    return ESP_OK;
}

esp_err_t ui_set_grid_button(size_t index, const char *json) { return buttons_widget_update(s_buttons_widget, index, json); }

static void create_tab_rail(lv_obj_t *screen) {
    /* Tabs hang from the right edge and span the full rail width, so the
     * bezel stops the finger and the whole edge strip is a touch target. */
    s_page_nav = lv_obj_create(screen);
    lv_obj_remove_style_all(s_page_nav);
    lv_obj_set_size(s_page_nav, UI_TAB_RAIL_WIDTH, UI_CONTENT_HEIGHT);
    lv_obj_set_layout(s_page_nav, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(s_page_nav, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(s_page_nav, false);
    lv_obj_align(s_page_nav, LV_ALIGN_TOP_RIGHT, 0, UI_TOP_BAR_HEIGHT);
    for (size_t i = 0; i < PANEL_MAX_PAGES; ++i) {
        s_page_nav_targets[i] = PANEL_PAGE_WEATHER;
        lv_obj_t *button = lv_button_create(s_page_nav);
        lv_obj_remove_style_all(button);
        lv_obj_set_width(button, LV_PCT(100));
        lv_obj_set_flex_grow(button, 1);
        /* Dim glass tabs with dividers; the active one is clearer, with an
         * accent bar on the outer edge and an accent icon. */
        lv_obj_set_style_bg_opa(button, LV_OPA_TRANSP, 0);
        ui_glass_apply(button, &UI_GLASS_TAB_FACE);
        lv_obj_set_style_border_side(button, LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(button, 1, 0);
        lv_obj_set_style_border_color(button, lv_color_hex(UI_COLOR_BORDER), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(UI_COLOR_CONTROL_PRESSED), LV_STATE_PRESSED);
        lv_obj_add_event_cb(button, tab_accent_draw_cb, LV_EVENT_DRAW_POST, NULL);
        lv_obj_add_event_cb(button, page_nav_event_cb, LV_EVENT_CLICKED, &s_page_nav_targets[i]);
        /* Icon plus the configured page title, which the tabs now carry. */
        lv_obj_set_layout(button, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(button, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(button, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(button, 2, 0);
        lv_obj_t *label = create_icon_label(button, "", UI_COLOR_TEXT_MUTED);
        lv_obj_t *title = lv_label_create(button);
        lv_obj_set_width(title, UI_TAB_RAIL_WIDTH - 6);
        lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(title, font_ui_14(), 0);
        lv_obj_set_style_text_color(title, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
        lv_obj_set_clickable(title, false);
        s_page_nav_buttons[i] = button;
        s_page_nav_labels[i] = label;
        s_page_nav_titles[i] = title;
    }
}

static void dynamic_button_event_cb(lv_event_t *event) {
    const int *slot_ptr = lv_event_get_user_data(event);
    if (slot_ptr == NULL || lv_event_get_code(event) != LV_EVENT_CLICKED) return;
    if (ui_actions_emit((ui_action_t){UI_ACTION_FOOTER, *slot_ptr}) != ESP_OK)
        ESP_LOGW(TAG, "Button %d command publish failed", *slot_ptr + 1);
}

static void create_footer(lv_obj_t *screen) {
    s_footer = lv_obj_create(screen);
    style_attached(s_footer, UI_COLOR_SURFACE);
    lv_obj_set_style_bg_opa(s_footer, LV_OPA_TRANSP, 0);
    ui_glass_apply(s_footer, &UI_GLASS_BAR_BOTTOM);
    lv_obj_set_size(s_footer, UI_SCREEN_SIZE, UI_BOTTOM_BAR_HEIGHT);
    lv_obj_set_style_border_side(s_footer, LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_style_border_width(s_footer, 1, 0);
    lv_obj_set_style_border_color(s_footer, lv_color_hex(UI_COLOR_BORDER), 0);
    lv_obj_set_layout(s_footer, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(s_footer, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(s_footer, false);
    lv_obj_align(s_footer, LV_ALIGN_BOTTOM_MID, 0, 0);

    /* One segmented strip: dividers instead of separate boxes, and the full
     * bar height is the touch target. Stateful buttons show an indicator bar. */
    for (size_t i = 0; i < UI_MAX_DYNAMIC_BUTTONS; ++i) {
        s_dynamic_button_slots[i] = (int) i;
        lv_obj_t *button = lv_button_create(s_footer);
        lv_obj_remove_style_all(button);
        lv_obj_set_size(button, 0, LV_PCT(100));
        lv_obj_set_flex_grow(button, 1);
        lv_obj_set_style_border_side(button, LV_BORDER_SIDE_RIGHT, 0);
        lv_obj_set_style_border_color(button, lv_color_hex(UI_COLOR_BORDER), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(UI_COLOR_CONTROL_PRESSED), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_bg_color(button, lv_color_hex(UI_COLOR_ACCENT_FILL), LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(button, LV_OPA_50, LV_STATE_CHECKED);
        lv_obj_add_event_cb(button, dynamic_button_event_cb, LV_EVENT_CLICKED, &s_dynamic_button_slots[i]);

        /* A symbol beside the text, centred together; either may be absent. */
        lv_obj_t *content = lv_obj_create(button);
        lv_obj_remove_style_all(content);
        lv_obj_set_size(content, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_max_width(content, LV_PCT(90), 0);
        lv_obj_set_layout(content, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(content, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(content, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(content, 8, 0);
        lv_obj_set_clickable(content, false);
        lv_obj_set_event_bubble(content, true);
        lv_obj_align(content, LV_ALIGN_CENTER, 0, -3);  /* Clear of the indicator below. */

        lv_obj_t *symbol = lv_label_create(content);
        lv_obj_set_style_text_font(symbol, font_icons_24(), 0);
        lv_obj_set_style_text_color(symbol, lv_color_hex(0xE5EAF0), 0);
        lv_obj_set_hidden(symbol, true);

        lv_obj_t *label = lv_label_create(content);
        lv_label_set_text(label, "-");
        lv_obj_set_width(label, LV_SIZE_CONTENT);
        lv_obj_set_height(label, lv_font_get_line_height(font_ui_16()));  /* One line fits the 56 px bar. */
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(label, font_ui_16(), 0);
        lv_obj_set_style_text_color(label, lv_color_hex(0xE5EAF0), 0);

        lv_obj_t *indicator = lv_obj_create(button);
        lv_obj_remove_style_all(indicator);
        lv_obj_set_size(indicator, 32, 4);
        lv_obj_set_style_radius(indicator, 2, 0);
        lv_obj_set_style_bg_opa(indicator, LV_OPA_COVER, 0);
        lv_obj_set_clickable(indicator, false);
        lv_obj_align(indicator, LV_ALIGN_BOTTOM_MID, 0, -5);
        lv_obj_set_hidden(indicator, true);

        lv_obj_set_hidden(button, true);
        s_dynamic_buttons[i] = button;
        s_dynamic_button_labels[i] = label;
        s_dynamic_button_indicators[i] = indicator;
        s_dynamic_button_symbols[i] = symbol;
    }
}

static void create_update_screen(lv_obj_t *screen) {
    /* Keep OTA visually quiet: this opaque screen is the last child, so
     * retained MQTT updates underneath it cannot produce visible redraws. */
    s_update_screen = lv_obj_create(screen);
    lv_obj_remove_style_all(s_update_screen);
    lv_obj_set_size(s_update_screen, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_update_screen, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_update_screen, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(s_update_screen, false);
    lv_obj_set_clickable(s_update_screen, true);

    lv_obj_t *update_title = lv_label_create(s_update_screen);
    lv_label_set_text(update_title, "Firmware update");
    lv_obj_set_style_text_font(update_title, font_ui_22(), 0);
    lv_obj_set_style_text_color(update_title, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_align(update_title, LV_ALIGN_CENTER, 0, -20);

    s_update_detail_label = lv_label_create(s_update_screen);
    lv_label_set_text(s_update_detail_label, "Please wait...");
    lv_obj_set_style_text_font(s_update_detail_label, font_ui_16(), 0);
    lv_obj_set_style_text_color(s_update_detail_label, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
    lv_obj_align(s_update_detail_label, LV_ALIGN_CENTER, 0, 24);

    s_update_progress_bar = lv_bar_create(s_update_screen);
    lv_obj_set_size(s_update_progress_bar, 240, 10);
    lv_obj_align(s_update_progress_bar, LV_ALIGN_CENTER, 0, 60);
    lv_obj_set_style_bg_color(s_update_progress_bar, lv_color_hex(0x263241), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_update_progress_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_update_progress_bar, lv_color_hex(0x4EA1FF), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_update_progress_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_bar_set_range(s_update_progress_bar, 0, 100);
    lv_bar_set_value(s_update_progress_bar, 0, LV_ANIM_OFF);
    lv_obj_set_hidden(s_update_screen, true);
}

static esp_err_t set_label_text(lv_obj_t *label, const char *text) {
    if (label == NULL || text == NULL) return ESP_ERR_INVALID_ARG;
    if (!lvgl_port_lock(0)) return ESP_FAIL;
    lv_label_set_text(label, text);
    lvgl_port_unlock();
    return ESP_OK;
}

esp_err_t ui_init(const display_board_handle_t *board) {
    if (board == NULL || !lv_is_initialized()) {
        ESP_LOGW(TAG, "LVGL is not initialized yet; UI scaffold skipped");
        return ESP_OK;
    }
    if (!lvgl_port_lock(0)) return ESP_FAIL;

    lv_obj_t *screen = lv_scr_act();
    if (board->touch != NULL) {
        lv_indev_add_event_cb(board->touch, touch_activity_event_cb, LV_EVENT_PRESSED, NULL);
    }
    lv_obj_set_style_bg_color(screen, lv_color_hex(UI_COLOR_SURFACE_ALT), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(screen, false);

    /* The wallpaper shows in the main area. Pages are transparent; tabs,
     * cards, controls and the library are frosted glass (ui_glass.h), so
     * nothing translucent is blended over it. */
    s_background = lv_image_create(screen);
    lv_image_set_src(s_background, &ui_panel_background);
    lv_obj_center(s_background);
    lv_obj_set_clickable(s_background, false);
    ui_glass_init(&ui_panel_background);

    s_main_area = lv_obj_create(screen);
    lv_obj_remove_style_all(s_main_area);
    lv_obj_set_size(s_main_area, UI_CONTENT_WIDTH, UI_CONTENT_HEIGHT);
    lv_obj_set_scrollable(s_main_area, false);
    lv_obj_align(s_main_area, LV_ALIGN_TOP_LEFT, 0, UI_TOP_BAR_HEIGHT);
    /* Children bubble gestures; stop them here so swipes on any page arrive. */
    lv_obj_set_gesture_bubble(s_main_area, false);
    lv_obj_add_event_cb(s_main_area, content_gesture_event_cb, LV_EVENT_GESTURE, NULL);

    s_weather_widget = weather_widget_create(s_main_area);
    if (!s_weather_widget) { lvgl_port_unlock(); return ESP_ERR_NO_MEM; }
    s_pages[PANEL_PAGE_WEATHER] = weather_widget_root(s_weather_widget);
    create_media_page();
    if (s_media_widget == NULL) { lvgl_port_unlock(); return ESP_ERR_NO_MEM; }
    s_pages[PANEL_PAGE_MEDIA] = s_media_page;
    s_buttons_widget = buttons_widget_create(s_main_area);
    if (!s_buttons_widget) { lvgl_port_unlock(); return ESP_ERR_NO_MEM; }
    s_pages[PANEL_PAGE_BUTTONS] = buttons_widget_root(s_buttons_widget);
    create_about_page();
    s_pages[PANEL_PAGE_ABOUT] = s_about_page;
    refresh_about_page();
    s_about_refresh_timer = lv_timer_create(about_refresh_timer_cb, 5000, NULL);
    if (s_about_refresh_timer == NULL) { lvgl_port_unlock(); return ESP_ERR_NO_MEM; }

    create_tab_rail(screen);
    create_top_bar(screen);
    create_footer(screen);
    apply_layout_locked();

    s_media_browser = media_browser_create(screen);
    if (s_media_browser == NULL) { lvgl_port_unlock(); return ESP_ERR_NO_MEM; }
    s_wifi_level_timer = lv_timer_create(wifi_level_timer_cb, 10000, NULL);
    if (s_wifi_level_timer == NULL) { lvgl_port_unlock(); return ESP_ERR_NO_MEM; }
    s_idle_timer = lv_timer_create(idle_timer_cb, 1000, NULL);
    if (s_idle_timer == NULL) { lvgl_port_unlock(); return ESP_ERR_NO_MEM; }

    create_update_screen(screen);
    lvgl_port_unlock();

    ESP_LOGI(TAG, "UI scaffold created");
    return ESP_OK;
}

esp_err_t ui_set_connection_status(const char *status_text) {
    /* MQTT availability remains functional, but no status text is rendered. */
    return status_text == NULL ? ESP_ERR_INVALID_ARG : ESP_OK;
}

esp_err_t ui_set_title_text(const char *title_text) {
    if (!title_text) return ESP_ERR_INVALID_ARG;
    if (!lvgl_port_lock(0)) return ESP_ERR_TIMEOUT;
    strlcpy(s_panel_name, title_text, sizeof(s_panel_name));
    set_about_value(ABOUT_NAME, s_panel_name[0] ? s_panel_name : "unnamed");
    lvgl_port_unlock();
    return ESP_OK;
}

esp_err_t ui_set_weather_text(const char *text) { return weather_widget_update(s_weather_widget, text); }

/* While media plays, the cover's blurred backdrop replaces the wallpaper. */
static void refresh_backdrop_locked(void) {
    if (s_background == NULL) return;
    const lv_image_dsc_t *source = ui_glass_show_backdrop(s_media_playing, &ui_panel_background);
    if (lv_image_get_src(s_background) != source) {
        lv_image_set_src(s_background, source);
        lv_obj_invalidate(lv_screen_active());  /* Every glass surface shows the new backdrop. */
    }
}

esp_err_t ui_set_media_backdrop(int index) {
    if (!lvgl_port_lock(0)) return ESP_FAIL;
    ui_glass_deliver_backdrop(index);
    refresh_backdrop_locked();
    lvgl_port_unlock();
    return ESP_OK;
}

esp_err_t ui_set_media_text(const char *media_text) {
    if (media_text == NULL) return ESP_ERR_INVALID_ARG;
    cJSON *root = cJSON_Parse(media_text);
    const cJSON *volume = cJSON_IsObject(root) ? cJSON_GetObjectItemCaseSensitive(root, "volume_level") : NULL;
    if (cJSON_IsNumber(volume) && s_media_volume_slider != NULL && lvgl_port_lock(0)) {
        int volume_percent = (int) (volume->valuedouble * 100.0 + 0.5);
        lv_slider_set_value(s_media_volume_slider, volume_percent < 0 ? 0 : volume_percent > 100 ? 100 : volume_percent, LV_ANIM_OFF);
        lvgl_port_unlock();
    }
    if (cJSON_IsObject(root)) {
        const char *title = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "title"));
        const char *artist = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "artist"));
        const char *state = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "state"));
        const bool playing = state != NULL && strcmp(state, "playing") == 0;
        media_browser_set_now_playing(s_media_browser, title, artist, playing);
        if (playing != s_media_playing && lvgl_port_lock(0)) {
            s_media_playing = playing;
            refresh_backdrop_locked();
            lvgl_port_unlock();
        }
    }
    cJSON_Delete(root);
    return media_widget_update(s_media_widget, media_text);
}

esp_err_t ui_set_media_browse(const char *browse_text) {
    return media_browser_set_response(s_media_browser, browse_text);
}

esp_err_t ui_set_media_browse_thumbnail(uint32_t generation, uint32_t index, const uint16_t *pixels, uint16_t size) {
    return media_browser_set_thumbnail(s_media_browser, generation, index, pixels, size);
}

esp_err_t ui_set_media_power(const char *power_text) {
    if (power_text == NULL || s_media_power_button == NULL) return ESP_ERR_INVALID_ARG;
    cJSON *root = cJSON_Parse(power_text);
    const cJSON *configured = cJSON_IsObject(root) ? cJSON_GetObjectItemCaseSensitive(root, "configured") : NULL;
    const cJSON *state = cJSON_IsObject(root) ? cJSON_GetObjectItemCaseSensitive(root, "state") : NULL;
    if (!cJSON_IsBool(configured) || !cJSON_IsString(state)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_ARG;
    }
    const bool visible = cJSON_IsTrue(configured);
    const bool active = visible && (strcmp(state->valuestring, "on") == 0 || strcmp(state->valuestring, "true") == 0);
    if (!lvgl_port_lock(0)) { cJSON_Delete(root); return ESP_ERR_TIMEOUT; }
    lv_obj_set_hidden(s_media_power_button, !visible);
    if (active) lv_obj_add_state(s_media_power_button, LV_STATE_CHECKED);
    else lv_obj_clear_state(s_media_power_button, LV_STATE_CHECKED);
    lvgl_port_unlock();
    cJSON_Delete(root);
    return ESP_OK;
}

esp_err_t ui_set_media_artwork(const uint16_t *pixels, size_t width, size_t height) {
    if (pixels == NULL) (void) ui_set_media_backdrop(-1);  /* No cover: back to the wallpaper. */
    return media_widget_set_artwork(s_media_widget, pixels, width, height);
}

esp_err_t ui_set_clock_text(const char *clock_text) {
    if (clock_text != NULL && lvgl_port_lock(0)) {
        weather_widget_set_clock(s_weather_widget, clock_text);
        lvgl_port_unlock();
    }
    return set_label_text(s_clock_label, clock_text);
}

esp_err_t ui_set_date_text(const char *date_text) {
    return set_label_text(s_date_label, date_text);
}

esp_err_t ui_set_wifi_state(const char *state_text) { return set_link_state(UI_LINK_WIFI, state_text); }
esp_err_t ui_set_mqtt_state(const char *state_text) { return set_link_state(UI_LINK_MQTT, state_text); }
esp_err_t ui_set_ha_state(const char *state_text) { return set_link_state(UI_LINK_HA, state_text); }

/* A footer button shows when it has text, a symbol or both. */
static void refresh_footer_button_locked(size_t index) {
    const bool has_label = s_dynamic_button_has_label[index];
    const bool has_symbol = s_dynamic_button_has_symbol[index];
    lv_obj_set_hidden(s_dynamic_button_labels[index], !has_label);
    lv_obj_set_hidden(s_dynamic_button_symbols[index], !has_symbol);
    lv_obj_set_hidden(s_dynamic_buttons[index], !(has_label || has_symbol));
    update_content_layout_locked();
}

esp_err_t ui_set_button_label(size_t index, const char *label_text) {
    if (index >= UI_MAX_DYNAMIC_BUTTONS || label_text == NULL) return ESP_ERR_INVALID_ARG;
    if (!lvgl_port_lock(0)) return ESP_FAIL;
    lv_obj_t *button = s_dynamic_buttons[index];
    if (button == NULL) {
        lvgl_port_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    s_dynamic_button_has_label[index] = label_text[0] != '\0';
    lv_label_set_text(s_dynamic_button_labels[index], label_text);
    refresh_footer_button_locked(index);
    lvgl_port_unlock();
    return ESP_OK;
}

esp_err_t ui_set_button_icon(size_t index, const char *icon_name) {
    if (index >= UI_MAX_DYNAMIC_BUTTONS || icon_name == NULL || strlen(icon_name) >= UI_SYMBOL_NAME_MAX)
        return ESP_ERR_INVALID_ARG;
    /* Unknown names, for example from a newer integration, show no symbol. */
    char glyph[8];
    const bool known = ui_symbol_utf8(icon_name, glyph, sizeof(glyph));
    if (!lvgl_port_lock(0)) return ESP_FAIL;
    if (s_dynamic_buttons[index] == NULL) {
        lvgl_port_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    s_dynamic_button_has_symbol[index] = known;
    lv_label_set_text(s_dynamic_button_symbols[index], glyph);
    refresh_footer_button_locked(index);
    lvgl_port_unlock();
    return ESP_OK;
}

esp_err_t ui_set_button_state(size_t index, const char *state_text) {
    if (index >= UI_MAX_DYNAMIC_BUTTONS || state_text == NULL) return ESP_ERR_INVALID_ARG;
    if (!lvgl_port_lock(0)) return ESP_FAIL;
    lv_obj_t *button = s_dynamic_buttons[index];
    lv_obj_t *indicator = s_dynamic_button_indicators[index];
    if (button == NULL || indicator == NULL) {
        lvgl_port_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    /* Toggles show an indicator bar (muted off, accent on) and an accent fill
     * when on; stateless actions show neither. */
    const bool stateful = string_equals_ci(state_text, "on") || string_equals_ci(state_text, "off") ||
                          string_equals_ci(state_text, "true") || string_equals_ci(state_text, "false");
    const bool active = string_equals_ci(state_text, "on") || string_equals_ci(state_text, "true");
    if (stateful) {
        lv_obj_set_style_bg_color(indicator, lv_color_hex(active ? UI_COLOR_ACCENT : 0x59636F), 0);
        lv_obj_set_hidden(indicator, false);
    } else {
        lv_obj_set_hidden(indicator, true);
    }
    if (stateful && active) lv_obj_add_state(button, LV_STATE_CHECKED);
    else lv_obj_clear_state(button, LV_STATE_CHECKED);
    lvgl_port_unlock();
    return ESP_OK;
}

esp_err_t ui_set_measurement_chip(size_t index, const char *chip_text) {
    if (index >= UI_MAX_MEASUREMENT_CHIPS || chip_text == NULL) return ESP_ERR_INVALID_ARG;
    if (!lvgl_port_lock(0)) return ESP_FAIL;
    lv_obj_t *label = s_measurement_chip_labels[index];
    if (label == NULL) {
        lvgl_port_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    if (chip_text[0] == '\0') {
        lv_obj_set_hidden(s_measurement_chips[index], true);
    } else {
        lv_label_set_text(label, chip_text);
        lv_obj_set_hidden(s_measurement_chips[index], false);
    }
    lvgl_port_unlock();
    return ESP_OK;
}

esp_err_t ui_set_measurement_chip_icon(size_t index, const char *icon_name) {
    if (index >= UI_MAX_MEASUREMENT_CHIPS || icon_name == NULL || strlen(icon_name) >= UI_SYMBOL_NAME_MAX)
        return ESP_ERR_INVALID_ARG;
    /* Unknown names, for example from a newer integration, show no symbol. */
    char glyph[8];
    const bool known = ui_symbol_utf8(icon_name, glyph, sizeof(glyph));
    if (!lvgl_port_lock(0)) return ESP_FAIL;
    lv_obj_t *icon = s_measurement_chip_icons[index];
    if (icon == NULL) {
        lvgl_port_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    lv_label_set_text(icon, glyph);
    lv_obj_set_hidden(icon, !known);
    lvgl_port_unlock();
    return ESP_OK;
}

esp_err_t ui_set_measurement_chip_color(size_t index, const char *color_text) {
    if (index >= UI_MAX_MEASUREMENT_CHIPS || color_text == NULL) return ESP_ERR_INVALID_ARG;
    if (!lvgl_port_lock(0)) return ESP_FAIL;
    esp_err_t ret = set_measurement_chip_color_locked(index, color_text);
    lvgl_port_unlock();
    return ret;
}

esp_err_t ui_show_update_screen(void) {
    if (!lvgl_port_lock(0)) return ESP_ERR_TIMEOUT;
    if (s_update_screen == NULL) {
        lvgl_port_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    media_browser_close(s_media_browser);
    lv_obj_set_hidden(s_update_screen, false);
    lv_label_set_text(s_update_detail_label, "Preparing update...");
    lv_bar_set_value(s_update_progress_bar, 0, LV_ANIM_OFF);
    lv_obj_move_foreground(s_update_screen);
    /* Render the opaque overlay immediately, before OTA networking starts.
     * Otherwise the RGB DMA can show an intermediate page frame. */
    /* Direct RGB mode has two panel-owned frame buffers. Render the opaque
     * overlay into both so a buffer swap cannot expose the old header (or an
     * unsupported glyph from it) during the transfer. */
    for (int frame = 0; frame < 2; ++frame) {
        lv_obj_invalidate(s_update_screen);
        lv_refr_now(lv_display_get_default());
    }
    lvgl_port_unlock();
    return ESP_OK;
}

esp_err_t ui_set_update_progress(uint8_t percent) {
    if (percent > 100) return ESP_ERR_INVALID_ARG;
    if (!lvgl_port_lock(0)) return ESP_ERR_TIMEOUT;
    if (s_update_detail_label == NULL || s_update_progress_bar == NULL) {
        lvgl_port_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    char detail[32];
    snprintf(detail, sizeof(detail), "Downloading firmware... %u%%", (unsigned) percent);
    lv_label_set_text(s_update_detail_label, detail);
    lv_bar_set_value(s_update_progress_bar, percent, LV_ANIM_OFF);
    lv_obj_invalidate(s_update_screen);
    lvgl_port_unlock();
    return ESP_OK;
}

esp_err_t ui_hide_update_screen(void) {
    if (!lvgl_port_lock(0)) return ESP_ERR_TIMEOUT;
    if (s_update_screen == NULL) {
        lvgl_port_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    lv_obj_set_hidden(s_update_screen, true);
    lvgl_port_unlock();
    return ESP_OK;
}
