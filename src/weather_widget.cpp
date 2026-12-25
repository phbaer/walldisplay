#include "walldisplay/weather_widget.h"
#include "walldisplay/panel_component.hpp"
#include "walldisplay/ui_theme.h"
#include "walldisplay/ui_assets.h"
#include "esp_lvgl_port.h"
#include "cJSON.h"
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cctype>
#include <new>
#define UI_FORECAST_DAYS 3
#define UI_WEATHER_METRICS 5
#define UI_WEATHER_TREND_SAMPLES 25
#define UI_WEATHER_FORECAST_HOURS 12  /* Hourly forecast after now. */
#define UI_WEATHER_GRAPH_SAMPLES (UI_WEATHER_TREND_SAMPLES + UI_WEATHER_FORECAST_HOURS)
#define UI_WEATHER_CURVE_STEPS 4  /* Smoothed points per hourly sample. */
#define UI_WEATHER_TOP_HEIGHT 112   /* Icon, temperature and the metrics column. */
#define UI_WEATHER_AXIS_HEIGHT 18   /* Hour labels below the plot. */
#define UI_WEATHER_MAX_GUIDES 12    /* Extremes, 0° and intermediate steps. */
#define UI_WEATHER_GUIDE_SPACING 28 /* Least vertical room per labelled guide. */
#define UI_WEATHER_METRIC_WIDTH 128
#define UI_WEATHER_METRIC_ROW 22
#define UI_WEATHER_CARD_GAP 12
#define UI_WEATHER_CARD_WIDTH ((UI_CONTENT_WIDTH - 2 * UI_CONTENT_PAD - 2 * UI_WEATHER_CARD_GAP) / 3)
#define UI_WEATHER_CARD_HEIGHT 56
#define UI_WEATHER_CURVE_COLOR 0xD8E6F3
#define UI_WEATHER_WARM_COLOR 0xF2B86B  /* Fill above 0°. */
#define UI_WEATHER_COLD_COLOR 0x5FA9DD  /* Fill below 0°. */
#define UI_WEATHER_RAIN_COLOR 0x4F9BFF
#define UI_WEATHER_PRESSURE_COLOR 0xB79CF2
#define UI_WEATHER_RAIN_FULL_MM 4.0f    /* Rain per hour for the tallest bar. */
#define UI_WEATHER_RAIN_FULL_IN 0.16f
static bool text_contains_ci(const char *text, const char *needle) {
    if (text == NULL || needle == NULL) {
        return false;
    }

    size_t needle_len = strlen(needle);
    for (const char *cursor = text; *cursor != '\0'; ++cursor) {
        size_t i = 0;
        while (i < needle_len && cursor[i] != '\0' &&
               tolower((unsigned char) cursor[i]) == tolower((unsigned char) needle[i])) {
            ++i;
        }
        if (i == needle_len) {
            return true;
        }
    }
    return false;
}

static const lv_image_dsc_t *weather_image_for_condition(const char *condition) {
    bool night = text_contains_ci(condition, "night");
    if (text_contains_ci(condition, "lightning") || text_contains_ci(condition, "thunder")) {
        if (text_contains_ci(condition, "rain")) return night ? &ui_weather_lightning_rainy_night : &ui_weather_lightning_rainy_day;
        return &ui_weather_lightning;
    }
    if (text_contains_ci(condition, "snow") && text_contains_ci(condition, "rain")) return &ui_weather_snowy_rainy;
    if (text_contains_ci(condition, "snow")) return &ui_weather_snowy;
    if (text_contains_ci(condition, "pour")) return &ui_weather_pouring;
    if (text_contains_ci(condition, "rain")) return &ui_weather_rainy;
    if (text_contains_ci(condition, "fog")) return &ui_weather_fog;
    if (text_contains_ci(condition, "partly")) return night ? &ui_weather_partly_cloudy_night : &ui_weather_partly_cloudy_day;
    if (text_contains_ci(condition, "cloud") || text_contains_ci(condition, "overcast")) return &ui_weather_cloudy;
    if (text_contains_ci(condition, "clear") || text_contains_ci(condition, "sun")) return night ? &ui_weather_clear_night : &ui_weather_sunny;
    return &ui_weather_unknown;
}

static lv_obj_t *create_weather_icon(lv_obj_t *parent, int size) {
    lv_obj_t *icon = lv_image_create(parent);
    lv_obj_set_size(icon, size, size);
    lv_obj_set_scrollable(icon, false);
    lv_image_set_src(icon, &ui_weather_unknown);
    lv_image_set_scale(icon, (uint16_t) ((size * 256) / 72));
    return icon;
}

static void set_weather_icon(lv_obj_t *icon, const char *condition) {
    if (icon != NULL) lv_image_set_src(icon, weather_image_for_condition(condition));
}

