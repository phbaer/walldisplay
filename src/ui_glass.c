#include "walldisplay/ui_glass.h"

#include <stdint.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl_private.h" /* lv_area_intersect and the layer clip area. */
#include "walldisplay/ui_theme.h"

static const char *TAG = "ui_glass";

#define GLASS_SIZE 480
#define GLASS_SCALE 4 /* Blur at quarter resolution: cheaper and smoother. */
#define GLASS_LOW (GLASS_SIZE / GLASS_SCALE)
#define GLASS_PLANE (GLASS_LOW * GLASS_LOW)
#define GLASS_BLUR_RADIUS 3    /* Low-resolution pixels; two passes per axis. */
#define BACKDROP_BLUR_RADIUS 5 /* Covers are small and busy: blur them further. */

/* Tints, as the share of the blurred source that remains (of 256). */
#define GLASS_CLEAR_KEEP 150
#define GLASS_CLEAR_TINT 0x0B0E13
#define GLASS_DIM_KEEP 72
#define GLASS_DIM_TINT 0x06070A
#define BACKDROP_KEEP 120 /* A dark backdrop keeps white text readable. */
#define BACKDROP_TINT 0x05070A
/* Over a backdrop, glass darkens it at draw time instead of keeping copies. */
#define BACKDROP_CLEAR_SHADE 70
#define BACKDROP_DIM_SHADE 150

const ui_glass_style_t UI_GLASS_CONTROL = {UI_GLASS_CLEAR};
const ui_glass_style_t UI_GLASS_CARD = {UI_GLASS_CLEAR};
const ui_glass_style_t UI_GLASS_TAB_FACE = {UI_GLASS_TAB};
const ui_glass_style_t UI_GLASS_BAR_TOP = {UI_GLASS_DIM};
const ui_glass_style_t UI_GLASS_BAR_BOTTOM = {UI_GLASS_DIM};
const ui_glass_style_t UI_GLASS_SHEET = {UI_GLASS_DIM};

static lv_image_dsc_t s_glass[2];
static bool s_ready;

/* Two backdrop buffers: the worker writes the one the UI was not given. */
static uint16_t *s_backdrop_pixels[2];
static lv_image_dsc_t s_backdrop[2];
static volatile int s_backdrop_delivered = -1; /* Written by the worker only. */
static int s_backdrop_shown = -1;              /* LVGL context only. */

static void blur_axis(uint16_t *values, uint16_t *scratch, int step, int stride, int radius) {
    /* Box blur along one axis of a GLASS_LOW x GLASS_LOW channel; edges clamp. */
    for (int line = 0; line < GLASS_LOW; ++line) {
        uint16_t *row = values + line * stride;
        for (int i = 0; i < GLASS_LOW; ++i) {
            uint32_t sum = 0;
            for (int k = -radius; k <= radius; ++k) {
                int j = i + k;
                j = j < 0 ? 0 : (j >= GLASS_LOW ? GLASS_LOW - 1 : j);
                sum += row[j * step];
            }
            scratch[i] = (uint16_t) (sum / (2 * radius + 1));
        }
        for (int i = 0; i < GLASS_LOW; ++i) row[i * step] = scratch[i];
    }
}

static void blur_planes(uint16_t *planes, int radius) {
    uint16_t *scratch = planes + 3 * GLASS_PLANE;
    for (int pass = 0; pass < 2; ++pass) {
        for (int c = 0; c < 3; ++c) {
            blur_axis(planes + c * GLASS_PLANE, scratch, 1, GLASS_LOW, radius);
            blur_axis(planes + c * GLASS_PLANE, scratch, GLASS_LOW, 1, radius);
        }
    }
}

static inline void unpack(uint16_t c, uint32_t *r, uint32_t *g, uint32_t *b) {
    *r = (((c >> 11) & 0x1F) * 527 + 23) >> 6;
    *g = (((c >> 5) & 0x3F) * 259 + 33) >> 6;
    *b = ((c & 0x1F) * 527 + 23) >> 6;
}

