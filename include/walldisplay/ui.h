#pragma once

#include "esp_err.h"
#include "display_board.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t ui_init(const display_board_handle_t *board);
esp_err_t ui_set_connection_status(const char *status_text);
esp_err_t ui_set_title_text(const char *title_text);
esp_err_t ui_set_weather_text(const char *weather_text);
esp_err_t ui_set_media_text(const char *media_text);
esp_err_t ui_set_media_browse(const char *browse_text);
/* Deliver a decoded browser thumbnail; stale generations are ignored. */
esp_err_t ui_set_media_browse_thumbnail(uint32_t generation, uint32_t index, const uint16_t *pixels, uint16_t size);
esp_err_t ui_set_media_power(const char *power_text);
esp_err_t ui_set_media_artwork(const uint16_t *pixels, size_t width, size_t height);
/* Shows a backdrop built by ui_glass_build_backdrop() while media plays; -1 clears it. */
esp_err_t ui_set_media_backdrop(int index);
esp_err_t ui_apply_page_layout(void);
esp_err_t ui_set_grid_button(size_t index, const char *json);
esp_err_t ui_show_page(const char *page_name);
const char *ui_current_page_name(void);
esp_err_t ui_set_clock_text(const char *clock_text);
esp_err_t ui_set_date_text(const char *date_text);
esp_err_t ui_set_wifi_state(const char *state_text);
esp_err_t ui_set_mqtt_state(const char *state_text);
esp_err_t ui_set_ha_state(const char *state_text);
esp_err_t ui_set_button_label(size_t index, const char *label_text);
/* Symbol name from src/ui_symbols.c; empty or unknown shows no symbol. */
esp_err_t ui_set_button_icon(size_t index, const char *icon_name);
esp_err_t ui_set_button_state(size_t index, const char *state_text);
esp_err_t ui_set_measurement_chip(size_t index, const char *chip_text);
esp_err_t ui_set_measurement_chip_color(size_t index, const char *color_text);
/* Shows a symbol from ui_symbols before the chip value; an empty or unknown
 * name shows none. */
esp_err_t ui_set_measurement_chip_icon(size_t index, const char *icon_name);
esp_err_t ui_show_update_screen(void);
esp_err_t ui_set_update_progress(uint8_t percent);
esp_err_t ui_hide_update_screen(void);

#ifdef __cplusplus
}
#endif
