#pragma once
#include "lvgl.h"
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct weather_widget weather_widget_t;
weather_widget_t *weather_widget_create(lv_obj_t *parent);
lv_obj_t *weather_widget_root(weather_widget_t *widget);
esp_err_t weather_widget_update(weather_widget_t *widget, const char *text);
/* The Home Assistant clock text; places midnight when the weather payload
 * has no trend_day_start. Called with the LVGL lock held. */
void weather_widget_set_clock(weather_widget_t *widget, const char *text);
/* Called by UI while holding the LVGL lock. */
#ifdef __cplusplus
}
#endif