static inline uint32_t sample(const uint16_t *channel, int32_t u, int32_t v) {
    /* Bilinear sample at (u, v) in 1/256 low-resolution pixels. */
    int32_t x0 = u >> 8, y0 = v >> 8;
    const int32_t fx = u & 0xFF, fy = v & 0xFF;
    int32_t x1 = x0 + 1, y1 = y0 + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= GLASS_LOW) x1 = GLASS_LOW - 1;
    if (y1 >= GLASS_LOW) y1 = GLASS_LOW - 1;
    const uint32_t top = channel[y0 * GLASS_LOW + x0] * (256 - fx) + channel[y0 * GLASS_LOW + x1] * fx;
    const uint32_t bottom = channel[y1 * GLASS_LOW + x0] * (256 - fx) + channel[y1 * GLASS_LOW + x1] * fx;
    return (top * (256 - fy) + bottom * fy) >> 16;
}

/* Upscale the blurred planes, mix each output with its tint, and dither to
 * RGB565 so the soft gradients do not band. */
static void render_outputs(const uint16_t *planes, size_t count, uint16_t *const *outputs, const uint32_t *keeps,
                           const uint32_t *tints) {
    static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    const uint16_t *red = planes, *green = planes + GLASS_PLANE, *blue = planes + 2 * GLASS_PLANE;
    for (int y = 0; y < GLASS_SIZE; ++y) {
        const int32_t v = ((2 * y + 1) * 256) / (2 * GLASS_SCALE) - 128;
        for (int x = 0; x < GLASS_SIZE; ++x) {
            const int32_t u = ((2 * x + 1) * 256) / (2 * GLASS_SCALE) - 128;
            const uint32_t rgb[3] = {sample(red, u, v), sample(green, u, v), sample(blue, u, v)};
            const uint32_t d = bayer[y & 3][x & 3];
            for (size_t o = 0; o < count; ++o) {
                const uint32_t tint[3] = {((tints[o] >> 16) & 0xFF) * 16, ((tints[o] >> 8) & 0xFF) * 16,
                                          (tints[o] & 0xFF) * 16};
                uint32_t mixed[3];
                for (int c = 0; c < 3; ++c) mixed[c] = (rgb[c] * keeps[o] + tint[c] * (256 - keeps[o])) >> 8;
                uint32_t r5 = (mixed[0] * 31 / 255 + d) >> 4, g6 = (mixed[1] * 63 / 255 + d) >> 4,
                         b5 = (mixed[2] * 31 / 255 + d) >> 4;
                if (r5 > 31) r5 = 31;
                if (g6 > 63) g6 = 63;
                if (b5 > 31) b5 = 31;
                outputs[o][y * GLASS_SIZE + x] = (uint16_t) ((r5 << 11) | (g6 << 5) | b5);
            }
        }
    }
}

static void describe(lv_image_dsc_t *image, const uint16_t *pixels) {
    memset(image, 0, sizeof(*image));
    image->header.magic = LV_IMAGE_HEADER_MAGIC;
    image->header.cf = LV_COLOR_FORMAT_RGB565;
    image->header.w = GLASS_SIZE;
    image->header.h = GLASS_SIZE;
    image->header.stride = GLASS_SIZE * sizeof(uint16_t);
    image->data_size = GLASS_SIZE * GLASS_SIZE * sizeof(uint16_t);
    image->data = (const uint8_t *) pixels;
}

