#include "walldisplay/buttons_widget.h"
#include "walldisplay/panel_component.hpp"
#include "walldisplay/ui_theme.h"
#include "walldisplay/ui_actions.h"
#include "walldisplay/ui_symbols.h"
#include "esp_lvgl_port.h"
#include "esp_log.h"
#include "cJSON.h"
#include <cstring>
#include <new>
struct buttons_widget : PanelComponent {
    lv_obj_t *root = nullptr;
lv_obj_t *s_grid_buttons[6]{};
lv_obj_t *s_grid_symbols[6]{};
lv_obj_t *s_grid_labels[6]{};
int s_grid_slots[6]{};
static void grid_button_event_cb(lv_event_t *event) {
    int slot = *(int *)lv_event_get_user_data(event);
    if (ui_actions_emit({UI_ACTION_GRID, slot}) != ESP_OK)
        ESP_LOGW("buttons", "Could not queue grid button press");
}

lv_obj_t *create(lv_obj_t *parent) {
    lv_obj_t *page = lv_obj_create(parent);
    style_attached(page, UI_COLOR_SURFACE_ALT);
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, 0);  /* The wallpaper shows behind the page. */
    lv_obj_set_size(page, UI_CONTENT_WIDTH, UI_CONTENT_HEIGHT);
    lv_obj_set_style_pad_all(page, UI_CONTENT_PAD, 0);
    lv_obj_set_style_pad_row(page, 12, 0);
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_layout(page, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    /* No page header: the tab names the page, and the buttons get the height. */
    /* Two columns by three rows share the available height, so the targets
     * grow when the footer is hidden. Hidden slots keep their grid cell. */
    static const int32_t columns[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
    static const int32_t rows[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
    lv_obj_t *grid = lv_obj_create(page);
    lv_obj_remove_style_all(grid);
    lv_obj_set_width(grid, LV_PCT(100));
    lv_obj_set_flex_grow(grid, 1);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_grid_column_dsc_array(grid, columns, 0);
    lv_obj_set_style_grid_row_dsc_array(grid, rows, 0);
    lv_obj_set_style_pad_column(grid, 12, 0);
    lv_obj_set_style_pad_row(grid, 12, 0);
    lv_obj_set_layout(grid, LV_LAYOUT_GRID);
    for (int i = 0; i < 6; ++i) {
        s_grid_slots[i] = i;
        lv_obj_t *button = lv_btn_create(grid);
        style_button(button);
        lv_obj_set_style_border_width(button, 2, (lv_style_selector_t)LV_PART_MAIN | (lv_style_selector_t)LV_STATE_CHECKED);
        lv_obj_set_grid_cell(button, LV_GRID_ALIGN_STRETCH, i % 2, 1, LV_GRID_ALIGN_STRETCH, i / 2, 1);
        lv_obj_add_event_cb(button, grid_button_event_cb, LV_EVENT_CLICKED, &s_grid_slots[i]);
        s_grid_buttons[i] = button;
        /* A symbol above the text; either may be absent, and the other is
         * then centred on its own. */
        lv_obj_set_layout(button, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(button, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(button, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(button, 6, 0);
        lv_obj_set_style_pad_hor(button, 8, 0);
        s_grid_symbols[i] = lv_label_create(button);
        lv_obj_set_style_text_font(s_grid_symbols[i], font_symbols_32(), 0);
        /* White in both states: the checked fill already shows "on". */
        lv_obj_set_style_text_color(s_grid_symbols[i], lv_color_hex(UI_COLOR_TEXT), 0);
        lv_obj_add_flag(s_grid_symbols[i], LV_OBJ_FLAG_HIDDEN);
        s_grid_labels[i] = lv_label_create(button);
        lv_obj_set_style_text_font(s_grid_labels[i], font_ui_16(), 0);
        lv_obj_set_style_text_color(s_grid_labels[i], lv_color_hex(UI_COLOR_TEXT), 0);
        lv_obj_set_width(s_grid_labels[i], LV_PCT(100));
        lv_label_set_long_mode(s_grid_labels[i], LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(s_grid_labels[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_add_flag(button, LV_OBJ_FLAG_HIDDEN);
    }
    root = page;
    return page;
}

esp_err_t update_slot(size_t index, const char *json) {
    if (index >= 6 || !json) return ESP_ERR_INVALID_ARG;
    cJSON *root = cJSON_Parse(json);
    cJSON *label = cJSON_GetObjectItemCaseSensitive(root, "label");
    cJSON *state = cJSON_GetObjectItemCaseSensitive(root, "state");
    cJSON *icon = cJSON_GetObjectItemCaseSensitive(root, "icon");  /* Optional symbol name. */
    if (!cJSON_IsString(label) || strlen(label->valuestring) > 96 || !cJSON_IsString(state) ||
        (icon != nullptr && !cJSON_IsNull(icon) &&
         (!cJSON_IsString(icon) || strlen(icon->valuestring) >= UI_SYMBOL_NAME_MAX))) {
        cJSON_Delete(root); return ESP_ERR_INVALID_ARG;
    }
    /* An unknown symbol name, for example one added by a newer integration,
     * shows no symbol rather than rejecting the button. */
    char glyph[8];
    const bool has_symbol = ui_symbol_utf8(cJSON_IsString(icon) ? icon->valuestring : "", glyph, sizeof(glyph));
    const bool has_label = label->valuestring[0] != '\0';
    const bool on = strcmp(state->valuestring, "on") == 0;
    if (!lvgl_port_lock(0)) { cJSON_Delete(root); return ESP_ERR_TIMEOUT; }
    lv_obj_t *button = s_grid_buttons[index];
    lv_label_set_text(s_grid_symbols[index], glyph);
    if (has_symbol) lv_obj_clear_flag(s_grid_symbols[index], LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_grid_symbols[index], LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_grid_labels[index], label->valuestring);
    /* With a symbol the text keeps to one line below it. */
    lv_obj_set_height(s_grid_labels[index], has_symbol ? lv_font_get_line_height(font_ui_16()) : LV_SIZE_CONTENT);
    if (has_label) lv_obj_clear_flag(s_grid_labels[index], LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_grid_labels[index], LV_OBJ_FLAG_HIDDEN);
    if (has_label || has_symbol) lv_obj_clear_flag(button, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(button, LV_OBJ_FLAG_HIDDEN);
    if (on) lv_obj_add_state(button, LV_STATE_CHECKED);
    else lv_obj_clear_state(button, LV_STATE_CHECKED);
    if (strcmp(state->valuestring, "unavailable") == 0 || strcmp(state->valuestring, "unknown") == 0)
        lv_obj_add_state(button, LV_STATE_DISABLED);
    else lv_obj_clear_state(button, LV_STATE_DISABLED);
    lvgl_port_unlock();
    cJSON_Delete(root);
    return ESP_OK;
}


    esp_err_t update(const char *json) override {
        cJSON *root = cJSON_Parse(json);
        cJSON *slot = cJSON_GetObjectItemCaseSensitive(root, "slot");
        int index = cJSON_IsNumber(slot) ? slot->valueint - 1 : -1;
        bool valid = index >= 0 && index < 6 && slot->valuedouble == index + 1;
        cJSON_Delete(root);
        return valid ? update_slot(index, json) : ESP_ERR_INVALID_ARG;
    }
    void set_visible(bool visible) override {
        if (visible) lv_obj_clear_flag(root, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
    }
};
extern "C" buttons_widget_t *buttons_widget_create(lv_obj_t *parent) {
    auto *widget = new (std::nothrow) buttons_widget{};
    if (widget) widget->create(parent);
    return widget;
}
extern "C" lv_obj_t *buttons_widget_root(buttons_widget_t *widget) { return widget->root; }
extern "C" esp_err_t buttons_widget_update(buttons_widget_t *widget, size_t slot, const char *text) { return widget->update_slot(slot, text); }