struct weather_widget : PanelComponent {
    lv_obj_t *root = nullptr;
lv_obj_t *s_weather_metric_containers[UI_WEATHER_METRICS]{};
lv_obj_t *s_weather_metric_labels[UI_WEATHER_METRICS]{};
lv_obj_t *s_weather_temperature_label{};
lv_obj_t *s_weather_graph{};
lv_obj_t *s_weather_icons[UI_FORECAST_DAYS + 1]{};
lv_obj_t *s_forecast_day_labels[UI_FORECAST_DAYS]{};
lv_obj_t *s_forecast_temperature_labels[UI_FORECAST_DAYS]{};
/* The last 24 hours, one sample per hour and the current value last, then
 * the hourly forecast; and the sample where today began. */
float trend_[UI_WEATHER_GRAPH_SAMPLES]{};
size_t trend_count_ = 0;    /* History and forecast together. */
size_t history_count_ = 0;  /* The current value is trend_[history_count_ - 1]. */
int day_index_ = -1;
/* Minutes since local midnight from the Home Assistant clock text, now and
 * when the trend arrived; they place midnight when the sync path does not. */
int clock_minutes_ = -1;
int trend_minutes_ = -1;
bool twelve_hour_ = false;
/* Rain per hour, indexed like trend_: measured for the history, forecast
 * after now. */
float rain_[UI_WEATHER_GRAPH_SAMPLES]{};
bool has_rain_ = false;
/* Air pressure per hour, indexed like trend_; NAN where unknown. */
float pressure_[UI_WEATHER_GRAPH_SAMPLES]{};
bool has_pressure_ = false;
char pressure_unit_[8] = "hPa";
char rain_unit_[8] = "mm";
float rain_full_ = UI_WEATHER_RAIN_FULL_MM;

    /* Where today began, in samples (negative before the first), or NAN
     * when unknown. */
    float day_position() const {
        const size_t n = history_count_;
        if (day_index_ > 0 && (size_t) day_index_ < n) return (float) day_index_;
        const int minutes = trend_minutes_ >= 0 ? trend_minutes_ : clock_minutes_;
        if (minutes < 0 || n == 0) return NAN;
        return (float) (n - 1) - (float) minutes / 60.0f;
    }

    /* Catmull-Rom smoothing between hourly samples, in sample units. */
    size_t trend_count_limit() const { return history_count_ + UI_WEATHER_FORECAST_HOURS; }