/* Three planes in 1/16 steps of an 8-bit value, plus one line of scratch. */
static uint16_t *alloc_planes(void) {
    return heap_caps_malloc((3 * GLASS_PLANE + GLASS_LOW) * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void ui_glass_init(const lv_image_dsc_t *wallpaper) {
    if (s_ready || wallpaper == NULL || wallpaper->header.w != GLASS_SIZE || wallpaper->header.h != GLASS_SIZE ||
        wallpaper->header.cf != LV_COLOR_FORMAT_RGB565) {
        return;
    }
    const int64_t started = esp_timer_get_time();
    (void) started; /* Unused when info logs are compiled out. */
    const size_t image_bytes = GLASS_SIZE * GLASS_SIZE * sizeof(uint16_t);
    uint16_t *planes = alloc_planes();
    uint16_t *clear = heap_caps_malloc(image_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint16_t *dim = heap_caps_malloc(image_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (planes == NULL || clear == NULL || dim == NULL) {
        ESP_LOGW(TAG, "No memory for glass; using solid surfaces");
        heap_caps_free(planes);
        heap_caps_free(clear);
        heap_caps_free(dim);
        return;
    }
    /* Average each 4x4 block: the sum of 16 8-bit values is the mean in 1/16 steps. */
    const uint16_t *source = (const uint16_t *) wallpaper->data;
    for (int y = 0; y < GLASS_LOW; ++y) {
        for (int x = 0; x < GLASS_LOW; ++x) {
            uint32_t r = 0, g = 0, b = 0;
            for (int dy = 0; dy < GLASS_SCALE; ++dy) {
                const uint16_t *line = source + (y * GLASS_SCALE + dy) * GLASS_SIZE + x * GLASS_SCALE;
                for (int dx = 0; dx < GLASS_SCALE; ++dx) {
                    uint32_t cr, cg, cb;
                    unpack(line[dx], &cr, &cg, &cb);
                    r += cr;
                    g += cg;
                    b += cb;
                }
            }
            planes[y * GLASS_LOW + x] = (uint16_t) r;
            planes[GLASS_PLANE + y * GLASS_LOW + x] = (uint16_t) g;
            planes[2 * GLASS_PLANE + y * GLASS_LOW + x] = (uint16_t) b;
        }
    }
    blur_planes(planes, GLASS_BLUR_RADIUS);
    uint16_t *const outputs[2] = {clear, dim};
    const uint32_t keeps[2] = {GLASS_CLEAR_KEEP, GLASS_DIM_KEEP};
    const uint32_t tints[2] = {GLASS_CLEAR_TINT, GLASS_DIM_TINT};
    render_outputs(planes, 2, outputs, keeps, tints);
    heap_caps_free(planes);
    describe(&s_glass[0], clear);
    describe(&s_glass[1], dim);
    s_ready = true;
    ESP_LOGI(TAG, "Frosted glass ready in %lld ms; %u KiB PSRAM free",
             (long long) ((esp_timer_get_time() - started) / 1000),
             (unsigned) (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}

int ui_glass_build_backdrop(const uint16_t *pixels, size_t size) {
    if (pixels == NULL || size == 0) return -1;
    const int target = s_backdrop_delivered == 0 ? 1 : 0;
    if (s_backdrop_pixels[target] == NULL) {
        s_backdrop_pixels[target] = heap_caps_malloc(GLASS_SIZE * GLASS_SIZE * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_backdrop_pixels[target] == NULL) {
            ESP_LOGW(TAG, "No memory for the artwork backdrop");
            return -1;
        }
    }
    uint16_t *planes = alloc_planes();
    if (planes == NULL) return -1;
    /* Sample the cover at each low-resolution cell centre (nearest pixel),
     * stored like the wallpaper planes in 1/16 steps. */
    for (int y = 0; y < GLASS_LOW; ++y) {
        const size_t sy = ((size_t) y * 2 + 1) * size / (2 * GLASS_LOW);
        for (int x = 0; x < GLASS_LOW; ++x) {
            const size_t sx = ((size_t) x * 2 + 1) * size / (2 * GLASS_LOW);
            uint32_t r, g, b;
            unpack(pixels[sy * size + sx], &r, &g, &b);
            planes[y * GLASS_LOW + x] = (uint16_t) (r * 16);
            planes[GLASS_PLANE + y * GLASS_LOW + x] = (uint16_t) (g * 16);
            planes[2 * GLASS_PLANE + y * GLASS_LOW + x] = (uint16_t) (b * 16);
        }
    }
    blur_planes(planes, BACKDROP_BLUR_RADIUS);
    uint16_t *const outputs[1] = {s_backdrop_pixels[target]};
    const uint32_t keeps[1] = {BACKDROP_KEEP};
    const uint32_t tints[1] = {BACKDROP_TINT};
    render_outputs(planes, 1, outputs, keeps, tints);
    heap_caps_free(planes);
    describe(&s_backdrop[target], s_backdrop_pixels[target]);
    return target;
}

void ui_glass_deliver_backdrop(int index) {
    s_backdrop_delivered = index;
}

const lv_image_dsc_t *ui_glass_show_backdrop(bool show, const lv_image_dsc_t *wallpaper) {
    s_backdrop_shown = show ? s_backdrop_delivered : -1;
    return s_backdrop_shown >= 0 ? &s_backdrop[s_backdrop_shown] : wallpaper;
}

static void glass_draw_cb(lv_event_t *event) {
    lv_obj_t *obj = lv_event_get_current_target(event);
    const ui_glass_style_t *style = lv_event_get_user_data(event);
    ui_glass_t kind = style->kind;
    if (kind == UI_GLASS_TAB) kind = lv_obj_has_state(obj, LV_STATE_CHECKED) ? UI_GLASS_CLEAR : UI_GLASS_DIM;

    lv_layer_t *layer = lv_event_get_layer(event);
    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);
    const int32_t radius = lv_obj_get_style_radius(obj, LV_PART_MAIN);

    lv_area_t clip;
    if (!lv_area_intersect(&clip, &layer->_clip_area, &coords)) return;
    if (!s_ready && s_backdrop_shown < 0) {
        lv_draw_rect_dsc_t rect;
        lv_draw_rect_dsc_init(&rect);
        rect.bg_color = lv_color_hex(kind == UI_GLASS_DIM ? UI_COLOR_SURFACE : UI_COLOR_CONTROL);
        rect.radius = radius;
        lv_draw_rect(layer, &rect, &coords);
        return;
    }
    /* The pixels map from the full screen, while image_area (the object)
     * shapes the rounded corners; the clip keeps the copy inside the object. */
    lv_draw_image_dsc_t image;
    lv_draw_image_dsc_init(&image);
    image.base.layer = layer;
    image.src = s_backdrop_shown >= 0 ? &s_backdrop[s_backdrop_shown] : &s_glass[kind == UI_GLASS_DIM ? 1 : 0];
    image.image_area = coords;
    image.clip_radius = radius;
    const lv_area_t screen = {0, 0, GLASS_SIZE - 1, GLASS_SIZE - 1};
    const lv_area_t original = layer->_clip_area;
    layer->_clip_area = clip;
    lv_draw_image(layer, &image, &screen);
    if (s_backdrop_shown >= 0) {
        /* A rounded overlay, not an image recolor, so the corners stay
         * shaped like the surface. */
        lv_draw_rect_dsc_t shade;
        lv_draw_rect_dsc_init(&shade);
        shade.base.layer = layer;
        shade.bg_color = lv_color_black();
        shade.bg_opa = kind == UI_GLASS_DIM ? BACKDROP_DIM_SHADE : BACKDROP_CLEAR_SHADE;
        shade.radius = radius;
        lv_draw_rect(layer, &shade, &coords);
    }
    layer->_clip_area = original;
}

void ui_glass_apply(lv_obj_t *obj, const ui_glass_style_t *style) {
    lv_obj_add_event_cb(obj, glass_draw_cb, LV_EVENT_DRAW_MAIN_BEGIN, (void *) style);
}