    float smoothed(size_t segment, float t) const {
        const size_t n = trend_count_;
        const float p0 = trend_[segment == 0 ? 0 : segment - 1], p1 = trend_[segment], p2 = trend_[segment + 1];
        const float p3 = trend_[segment + 2 < n ? segment + 2 : n - 1];
        const float t2 = t * t, t3 = t2 * t;
        return 0.5f * ((2.0f * p1) + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 +
                       (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
    }

    static void draw_text(lv_layer_t *layer, const char *text, const lv_area_t &area, lv_text_align_t align) {
        lv_draw_label_dsc_t label;
        lv_draw_label_dsc_init(&label);
        label.font = font_ui_13();
        label.color = lv_color_hex(UI_COLOR_TEXT_MUTED);
        label.align = align;
        label.text = text;
        label.text_local = 1;  /* Drawing is deferred; the buffer is on the stack. */
        lv_draw_label(layer, &label, &area);
    }

    static void draw_segment(lv_layer_t *layer, int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t color,
                             lv_opa_t opa, int32_t width, int32_t dash) {
        lv_draw_line_dsc_t line;
        lv_draw_line_dsc_init(&line);
        line.p1 = {(lv_value_precise_t) x1, (lv_value_precise_t) y1};
        line.p2 = {(lv_value_precise_t) x2, (lv_value_precise_t) y2};
        line.color = lv_color_hex(color);
        line.opa = opa;
        line.width = width;
        line.round_start = line.round_end = width > 1;
        line.dash_width = line.dash_gap = dash;
        lv_draw_line(layer, &line);
    }

    /* The 24-hour graph without axis lines: dashed guides at the extremes
     * labelled on the left, a line at 0° when it lies between, a translucent
     * fill between the curve and 0° (or the nearer edge), a dashed line where
     * today began, and a dot for now. */
    static void graph_draw_cb(lv_event_t *event) {
        auto *self = static_cast<weather_widget *>(lv_event_get_user_data(event));
        const size_t n = self->trend_count_;
        if (n < 2) return;
        lv_layer_t *layer = lv_event_get_layer(event);
        lv_area_t area;
        lv_obj_get_coords(lv_event_get_current_target_obj(event), &area);

        size_t low_index = 0, high_index = 0;
        for (size_t i = 1; i < n; ++i) {
            if (self->trend_[i] < self->trend_[low_index]) low_index = i;
            if (self->trend_[i] > self->trend_[high_index]) high_index = i;
        }
        const float low = self->trend_[low_index], high = self->trend_[high_index];
        /* A flat day still gets a readable band around its value. */
        const float span = high - low < 1.0f ? 1.0f : high - low;
        const float lo = high - low < 1.0f ? (high + low - span) / 2 : low;

        const int32_t top = area.y1 + 8, bottom = area.y2 - UI_WEATHER_AXIS_HEIGHT;
        auto y_of = [&](float value) {
            const float y = (float) bottom - (value - lo) * (float) (bottom - top) / span;
            return (int32_t) (y + 0.5f);
        };

        /* Guides: the extremes, 0° when it lies between, and whole-degree
         * steps between them, as fine as the plot height leaves room for. */
        struct mark_t { float value; uint8_t kind; char label[12]; };
        enum : uint8_t { MARK_EXTREME, MARK_ZERO, MARK_STEP };
        mark_t marks[UI_WEATHER_MAX_GUIDES];
        size_t mark_count = 0;
        auto add_mark = [&](float value, uint8_t kind) {
            if (mark_count >= UI_WEATHER_MAX_GUIDES) return;
            mark_t &mark = marks[mark_count++];
            mark.value = value;
            mark.kind = kind;
            snprintf(mark.label, sizeof(mark.label), kind == MARK_EXTREME ? "%.1f°" : "%.0f°", (double) value);
        };
        add_mark(high, MARK_EXTREME);
        add_mark(low, MARK_EXTREME);
        static const float steps[] = {1.0f, 2.0f, 5.0f, 10.0f, 20.0f, 50.0f};
        const float room = (float) (bottom - top) / UI_WEATHER_GUIDE_SPACING;
        float step = 0.0f;
        for (float candidate : steps) {
            if (high - low > candidate && (high - low) / candidate <= room) {
                step = candidate;
                break;
            }
        }
        if (0.0f > lo && 0.0f < lo + span) add_mark(0.0f, MARK_ZERO);
        if (step > 0.0f) {
            /* Counted, not accumulated: adding a step to a huge value may not
             * change it, and the loop would never end. */
            const float first = ceilf(low / step) * step;
            for (int i = 0; i <= (int) room; ++i) {
                const float value = first + (float) i * step;
                if (value >= high) break;
                if (value <= low || value == 0.0f) continue;
                const int32_t y = y_of(value);
                if (LV_ABS(y - y_of(high)) < UI_WEATHER_GUIDE_SPACING || LV_ABS(y - y_of(low)) < UI_WEATHER_GUIDE_SPACING) continue;
                add_mark(value, MARK_STEP);
            }
        }

        /* The labels decide how much room the plot leaves on the left. */
        int32_t label_width = 0;
        for (size_t m = 0; m < mark_count; ++m) {
            lv_point_t size;
            lv_text_get_size(&size, marks[m].label, font_ui_13(), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            label_width = LV_MAX(label_width, size.x);
        }
        /* Pressure keeps its own scale, labelled at the right edge. */
        float pressure_low = NAN, pressure_high = NAN;
        for (size_t i = 0; self->has_pressure_ && i < n; ++i) {
            const float value = self->pressure_[i];
            if (std::isnan(value)) continue;
            pressure_low = std::isnan(pressure_low) ? value : LV_MIN(pressure_low, value);
            pressure_high = std::isnan(pressure_high) ? value : LV_MAX(pressure_high, value);
        }
        const bool pressure = !std::isnan(pressure_low);
        char pressure_labels[2][16] = {"", ""};
        int32_t pressure_width = 0;
        float pressure_lo = 0.0f, pressure_span = 1.0f;
        if (pressure) {
            /* A steady day stays a gentle line: at least 4 hPa (0.12 inHg). */
            const bool fine = pressure_high < 100.0f;
            const float least = fine ? 0.12f : 4.0f;
            pressure_span = LV_MAX(pressure_high - pressure_low, least);
            pressure_lo = (pressure_high + pressure_low - pressure_span) / 2;
            snprintf(pressure_labels[0], sizeof(pressure_labels[0]), fine ? "%.2f" : "%.0f", (double) pressure_high);
            snprintf(pressure_labels[1], sizeof(pressure_labels[1]), fine ? "%.2f" : "%.0f", (double) pressure_low);
            for (const char *label : pressure_labels) {
                lv_point_t size;
                lv_text_get_size(&size, label, font_ui_13(), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
                pressure_width = LV_MAX(pressure_width, size.x);
            }
        }
        const int32_t left = area.x1 + label_width + 6, right = area.x2 - 5 - (pressure ? pressure_width + 4 : 0);
        auto x_of = [&](float sample) { return left + (int32_t) (sample * (float) (right - left) / (float) (n - 1) + 0.5f); };

        for (size_t m = 0; m < mark_count; ++m) {
            const mark_t &mark = marks[m];
            const int32_t y = y_of(mark.value);
            const lv_opa_t opa = mark.kind == MARK_ZERO ? LV_OPA_40 : mark.kind == MARK_EXTREME ? LV_OPA_20 : LV_OPA_10;
            draw_segment(layer, left, y, right, y, UI_COLOR_TEXT_MUTED, opa, 1, mark.kind == MARK_EXTREME ? 2 : 0);
            if (mark.kind == MARK_ZERO && (LV_ABS(y - y_of(high)) < 14 || LV_ABS(y - y_of(low)) < 14)) continue;
            /* A step next to 0° gives way to it. */
            if (mark.kind == MARK_STEP && 0.0f > lo && 0.0f < lo + span && LV_ABS(y - y_of(0.0f)) < 14) continue;
            draw_text(layer, mark.label, {area.x1, y - 8, left - 6, y + 8}, LV_TEXT_ALIGN_RIGHT);
        }

        /* The fill: one column per pixel, strongest at the curve, and fainter
         * over the forecast. */
        const float now_sample = (float) (self->history_count_ - 1);
        const int32_t now_x = x_of(now_sample);
        const int32_t base = LV_CLAMP(top, y_of(0.0f), bottom);
        lv_draw_rect_dsc_t column;
        lv_draw_rect_dsc_init(&column);
        column.bg_grad.dir = LV_GRAD_DIR_VER;
        column.bg_grad.stops_count = 2;
        for (int32_t x = left; x <= right; ++x) {
            const float sample = (float) (x - left) * (float) (n - 1) / (float) (right - left);
            size_t segment = (size_t) sample;
            if (segment >= n - 1) segment = n - 2;
            const int32_t y = y_of(self->smoothed(segment, sample - (float) segment));
            if (y == base) continue;
            const bool warm = y < base;
            const lv_color_t color = lv_color_hex(warm ? UI_WEATHER_WARM_COLOR : UI_WEATHER_COLD_COLOR);
            const lv_opa_t strong = x > now_x ? LV_OPA_20 : LV_OPA_40;
            column.bg_grad.stops[0] = {color, warm ? strong : (lv_opa_t) LV_OPA_0, 0};
            column.bg_grad.stops[1] = {color, warm ? (lv_opa_t) LV_OPA_0 : strong, 255};
            const lv_area_t strip = {x, LV_MIN(y, base), x, LV_MAX(y, base)};
            lv_draw_rect(layer, &column, &strip);
        }

        /* Rain as bars from the bottom, one per hour, measured ones solid and
         * forecast ones lighter, with the wettest hour labelled. Heavy rain
         * (rain_full_ and more) reaches 40% of the plot; any rain shows at
         * least 2 px. */
        if (self->has_rain_) {
            const float hour_width = (float) (right - left) / (float) (n - 1);
            const int32_t bar_half = LV_MAX(1, (int32_t) (hour_width * 0.35f));
            const int32_t full = (bottom - top) * 2 / 5;
            lv_draw_rect_dsc_t bar;
            lv_draw_rect_dsc_init(&bar);
            bar.bg_color = lv_color_hex(UI_WEATHER_RAIN_COLOR);
            bar.radius = 1;
            size_t peak = 0;
            for (size_t i = 0; i < n; ++i) {
                const float rain = self->rain_[i];
                if (rain > self->rain_[peak]) peak = i;
                if (rain <= 0.0f) continue;
                bar.bg_opa = (float) i > now_sample ? LV_OPA_50 : LV_OPA_80;
                const int32_t x = x_of((float) i);
                const int32_t height = LV_MAX(2, (int32_t) ((float) full * LV_MIN(rain, self->rain_full_) / self->rain_full_));
                const lv_area_t rect = {x - bar_half, bottom - height, x + bar_half, bottom};
                lv_draw_rect(layer, &bar, &rect);
            }
            if (self->rain_[peak] >= self->rain_full_ / 40.0f) {
                char text[24];
                snprintf(text, sizeof(text), self->rain_full_ < 1.0f ? "%.2f %s" : "%.1f %s", (double) self->rain_[peak], self->rain_unit_);
                const int32_t x = x_of((float) peak);
                const int32_t height = LV_MAX(2, (int32_t) ((float) full * LV_MIN(self->rain_[peak], self->rain_full_) / self->rain_full_));
                const int32_t x1 = LV_CLAMP(left, x - 30, right - 60);
                lv_draw_label_dsc_t label;
                lv_draw_label_dsc_init(&label);
                label.font = font_ui_13();
                label.color = lv_color_hex(UI_WEATHER_RAIN_COLOR);
                label.align = LV_TEXT_ALIGN_CENTER;
                label.text = text;
                label.text_local = 1;
                const lv_area_t where = {x1, bottom - height - 17, x1 + 60, bottom - height - 1};
                lv_draw_label(layer, &label, &where);
            }
        }

        /* Midnight, when the graph reaches back past it or the forecast
         * reaches into tomorrow. */
        const float today = self->day_position();
        const float days[] = {today, today + 24.0f};
        for (const float day : days) {
            if (std::isnan(day) || day <= 0.0f || day >= (float) (n - 1)) continue;
            const int32_t x = x_of(day);
            draw_segment(layer, x, top - 4, x, bottom, UI_COLOR_TEXT, LV_OPA_60, 1, 3);
            const char *midnight = self->twelve_hour_ ? "12 AM" : "0:00";
            const int32_t half = 24;
            const int32_t x1 = LV_CLAMP(area.x1, x - half, area.x2 - 2 * half);
            draw_text(layer, midnight, {x1, bottom + 3, x1 + 2 * half, area.y2}, LV_TEXT_ALIGN_CENTER);
        }

        /* Pressure: a thin line under the temperature curve, fainter over
         * the forecast, with its extremes labelled at the right edge. */
        if (pressure) {
            auto pressure_y = [&](float value) {
                return (int32_t) ((float) bottom - (value - pressure_lo) * (float) (bottom - top) / pressure_span + 0.5f);
            };
            for (size_t i = 0; i + 1 < n; ++i) {
                const float a = self->pressure_[i], b = self->pressure_[i + 1];
                if (std::isnan(a) || std::isnan(b)) continue;
                draw_segment(layer, x_of((float) i), pressure_y(a), x_of((float) i + 1), pressure_y(b), UI_WEATHER_PRESSURE_COLOR,
                             (float) i >= now_sample ? LV_OPA_40 : LV_OPA_80, 2, 0);
            }
            const int32_t high_y = pressure_y(pressure_high), low_y = pressure_y(pressure_low);
            lv_draw_label_dsc_t label;
            lv_draw_label_dsc_init(&label);
            label.font = font_ui_13();
            label.color = lv_color_hex(UI_WEATHER_PRESSURE_COLOR);
            label.align = LV_TEXT_ALIGN_RIGHT;
            label.text_local = 1;
            const lv_area_t high_area = {right + 4, high_y - 8, area.x2, high_y + 8};
            const lv_area_t low_area = {right + 4, low_y - 8, area.x2, low_y + 8};
            const lv_area_t unit_area = {right - 60, bottom + 3, area.x2, area.y2};
            label.text = pressure_labels[0];
            lv_draw_label(layer, &label, &high_area);
            if (low_y - high_y >= 14) {
                label.text = pressure_labels[1];
                lv_draw_label(layer, &label, &low_area);
            }
            label.color = lv_color_hex(UI_WEATHER_PRESSURE_COLOR);
            label.text = self->pressure_unit_;
            lv_draw_label(layer, &label, &unit_area);
        }

        /* The curve over the fill, the forecast fainter, then now. */
        int32_t px = x_of(0.0f), py = y_of(self->trend_[0]);
        for (size_t segment = 0; segment + 1 < n; ++segment) {
            const bool forecast = (float) segment >= now_sample;
            for (int step = 1; step <= UI_WEATHER_CURVE_STEPS; ++step) {
                const float t = (float) step / UI_WEATHER_CURVE_STEPS;
                const int32_t x = x_of((float) segment + t), y = LV_CLAMP(top, y_of(self->smoothed(segment, t)), bottom);
                draw_segment(layer, px, py, x, y, UI_WEATHER_CURVE_COLOR, forecast ? LV_OPA_50 : LV_OPA_COVER, 2, 0);
                px = x;
                py = y;
            }
        }
        px = now_x;
        py = LV_CLAMP(top, y_of(self->trend_[self->history_count_ - 1]), bottom);
        lv_draw_rect_dsc_t dot;
        lv_draw_rect_dsc_init(&dot);
        dot.radius = LV_RADIUS_CIRCLE;
        dot.bg_color = lv_color_hex(UI_WEATHER_CURVE_COLOR);
        dot.border_color = lv_color_hex(UI_COLOR_SURFACE);
        dot.border_width = 2;
        const lv_area_t now = {px - 5, py - 5, px + 5, py + 5};
        lv_draw_rect(layer, &dot, &now);
        (void) low_index;
        (void) high_index;
    }

    /* The graph takes the height between the top block and the cards. */
    static void page_size_cb(lv_event_t *event) {
        auto *self = static_cast<weather_widget *>(lv_event_get_user_data(event));
        const int32_t inner = lv_obj_get_content_height(self->root);
        lv_obj_set_height(self->s_weather_graph, LV_MAX(40, inner - UI_WEATHER_TOP_HEIGHT - UI_WEATHER_CARD_HEIGHT - 8));
    }

lv_obj_t *create(lv_obj_t *parent) {
    lv_obj_t *page = lv_obj_create(parent);
    style_attached(page, UI_COLOR_SURFACE_ALT);
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, 0);  /* The wallpaper shows behind the page. */
    lv_obj_set_size(page, UI_CONTENT_WIDTH, UI_CONTENT_HEIGHT);
    lv_obj_set_style_pad_all(page, UI_CONTENT_PAD, 0);
    lv_obj_set_scrollable(page, false);

    s_weather_icons[0] = create_weather_icon(page, 88);
    lv_obj_align(s_weather_icons[0], LV_ALIGN_TOP_LEFT, 0, 4);

    s_weather_temperature_label = lv_label_create(page);
    lv_label_set_text(s_weather_temperature_label, "--.-°C");
    lv_obj_set_style_text_font(s_weather_temperature_label, font_ui_24(), 0);
    lv_obj_set_style_text_color(s_weather_temperature_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_align(s_weather_temperature_label, LV_ALIGN_TOP_LEFT, 100, 26);

    static const char *metric_symbols[UI_WEATHER_METRICS] = {
        "\xef\x81\x83", "\xef\x8f\xbd", "\xef\x9c\xae", "\xef\x9c\xbd", "\xef\x86\x85",
    };
    for (size_t i = 0; i < UI_WEATHER_METRICS; ++i) {
        s_weather_metric_containers[i] = lv_obj_create(page);
        lv_obj_remove_style_all(s_weather_metric_containers[i]);
        lv_obj_set_size(s_weather_metric_containers[i], UI_WEATHER_METRIC_WIDTH, UI_WEATHER_METRIC_ROW);
        lv_obj_set_hidden(s_weather_metric_containers[i], true);

        lv_obj_t *symbol = lv_label_create(s_weather_metric_containers[i]);
        lv_label_set_text(symbol, metric_symbols[i]);
        lv_obj_set_style_text_font(symbol, font_weather_symbols_14(), 0);
        lv_obj_set_style_text_color(symbol, lv_color_hex(0xCFD5DC), 0);
        lv_obj_align(symbol, LV_ALIGN_LEFT_MID, 0, 0);

        s_weather_metric_labels[i] = lv_label_create(s_weather_metric_containers[i]);
        lv_obj_set_width(s_weather_metric_labels[i], UI_WEATHER_METRIC_WIDTH - 24);
        lv_label_set_long_mode(s_weather_metric_labels[i], LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(s_weather_metric_labels[i], font_ui_14(), 0);
        lv_obj_set_style_text_color(s_weather_metric_labels[i], lv_color_hex(0xCFD5DC), 0);
        lv_obj_align(s_weather_metric_labels[i], LV_ALIGN_RIGHT_MID, 0, 0);
    }

    s_weather_graph = lv_obj_create(page);
    lv_obj_remove_style_all(s_weather_graph);
    lv_obj_set_size(s_weather_graph, LV_PCT(100), UI_CONTENT_HEIGHT - 2 * UI_CONTENT_PAD - UI_WEATHER_TOP_HEIGHT - UI_WEATHER_CARD_HEIGHT - 8);
    lv_obj_align(s_weather_graph, LV_ALIGN_TOP_LEFT, 0, UI_WEATHER_TOP_HEIGHT);
    lv_obj_set_scrollable(s_weather_graph, false);
    lv_obj_set_clickable(s_weather_graph, false);
    lv_obj_add_event_cb(s_weather_graph, graph_draw_cb, LV_EVENT_DRAW_MAIN, this);
    lv_obj_set_hidden(s_weather_graph, true);
    lv_obj_add_event_cb(page, page_size_cb, LV_EVENT_SIZE_CHANGED, this);

    static const char *default_days[UI_FORECAST_DAYS] = {"Tomorrow", "+2 days", "+3 days"};
    for (size_t i = 0; i < UI_FORECAST_DAYS; ++i) {
        lv_obj_t *card = lv_obj_create(page);
        lv_obj_remove_style_all(card);
        lv_obj_set_size(card, UI_WEATHER_CARD_WIDTH, UI_WEATHER_CARD_HEIGHT);
        /* Glass, not translucency: the card copies opaque pre-blurred pixels,
         * so it needs no software-render layer. Translucent rounded cards can
         * keep LVGL's renderer busy allocating and freeing full-screen layers. */
        lv_obj_set_style_bg_opa(card, LV_OPA_TRANSP, 0);
        lv_obj_set_style_radius(card, 10, 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_border_color(card, lv_color_hex(0x3A4452), 0);
        ui_glass_apply(card, &UI_GLASS_CARD);
        lv_obj_align(card, LV_ALIGN_BOTTOM_LEFT, (int) i * (UI_WEATHER_CARD_WIDTH + UI_WEATHER_CARD_GAP), 0);

        s_forecast_day_labels[i] = lv_label_create(card);
        lv_label_set_text(s_forecast_day_labels[i], default_days[i]);
        lv_obj_set_width(s_forecast_day_labels[i], UI_WEATHER_CARD_WIDTH - 60);
        lv_obj_set_style_text_font(s_forecast_day_labels[i], font_ui_14(), 0);
        lv_obj_set_style_text_color(s_forecast_day_labels[i], lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
        lv_obj_align(s_forecast_day_labels[i], LV_ALIGN_TOP_LEFT, 10, 6);

        /* The range sits right below the day; the icon to the right of both. */
        s_weather_icons[i + 1] = create_weather_icon(card, 40);
        lv_obj_align(s_weather_icons[i + 1], LV_ALIGN_RIGHT_MID, -4, 0);

        s_forecast_temperature_labels[i] = lv_label_create(card);
        lv_label_set_text(s_forecast_temperature_labels[i], "--° / --°");
        lv_obj_set_style_text_font(s_forecast_temperature_labels[i], font_ui_14(), 0);
        lv_obj_set_style_text_color(s_forecast_temperature_labels[i], lv_color_hex(UI_COLOR_TEXT), 0);
        lv_obj_align(s_forecast_temperature_labels[i], LV_ALIGN_TOP_LEFT, 10, 28);
    }

    root = page;
    return page;
}

esp_err_t update(const char *weather_text) override {
    if (weather_text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!lvgl_port_lock(0)) {
        return ESP_FAIL;
    }

    cJSON *root = cJSON_Parse(weather_text);
    if (!cJSON_IsObject(root)) {
        for (size_t i = 0; i < UI_WEATHER_METRICS; ++i) {
            lv_obj_set_hidden(s_weather_metric_containers[i], true);
        }
        lv_label_set_text(s_weather_temperature_label, "--°");
        set_weather_icon(s_weather_icons[0], weather_text);
        cJSON_Delete(root);
        lvgl_port_unlock();
        return ESP_OK;
    }

    const cJSON *temperature = cJSON_GetObjectItemCaseSensitive(root, "temperature");
    const cJSON *humidity = cJSON_GetObjectItemCaseSensitive(root, "humidity");
    const cJSON *pressure = cJSON_GetObjectItemCaseSensitive(root, "pressure");
    const cJSON *condition = cJSON_GetObjectItemCaseSensitive(root, "condition");
    const cJSON *wind = cJSON_GetObjectItemCaseSensitive(root, "wind_speed");
    const cJSON *rain = cJSON_GetObjectItemCaseSensitive(root, "rainfall");
    const cJSON *irradiance = cJSON_GetObjectItemCaseSensitive(root, "irradiance");
    const char *condition_text = cJSON_IsString(condition) ? condition->valuestring : "Unknown";
    char temperature_text[24];
    if (cJSON_IsNumber(temperature)) {
        snprintf(temperature_text, sizeof(temperature_text), "%.1f°C", temperature->valuedouble);
    } else {
        snprintf(temperature_text, sizeof(temperature_text), "--°");
    }
    const char *wind_unit = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "wind_unit"));
    const char *rain_unit = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "rainfall_unit"));
    const char *irradiance_unit = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "irradiance_unit"));
    const cJSON *metric_values[UI_WEATHER_METRICS] = {humidity, pressure, wind, rain, irradiance};
    const char *metric_units[UI_WEATHER_METRICS] = {"%", "hPa", wind_unit, rain_unit, irradiance_unit};
    size_t visible_metrics = 0;
    for (size_t i = 0; i < UI_WEATHER_METRICS; ++i) {
        if (!cJSON_IsNumber(metric_values[i])) {
            lv_obj_set_hidden(s_weather_metric_containers[i], true);
            continue;
        }
        char metric_text[24];
        const char *unit = metric_units[i] != NULL ? metric_units[i] : "";
        if (i == 0) snprintf(metric_text, sizeof(metric_text), "%.0f%%", metric_values[i]->valuedouble);
        else if (unit[0] != '\0') snprintf(metric_text, sizeof(metric_text), "%.0f %s", metric_values[i]->valuedouble, unit);
        else snprintf(metric_text, sizeof(metric_text), "%.0f", metric_values[i]->valuedouble);
        lv_label_set_text(s_weather_metric_labels[i], metric_text);
        lv_obj_align(s_weather_metric_containers[i], LV_ALIGN_TOP_RIGHT, 0,
                     (int) (visible_metrics++ * UI_WEATHER_METRIC_ROW));
        lv_obj_set_hidden(s_weather_metric_containers[i], false);
    }
    lv_label_set_text(s_weather_temperature_label, temperature_text);
    set_weather_icon(s_weather_icons[0], condition_text);

    const cJSON *forecast = cJSON_GetObjectItemCaseSensitive(root, "forecast");
    for (size_t i = 0; i < UI_FORECAST_DAYS; ++i) {
        const cJSON *entry = cJSON_IsArray(forecast) ? cJSON_GetArrayItem(forecast, (int) i) : NULL;
        if (!cJSON_IsObject(entry)) {
            continue;
        }
        const cJSON *day = cJSON_GetObjectItemCaseSensitive(entry, "day");
        const cJSON *entry_condition = cJSON_GetObjectItemCaseSensitive(entry, "condition");
        const cJSON *high = cJSON_GetObjectItemCaseSensitive(entry, "high");
        const cJSON *low = cJSON_GetObjectItemCaseSensitive(entry, "low");
        if (cJSON_IsString(day)) {
            lv_label_set_text(s_forecast_day_labels[i], day->valuestring);
        }
        const char *entry_condition_text = cJSON_IsString(entry_condition) ? entry_condition->valuestring : "unknown";
        set_weather_icon(s_weather_icons[i + 1], entry_condition_text);
        if (cJSON_IsNumber(high) && cJSON_IsNumber(low)) {
            char range[24];
            snprintf(range, sizeof(range), "%.0f° / %.0f°", high->valuedouble, low->valuedouble);
            lv_label_set_text(s_forecast_temperature_labels[i], range);
        }
    }

    const cJSON *trend = cJSON_GetObjectItemCaseSensitive(root, "trend");
    float trend_values[UI_WEATHER_TREND_SAMPLES];
    size_t trend_count = 0;
    if (cJSON_IsArray(trend)) {
        const int entries = cJSON_GetArraySize(trend);
        for (int i = 0; i < entries && trend_count < UI_WEATHER_TREND_SAMPLES; ++i) {
            const cJSON *entry = cJSON_GetArrayItem(trend, i);
            if (cJSON_IsNumber(entry)) trend_values[trend_count++] = (float) entry->valuedouble;
        }
    }
    /* Index of the first sample of today, when the trend spans midnight. */
    const cJSON *day_start = cJSON_GetObjectItemCaseSensitive(root, "trend_day_start");
    day_index_ = cJSON_IsNumber(day_start) ? day_start->valueint : -1;
    trend_minutes_ = clock_minutes_;
    /* The hourly forecast continues the curve after now. */
    const cJSON *trend_forecast = cJSON_GetObjectItemCaseSensitive(root, "trend_forecast");
    history_count_ = trend_count;
    for (size_t i = 0; i < trend_count; ++i) trend_[i] = trend_values[i];
    if (trend_count > 0 && cJSON_IsArray(trend_forecast)) {
        const int entries = cJSON_GetArraySize(trend_forecast);
        for (int i = 0; i < entries && trend_count < trend_count_limit(); ++i) {
            const cJSON *entry = cJSON_GetArrayItem(trend_forecast, i);
            if (cJSON_IsNumber(entry)) trend_[trend_count++] = (float) entry->valuedouble;
        }
    }
    trend_count_ = trend_count;
    /* Rain only for the hours that made it onto the graph: rain_history
     * matches trend, rain_forecast matches trend_forecast. */
    const cJSON *rain_history = cJSON_GetObjectItemCaseSensitive(root, "rain_history");
    const cJSON *rain_forecast = cJSON_GetObjectItemCaseSensitive(root, "rain_forecast");
    for (float &rain : rain_) rain = 0.0f;
    has_rain_ = false;
    auto read_rain = [&](const cJSON *array, size_t first, size_t count) {
        if (!cJSON_IsArray(array)) return;
        const int entries = cJSON_GetArraySize(array);
        for (int i = 0; i < entries && (size_t) i < count; ++i) {
            const cJSON *entry = cJSON_GetArrayItem(array, i);
            rain_[first + i] = cJSON_IsNumber(entry) && entry->valuedouble > 0 ? (float) entry->valuedouble : 0.0f;
        }
        has_rain_ = has_rain_ || entries > 0;
    };
    read_rain(rain_history, 0, history_count_);
    read_rain(rain_forecast, history_count_, trend_count - history_count_);

    /* Pressure the same way; null marks an hour without a value. */
    for (float &value : pressure_) value = NAN;
    has_pressure_ = false;
    auto read_pressure = [&](const char *name, size_t first, size_t count) {
        const cJSON *array = cJSON_GetObjectItemCaseSensitive(root, name);
        if (!cJSON_IsArray(array)) return;
        const int entries = cJSON_GetArraySize(array);
        for (int i = 0; i < entries && (size_t) i < count; ++i) {
            const cJSON *entry = cJSON_GetArrayItem(array, i);
            if (!cJSON_IsNumber(entry)) continue;
            pressure_[first + i] = (float) entry->valuedouble;
            has_pressure_ = true;
        }
    };
    read_pressure("pressure_trend", 0, history_count_);
    read_pressure("pressure_forecast", history_count_, trend_count - history_count_);
    const cJSON *pressure_unit = cJSON_GetObjectItemCaseSensitive(root, "pressure_unit");
    snprintf(pressure_unit_, sizeof(pressure_unit_), "%s",
             cJSON_IsString(pressure_unit) && pressure_unit->valuestring[0] ? pressure_unit->valuestring : "hPa");
    const cJSON *forecast_unit = cJSON_GetObjectItemCaseSensitive(root, "rain_forecast_unit");
    const char *unit = cJSON_IsString(forecast_unit) && forecast_unit->valuestring[0] ? forecast_unit->valuestring : "mm";
    snprintf(rain_unit_, sizeof(rain_unit_), "%s", unit);
    rain_full_ = strcmp(rain_unit_, "in") == 0 ? UI_WEATHER_RAIN_FULL_IN : UI_WEATHER_RAIN_FULL_MM;
    lv_obj_set_hidden(s_weather_graph, trend_count <= 1);
    lv_obj_invalidate(s_weather_graph);

    cJSON_Delete(root);
    lvgl_port_unlock();
    return ESP_OK;
}


    /* Accepts "HH:MM" and "H:MM AM|PM", as both sync paths publish them. */
    void set_clock(const char *text) {
        int hour = 0, minute = 0;
        char suffix[3] = "";
        if (text == NULL || sscanf(text, "%d:%d %2s", &hour, &minute, suffix) < 2 || minute < 0 || minute > 59) return;
        const bool twelve = (suffix[0] == 'A' || suffix[0] == 'a' || suffix[0] == 'P' || suffix[0] == 'p');
        if (twelve) {
            if (hour < 1 || hour > 12) return;
            hour = hour % 12 + (suffix[0] == 'P' || suffix[0] == 'p' ? 12 : 0);
        } else if (hour < 0 || hour > 23) {
            return;
        }
        clock_minutes_ = hour * 60 + minute;
        twelve_hour_ = twelve;
        /* A trend that arrived before the clock takes its time from it now. */
        if (trend_minutes_ < 0 && trend_count_ > 1) {
            trend_minutes_ = clock_minutes_;
            if (day_index_ <= 0) lv_obj_invalidate(s_weather_graph);
        }
    }

    void set_visible(bool visible) override {
        lv_obj_set_hidden(root, !visible);
    }
};
extern "C" weather_widget_t *weather_widget_create(lv_obj_t *parent) {
    auto *widget = new (std::nothrow) weather_widget{};
    if (widget) widget->create(parent);
    return widget;
}
extern "C" lv_obj_t *weather_widget_root(weather_widget_t *widget) { return widget->root; }
extern "C" esp_err_t weather_widget_update(weather_widget_t *widget, const char *text) { return widget->update(text); }
extern "C" void weather_widget_set_clock(weather_widget_t *widget, const char *text) {
    if (widget != NULL) widget->set_clock(text);
}
