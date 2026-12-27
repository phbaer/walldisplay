#include "walldisplay/media_browser.h"

#include "walldisplay/media_artwork.h"
#include "walldisplay/media_index.h"
#include "walldisplay/mqtt_receive.h"
#include "walldisplay/panel_commands.h"
#include "walldisplay/ui_actions.h"
#include "walldisplay/ui_theme.h"

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <new>

namespace {

constexpr const char *kTag = "media_browser";
constexpr size_t kWindow = MEDIA_BROWSER_WINDOW;
constexpr size_t kPageMax = 8;          /* Items per Home Assistant response. */
constexpr size_t kStackDepth = 12;
constexpr uint32_t kTimeoutMs = 8000;
constexpr int32_t kHeaderHeight = 60;
constexpr int32_t kStripHeight = 56;
constexpr int32_t kListHeight = UI_SCREEN_SIZE - kHeaderHeight - kStripHeight;
constexpr int32_t kEdgeThreshold = 160;  /* Load the next page this close to an edge. */

/* List rows. */
constexpr int32_t kRowHeight = 64;
constexpr int32_t kRowArt = 48;
constexpr int32_t kRowTextX = 74;
/* Cover grid: four columns of 104 px covers. */
constexpr size_t kGridColumns = 4;
constexpr int32_t kGridCover = MEDIA_THUMBNAIL_MAX_SIZE;
constexpr int32_t kGridGap = 12;
constexpr int32_t kGridSidePad = (UI_SCREEN_SIZE - (int32_t)kGridColumns * kGridCover - ((int32_t)kGridColumns - 1) * kGridGap) / 2;
constexpr int32_t kGridTitleHeight = 46;
/* Letter strip on the right of alphabetical folders. The covers move closer
 * together to keep four columns beside it. */
constexpr int32_t kIndexWidth = 36;
constexpr int32_t kIndexPitchMax = 24;
constexpr int32_t kIndexBubble = 72;
constexpr int32_t kIndexGridGap = 6;
constexpr int32_t kIndexGridPadLeft = 8;
constexpr int32_t kIndexGridPadRight = UI_SCREEN_SIZE - kIndexWidth - kIndexGridPadLeft -
                                       (int32_t)kGridColumns * kGridCover - ((int32_t)kGridColumns - 1) * kIndexGridGap;
static_assert(kIndexGridPadRight >= 0, "Four covers must fit beside the letter strip");
constexpr size_t kThumbnailStride = (size_t)MEDIA_THUMBNAIL_MAX_SIZE * MEDIA_THUMBNAIL_MAX_SIZE;

struct Item {
    char title[80];
    char type[65];
    char id[257];
    char media_class[24];
    bool can_expand;
    bool can_play;
    bool has_thumbnail;
    bool thumbnail_ready;
    uint16_t *thumbnail;  /* Owned by the window pool; moves with the item. */
};

struct Page {
    char title[80];
    char children_class[24];
    char thumbnail_base[320];
    Item items[kPageMax];
    size_t count;
    size_t offset;
    size_t total;
    media_index_t index;
    bool failed;
};

struct Location {
    char type[65];
    char id[257];
    char title[80];
    size_t anchor;  /* Absolute index of the first visible item. */
};

struct Cell {
    lv_obj_t *root;
    lv_obj_t *art;
    lv_obj_t *icon;
    lv_obj_t *image;
    lv_obj_t *title;
    lv_obj_t *chevron;
    lv_obj_t *play;
    lv_obj_t *divider;
    lv_image_dsc_t dsc;
};

enum class Request { None, Replace, Append, Prepend };

struct Anchor {
    bool valid;
    size_t index;
    int32_t dy;
};

const char *icon_for(const Item &item) {
    struct Mapping { const char *media_class; const char *icon; };
    static const Mapping mappings[] = {
        {"album", UI_ICON_ALBUM}, {"artist", UI_ICON_ARTIST}, {"composer", UI_ICON_PEOPLE},
        {"contributing_artist", UI_ICON_PEOPLE}, {"playlist", UI_ICON_PLAYLIST}, {"track", UI_ICON_MUSIC},
        {"music", UI_ICON_MUSIC}, {"podcast", UI_ICON_PODCAST}, {"episode", UI_ICON_MICROPHONE},
        {"channel", UI_ICON_RADIO}, {"genre", UI_ICON_GENRE}, {"movie", UI_ICON_MOVIE},
        {"video", UI_ICON_MOVIE}, {"tv_show", UI_ICON_TV}, {"season", UI_ICON_TV},
        {"image", UI_ICON_IMAGE}, {"game", UI_ICON_GAME}, {"app", UI_ICON_APPS},
        {"url", UI_ICON_LINK}, {"directory", UI_ICON_FOLDER},
    };
    for (const auto &mapping : mappings)
        if (std::strcmp(item.media_class, mapping.media_class) == 0) return mapping.icon;
    return item.can_expand ? UI_ICON_FOLDER : UI_ICON_MUSIC;
}

/* Folders whose children are recognised by their cover art use the grid. */
bool grid_class(const char *media_class) {
    static const char *const classes[] = {"album", "artist", "playlist", "podcast", "movie", "tv_show", "season"};
    for (const char *candidate : classes)
        if (std::strcmp(media_class, candidate) == 0) return true;
    return false;
}

bool copy_string(const cJSON *object, const char *key, char *dest, size_t capacity, bool required) {
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsString(value) || value->valuestring == nullptr) {
        dest[0] = '\0';
        return !required;
    }
    const size_t length = std::strlen(value->valuestring);
    if (length >= capacity) return false;
    std::memcpy(dest, value->valuestring, length + 1);
    return true;
}

/* Copy a display title, cutting on a UTF-8 code-point boundary. */
bool copy_title(const cJSON *object, const char *key, char *dest, size_t capacity) {
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsString(value) || value->valuestring == nullptr || capacity == 0) return false;
    const size_t length = std::strlen(value->valuestring);
    size_t copy_length = length < capacity - 1 ? length : capacity - 1;
    while (copy_length < length && copy_length > 0 &&
           ((static_cast<unsigned char>(value->valuestring[copy_length]) & 0xc0) == 0x80)) --copy_length;
    std::memcpy(dest, value->valuestring, copy_length);
    dest[copy_length] = '\0';
    return true;
}

bool parse_size(const cJSON *object, const char *key, size_t *out) {
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(object, key);
    if (!cJSON_IsNumber(value) || value->valuedouble < 0 || value->valuedouble > 1000000) return false;
    *out = static_cast<size_t>(value->valuedouble);
    return true;
}

/* Parse and validate one browse response; see docs/reference/mqtt-contract.md. */
bool parse_page(const char *text, Page *page) {
    std::memset(page, 0, sizeof(*page));
    cJSON *root = cJSON_ParseWithLength(text, strnlen(text, MQTT_RX_PAYLOAD_SIZE));
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); return false; }
    bool valid = copy_title(root, "title", page->title, sizeof(page->title)) &&
                 parse_size(root, "offset", &page->offset) && parse_size(root, "total", &page->total);
    /* Optional, added for icons and thumbnails; unknown values fall back. */
    if (valid && !copy_string(root, "children_media_class", page->children_class, sizeof(page->children_class), false))
        page->children_class[0] = '\0';
    if (valid && !copy_string(root, "thumbnail_base", page->thumbnail_base, sizeof(page->thumbnail_base), false))
        page->thumbnail_base[0] = '\0';
    if (std::strncmp(page->thumbnail_base, "http://", 7) != 0 && std::strncmp(page->thumbnail_base, "https://", 8) != 0)
        page->thumbnail_base[0] = '\0';
    /* Optional: an invalid index only hides the letter strip. */
    if (valid) media_index_parse(cJSON_GetObjectItemCaseSensitive(root, "index"), page->total, &page->index);
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(root, "items");
    const cJSON *error = cJSON_GetObjectItemCaseSensitive(root, "error");
    if (valid && cJSON_IsArray(items)) {
        const cJSON *entry = nullptr;
        cJSON_ArrayForEach(entry, items) {
            if (page->count >= kPageMax) { valid = false; break; }
            Item &item = page->items[page->count];
            const cJSON *can_expand = cJSON_GetObjectItemCaseSensitive(entry, "can_expand");
            const cJSON *can_play = cJSON_GetObjectItemCaseSensitive(entry, "can_play");
            if (!copy_title(entry, "title", item.title, sizeof(item.title)) ||
                !copy_string(entry, "media_content_type", item.type, sizeof(item.type), true) ||
                !copy_string(entry, "media_content_id", item.id, sizeof(item.id), true) ||
                !cJSON_IsBool(can_expand) || !cJSON_IsBool(can_play)) { valid = false; break; }
            if (!copy_string(entry, "media_class", item.media_class, sizeof(item.media_class), false))
                item.media_class[0] = '\0';
            item.can_expand = cJSON_IsTrue(can_expand);
            item.can_play = cJSON_IsTrue(can_play);
            item.has_thumbnail = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry, "thumbnail"));
            ++page->count;
        }
    } else if (!cJSON_IsString(error)) {
        valid = false;
    }
    page->failed = cJSON_IsString(error) && error->valuestring != nullptr && error->valuestring[0] != '\0';
    cJSON_Delete(root);
    return valid;
}

lv_obj_t *create_flat_icon_button(lv_obj_t *parent, const char *icon, int32_t size) {
    lv_obj_t *button = lv_button_create(parent);
    style_flat_button(button);
    lv_obj_set_size(button, size, size);
    lv_obj_t *label = create_icon_label(button, icon, UI_COLOR_TEXT);
    lv_obj_center(label);
    return button;
}

lv_obj_t *create_status_row(lv_obj_t *parent) {
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 48);
    lv_obj_set_scrollable(row, false);
    lv_obj_t *label = lv_label_create(row);
    lv_obj_set_style_text_font(label, font_ui_16(), 0);
    lv_obj_set_style_text_color(label, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
    lv_obj_center(label);
    lv_obj_set_hidden(row, true);
    return row;
}

class MediaBrowser {
public:
    esp_err_t create(lv_obj_t *screen) {
        panel_ = lv_obj_create(screen);
        style_attached(panel_, UI_COLOR_SURFACE_ALT);
        lv_obj_set_style_bg_opa(panel_, LV_OPA_TRANSP, 0);
        ui_glass_apply(panel_, &UI_GLASS_SHEET);  /* Frosted wallpaper behind the list. */
        lv_obj_set_size(panel_, UI_SCREEN_SIZE, UI_SCREEN_SIZE);
        lv_obj_set_scrollable(panel_, false);
        lv_obj_set_hidden(panel_, true);

        create_header();
        create_list();
        create_strip();
        create_index();

        status_ = lv_label_create(panel_);
        lv_obj_set_width(status_, UI_SCREEN_SIZE - 64);
        lv_obj_set_style_text_align(status_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(status_, font_ui_16(), 0);
        lv_obj_set_style_text_color(status_, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
        lv_obj_align(status_, LV_ALIGN_CENTER, 0, -20);
        retry_ = lv_button_create(panel_);
        style_button(retry_);
        lv_obj_set_size(retry_, 140, UI_TOUCH_TARGET);
        lv_obj_align(retry_, LV_ALIGN_CENTER, 0, 40);
        lv_obj_add_event_cb(retry_, retry_cb, LV_EVENT_CLICKED, this);
        lv_obj_t *retry_label = lv_label_create(retry_);
        lv_label_set_text(retry_label, "Try again");
        lv_obj_set_style_text_font(retry_label, font_ui_16(), 0);
        lv_obj_set_style_text_color(retry_label, lv_color_hex(UI_COLOR_TEXT), 0);
        lv_obj_center(retry_label);

        timer_ = lv_timer_create(timeout_cb, kTimeoutMs, this);
        if (timer_ == nullptr) return ESP_ERR_NO_MEM;
        lv_timer_pause(timer_);
        render();
        return ESP_OK;
    }

    void open(media_browser_section_t section) {
        if (pool_ == nullptr) {
            pool_ = static_cast<uint16_t *>(heap_caps_malloc(kWindow * kThumbnailStride * sizeof(uint16_t),
                                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
            if (pool_ == nullptr) ESP_LOGW(kTag, "No memory for thumbnails; showing icons only");
        }
        for (size_t i = 0; i < kWindow; ++i) items_[i].thumbnail = pool_ ? pool_ + i * kThumbnailStride : nullptr;
        open_ = true;
        depth_ = 0;
        if (section == MEDIA_BROWSER_FAVORITES) {
            /* Home Assistant resolves this to the player's own favourites. */
            std::snprintf(type_, sizeof(type_), "%s", MEDIA_BROWSER_FAVORITES_ID);
            std::snprintf(id_, sizeof(id_), "%s", MEDIA_BROWSER_FAVORITES_ID);
            std::snprintf(title_, sizeof(title_), "Favourites");
        } else {
            type_[0] = id_[0] = '\0';
            std::snprintf(title_, sizeof(title_), "Music library");
        }
        forget_index();
        lv_obj_move_foreground(panel_);
        lv_obj_set_hidden(panel_, false);
        request(Request::Replace, 0, 0);
    }

    void close() {
        open_ = false;
        request_ = Request::None;
        lv_timer_pause(timer_);
        ++generation_;
        media_thumbnails_begin(generation_, "");
        count_ = 0;
        lv_obj_set_hidden(bubble_, true);
        lv_obj_set_hidden(panel_, true);
        /* Return the thumbnail pool; the browser is used only occasionally. */
        for (auto &item : items_) item.thumbnail = nullptr;
        heap_caps_free(pool_);
        pool_ = nullptr;
    }

    bool is_open() const { return open_; }

    /* Called from the MQTT task: parse outside the LVGL lock. */
    esp_err_t set_response(const char *json) {
        if (json == nullptr) return ESP_ERR_INVALID_ARG;
        if (!parse_page(json, &incoming_)) return ESP_ERR_INVALID_ARG;
        if (!lvgl_port_lock(0)) return ESP_ERR_TIMEOUT;
        apply(incoming_);
        lvgl_port_unlock();
        return ESP_OK;
    }

    esp_err_t set_thumbnail(uint32_t generation, uint32_t index, const uint16_t *pixels, uint16_t size) {
        if (pixels == nullptr || size == 0 || size > MEDIA_THUMBNAIL_MAX_SIZE) return ESP_ERR_INVALID_ARG;
        if (!lvgl_port_lock(0)) return ESP_ERR_TIMEOUT;
        if (open_ && generation == generation_ && size == thumbnail_size_ &&
            index >= window_offset_ && index < window_offset_ + count_) {
            Item &item = items_[index - window_offset_];
            if (item.thumbnail != nullptr) {
                std::memcpy(item.thumbnail, pixels, static_cast<size_t>(size) * size * sizeof(uint16_t));
                item.thumbnail_ready = true;
                render_cell(index - window_offset_);
            }
        }
        lvgl_port_unlock();
        return ESP_OK;
    }

    esp_err_t set_now_playing(const char *title, const char *artist, bool playing) {
        if (!lvgl_port_lock(0)) return ESP_ERR_TIMEOUT;
        const bool has_title = title != nullptr && title[0] != '\0';
        const bool has_artist = artist != nullptr && artist[0] != '\0';
        if (has_title && has_artist) lv_label_set_text_fmt(strip_label_, "%s  ·  %s", title, artist);
        else lv_label_set_text(strip_label_, has_title ? title : "Nothing playing");
        lv_label_set_text(lv_obj_get_child(strip_play_, 0), playing ? UI_ICON_PAUSE : UI_ICON_PLAY);
        lvgl_port_unlock();
        return ESP_OK;
    }

private:
    void create_header() {
        lv_obj_t *header = lv_obj_create(panel_);
        style_attached(header, UI_COLOR_SURFACE);
        lv_obj_set_style_bg_opa(header, LV_OPA_TRANSP, 0);
        ui_glass_apply(header, &UI_GLASS_BAR_TOP);
        lv_obj_set_size(header, UI_SCREEN_SIZE, kHeaderHeight);
        lv_obj_set_style_border_side(header, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_width(header, 1, 0);
        lv_obj_set_style_border_color(header, lv_color_hex(UI_COLOR_BORDER), 0);
        lv_obj_set_scrollable(header, false);
        lv_obj_align(header, LV_ALIGN_TOP_MID, 0, 0);

        back_ = create_flat_icon_button(header, UI_ICON_CHEVRON_LEFT, UI_TOUCH_TARGET);
        lv_obj_align(back_, LV_ALIGN_LEFT_MID, 2, 0);
        lv_obj_add_event_cb(back_, back_cb, LV_EVENT_CLICKED, this);
        lv_obj_t *close = create_flat_icon_button(header, UI_ICON_CLOSE, UI_TOUCH_TARGET);
        lv_obj_align(close, LV_ALIGN_RIGHT_MID, -2, 0);
        lv_obj_add_event_cb(close, close_cb, LV_EVENT_CLICKED, this);

        heading_ = lv_label_create(header);
        lv_obj_set_width(heading_, UI_SCREEN_SIZE - 2 * (UI_TOUCH_TARGET + 8));
        lv_label_set_long_mode(heading_, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(heading_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(heading_, font_ui_22(), 0);
        lv_obj_set_style_text_color(heading_, lv_color_hex(UI_COLOR_TEXT), 0);
        lv_obj_center(heading_);
    }

    void create_list() {
        list_ = lv_obj_create(panel_);
        lv_obj_remove_style_all(list_);
        lv_obj_set_size(list_, UI_SCREEN_SIZE, kListHeight);
        /* Left, so that making room for the letters keeps the content in place. */
        lv_obj_align(list_, LV_ALIGN_TOP_LEFT, 0, kHeaderHeight);
        lv_obj_set_scroll_dir(list_, LV_DIR_VER);
        style_scrollbar(list_);
        lv_obj_set_layout(list_, LV_LAYOUT_FLEX);
        lv_obj_set_flex_flow(list_, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_add_event_cb(list_, scroll_cb, LV_EVENT_SCROLL, this);
        lv_obj_add_event_cb(list_, scroll_cb, LV_EVENT_SCROLL_END, this);

        top_row_ = create_status_row(list_);
        for (size_t i = 0; i < kWindow; ++i) create_cell(i);
        bottom_row_ = create_status_row(list_);
        lv_obj_set_clickable(top_row_, true);
        lv_obj_set_clickable(bottom_row_, true);
        lv_obj_add_event_cb(top_row_, edge_retry_cb, LV_EVENT_CLICKED, this);
        lv_obj_add_event_cb(bottom_row_, edge_retry_cb, LV_EVENT_CLICKED, this);
    }

    void create_cell(size_t index) {
        Cell &cell = cells_[index];
        cell.root = lv_obj_create(list_);
        lv_obj_remove_style_all(cell.root);
        lv_obj_set_scrollable(cell.root, false);
        lv_obj_set_clickable(cell.root, true);
        lv_obj_set_style_bg_color(cell.root, lv_color_hex(UI_COLOR_CONTROL_PRESSED), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(cell.root, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_radius(cell.root, 10, 0);
        lv_obj_add_event_cb(cell.root, cell_cb, LV_EVENT_CLICKED, this);

        cell.art = lv_obj_create(cell.root);
        lv_obj_remove_style_all(cell.art);
        lv_obj_set_scrollable(cell.art, false);
        lv_obj_set_clickable(cell.art, false);
        lv_obj_set_style_bg_color(cell.art, lv_color_hex(UI_COLOR_CONTROL), 0);
        lv_obj_set_style_bg_opa(cell.art, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(cell.art, 8, 0);
        lv_obj_set_style_clip_corner(cell.art, true, 0);
        cell.icon = create_icon_label(cell.art, UI_ICON_MUSIC, UI_COLOR_TEXT_MUTED);
        lv_obj_center(cell.icon);
        cell.image = lv_image_create(cell.art);
        lv_obj_set_clickable(cell.image, false);
        lv_obj_set_hidden(cell.image, true);

        cell.title = lv_label_create(cell.root);
        lv_label_set_long_mode(cell.title, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(cell.title, font_ui_16(), 0);
        lv_obj_set_style_text_color(cell.title, lv_color_hex(UI_COLOR_TEXT), 0);

        cell.chevron = create_icon_label(cell.root, UI_ICON_CHEVRON_RIGHT, UI_COLOR_TEXT_MUTED);
        lv_obj_set_style_text_opa(cell.chevron, LV_OPA_70, 0);

        cell.play = lv_button_create(cell.root);
        style_flat_button(cell.play);
        lv_obj_set_style_radius(cell.play, LV_RADIUS_CIRCLE, 0);
        lv_obj_add_event_cb(cell.play, play_cb, LV_EVENT_CLICKED, this);
        lv_obj_t *play_icon = create_icon_label(cell.play, UI_ICON_PLAY, UI_COLOR_TEXT);
        lv_obj_center(play_icon);

        cell.divider = lv_obj_create(cell.root);
        lv_obj_remove_style_all(cell.divider);
        lv_obj_set_style_bg_color(cell.divider, lv_color_hex(UI_COLOR_BORDER), 0);
        lv_obj_set_style_bg_opa(cell.divider, LV_OPA_COVER, 0);
        lv_obj_set_clickable(cell.divider, false);

        cell.dsc = {};
        cell.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        cell.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        lv_obj_set_hidden(cell.root, true);
    }

    void create_strip() {
        lv_obj_t *strip = lv_obj_create(panel_);
        style_attached(strip, UI_COLOR_SURFACE);
        lv_obj_set_style_bg_opa(strip, LV_OPA_TRANSP, 0);
        ui_glass_apply(strip, &UI_GLASS_BAR_BOTTOM);
        lv_obj_set_size(strip, UI_SCREEN_SIZE, kStripHeight);
        lv_obj_set_style_border_side(strip, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_width(strip, 1, 0);
        lv_obj_set_style_border_color(strip, lv_color_hex(UI_COLOR_BORDER), 0);
        lv_obj_set_scrollable(strip, false);
        lv_obj_align(strip, LV_ALIGN_BOTTOM_MID, 0, 0);
        lv_obj_t *note = create_icon_label(strip, UI_ICON_MUSIC, UI_COLOR_ACCENT);
        lv_obj_align(note, LV_ALIGN_LEFT_MID, 16, 0);
        strip_label_ = lv_label_create(strip);
        lv_obj_set_width(strip_label_, UI_SCREEN_SIZE - 56 - UI_TOUCH_TARGET - 12);
        lv_label_set_long_mode(strip_label_, LV_LABEL_LONG_DOT);
        lv_label_set_text(strip_label_, "Nothing playing");
        lv_obj_set_style_text_font(strip_label_, font_ui_16(), 0);
        lv_obj_set_style_text_color(strip_label_, lv_color_hex(UI_COLOR_TEXT), 0);
        lv_obj_align(strip_label_, LV_ALIGN_LEFT_MID, 54, 0);
        strip_play_ = create_flat_icon_button(strip, UI_ICON_PLAY, UI_TOUCH_TARGET - 4);
        lv_obj_align(strip_play_, LV_ALIGN_RIGHT_MID, -4, 0);
        lv_obj_add_event_cb(strip_play_, strip_play_cb, LV_EVENT_CLICKED, this);
    }

    void create_index() {
        index_strip_ = lv_obj_create(panel_);
        lv_obj_remove_style_all(index_strip_);
        lv_obj_set_size(index_strip_, kIndexWidth, kListHeight);
        lv_obj_align(index_strip_, LV_ALIGN_TOP_RIGHT, 0, kHeaderHeight);
        lv_obj_set_scrollable(index_strip_, false);
        lv_obj_set_clickable(index_strip_, true);
        for (const lv_event_code_t code : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST})
            lv_obj_add_event_cb(index_strip_, index_cb, code, this);
        for (auto &label : index_labels_) {
            label = lv_label_create(index_strip_);
            lv_obj_set_style_text_font(label, font_ui_13(), 0);
            lv_obj_set_style_text_color(label, lv_color_hex(UI_COLOR_TEXT), 0);
            lv_obj_set_clickable(label, false);
        }

        /* Shows the letter beside the finger that covers it. */
        bubble_ = lv_obj_create(panel_);
        style_panel(bubble_, UI_COLOR_ACCENT_FILL, 16);
        lv_obj_set_size(bubble_, kIndexBubble, kIndexBubble);
        lv_obj_set_scrollable(bubble_, false);
        lv_obj_set_clickable(bubble_, false);
        lv_obj_t *letter = lv_label_create(bubble_);
        lv_obj_set_style_text_font(letter, font_ui_22(), 0);
        lv_obj_set_style_text_color(letter, lv_color_hex(UI_COLOR_TEXT), 0);
        lv_obj_center(letter);
        lv_obj_set_hidden(bubble_, true);
    }

    /* ---- Layout ---------------------------------------------------------- */

    size_t columns() const { return grid_ ? kGridColumns : 1; }
    int32_t list_width() const { return UI_SCREEN_SIZE - (index_.count > 0 ? kIndexWidth : 0); }

    /* A new folder: its first response brings the index, if it has one. */
    void forget_index() {
        index_.count = 0;
        index_known_ = false;
    }

    void layout_index() {
        if (index_.count == 0) return;
        const int32_t fitting = kListHeight / static_cast<int32_t>(index_.count);
        index_pitch_ = fitting < kIndexPitchMax ? fitting : kIndexPitchMax;
        index_top_ = (kListHeight - index_pitch_ * static_cast<int32_t>(index_.count)) / 2;
        const int32_t line = lv_font_get_line_height(font_ui_13());
        for (size_t i = 0; i < MEDIA_INDEX_MAX; ++i) {
            lv_obj_set_hidden(index_labels_[i], i >= index_.count);
            if (i >= index_.count) continue;
            lv_label_set_text(index_labels_[i], index_.entries[i].label);
            lv_obj_align(index_labels_[i], LV_ALIGN_TOP_MID, 0,
                         index_top_ + static_cast<int32_t>(i) * index_pitch_ + (index_pitch_ - line) / 2);
        }
    }

    void apply_mode() {
        thumbnail_size_ = grid_ ? kGridCover : kRowArt;
        const bool indexed = index_.count > 0;
        lv_obj_set_width(list_, list_width());
        lv_obj_set_scrollbar_mode(list_, indexed ? LV_SCROLLBAR_MODE_OFF : LV_SCROLLBAR_MODE_AUTO);
        if (grid_) {
            lv_obj_set_style_pad_left(list_, indexed ? kIndexGridPadLeft : kGridSidePad, 0);
            lv_obj_set_style_pad_right(list_, indexed ? kIndexGridPadRight : kGridSidePad, 0);
            lv_obj_set_style_pad_ver(list_, kGridGap, 0);
            lv_obj_set_style_pad_column(list_, indexed ? kIndexGridGap : kGridGap, 0);
            lv_obj_set_style_pad_row(list_, kGridGap, 0);
        } else {
            lv_obj_set_style_pad_all(list_, 0, 0);
            lv_obj_set_style_pad_column(list_, 0, 0);
            lv_obj_set_style_pad_row(list_, 0, 0);
        }
        for (auto &cell : cells_) {
            cell.dsc.header.w = static_cast<uint32_t>(thumbnail_size_);
            cell.dsc.header.h = static_cast<uint32_t>(thumbnail_size_);
            cell.dsc.header.stride = static_cast<uint32_t>(thumbnail_size_ * 2);
            cell.dsc.data_size = static_cast<uint32_t>(thumbnail_size_ * thumbnail_size_ * 2);
            lv_obj_set_size(cell.image, thumbnail_size_, thumbnail_size_);
            lv_obj_center(cell.image);
            if (grid_) {
                lv_obj_set_size(cell.root, kGridCover, kGridCover + kGridTitleHeight + 4);
                lv_obj_set_size(cell.art, kGridCover, kGridCover);
                lv_obj_align(cell.art, LV_ALIGN_TOP_MID, 0, 0);
                lv_obj_set_size(cell.title, kGridCover, kGridTitleHeight);
                lv_obj_set_style_text_align(cell.title, LV_TEXT_ALIGN_CENTER, 0);
                lv_obj_align(cell.title, LV_ALIGN_TOP_MID, 0, kGridCover + 4);
                lv_obj_set_size(cell.play, 44, 44);
                lv_obj_set_style_bg_color(cell.play, lv_color_hex(UI_COLOR_ACCENT_FILL), 0);
                lv_obj_set_style_bg_opa(cell.play, LV_OPA_COVER, 0);
                lv_obj_align(cell.play, LV_ALIGN_TOP_RIGHT, -4, kGridCover - 48);
                lv_obj_set_hidden(cell.divider, true);
            } else {
                lv_obj_set_size(cell.root, LV_PCT(100), kRowHeight);
                lv_obj_set_size(cell.art, kRowArt, kRowArt);
                lv_obj_align(cell.art, LV_ALIGN_LEFT_MID, 14, 0);
                lv_obj_set_height(cell.title, lv_font_get_line_height(font_ui_16()));
                lv_obj_set_style_text_align(cell.title, LV_TEXT_ALIGN_LEFT, 0);
                lv_obj_set_size(cell.play, UI_TOUCH_TARGET, UI_TOUCH_TARGET);
                lv_obj_set_style_bg_opa(cell.play, LV_OPA_TRANSP, 0);
                lv_obj_align(cell.play, LV_ALIGN_RIGHT_MID, -40, 0);
                lv_obj_align(cell.chevron, LV_ALIGN_RIGHT_MID, -16, 0);
                lv_obj_set_size(cell.divider, list_width() - kRowTextX, 1);
                lv_obj_align(cell.divider, LV_ALIGN_BOTTOM_LEFT, kRowTextX, 0);
                lv_obj_set_hidden(cell.divider, false);
            }
        }
    }

    void render_cell(size_t index) {
        Cell &cell = cells_[index];
        if (index >= count_) {
            lv_obj_set_hidden(cell.root, true);
            return;
        }
        Item &item = items_[index];
        lv_label_set_text(cell.title, item.title);
        lv_label_set_text(cell.icon, icon_for(item));
        if (item.thumbnail_ready && item.thumbnail != nullptr) {
            cell.dsc.data = reinterpret_cast<const uint8_t *>(item.thumbnail);
            lv_image_set_src(cell.image, &cell.dsc);
            lv_obj_invalidate(cell.image);
            lv_obj_set_hidden(cell.image, false);
        } else {
            lv_obj_set_hidden(cell.image, true);
        }
        /* Folders open on tap; items that can also play get a separate play
         * target, and play-only items play on a tap of the whole row. */
        const bool separate_play = item.can_play && item.can_expand;
        lv_obj_set_hidden(cell.play, !separate_play);
        if (grid_) {
            lv_obj_set_hidden(cell.chevron, true);
        } else {
            lv_label_set_text(cell.chevron, item.can_expand ? UI_ICON_CHEVRON_RIGHT : item.can_play ? UI_ICON_PLAY : "");
            lv_obj_set_hidden(cell.chevron, false);
            const int32_t trailing = separate_play ? 40 + UI_TOUCH_TARGET : 48;
            lv_obj_set_width(cell.title, list_width() - kRowTextX - trailing - 8);
            lv_obj_align(cell.title, LV_ALIGN_LEFT_MID, kRowTextX, 0);
        }
        lv_obj_set_hidden(cell.root, false);
    }

    void set_edge_row(lv_obj_t *row, const char *text) {
        lv_label_set_text(lv_obj_get_child(row, 0), text != nullptr ? text : "");
        lv_obj_set_hidden(row, !(text != nullptr && text[0] != '\0'));
    }

    void render() {
        lv_label_set_text(heading_, title_);
        lv_obj_set_hidden(back_, depth_ == 0);

        const bool replacing = request_ == Request::Replace;
        const bool replace_failed = error_ != nullptr && error_request_ == Request::Replace;
        const char *status = replacing ? "Loading…" : replace_failed ? error_ :
                             (count_ == 0 && open_) ? "This folder is empty" : "";
        lv_label_set_text(status_, status);
        lv_obj_set_hidden(retry_, !replace_failed);
        lv_obj_set_hidden(list_, replacing || replace_failed);
        /* Stays usable while a jump loads, so another letter can be chosen. */
        lv_obj_set_hidden(index_strip_, index_.count == 0);

        for (size_t i = 0; i < kWindow; ++i) render_cell(i);
        const bool edge_error = error_ != nullptr && !replace_failed;
        set_edge_row(top_row_, request_ == Request::Prepend ? "Loading…" :
                     edge_error && error_request_ == Request::Prepend ? "Couldn't load. Tap to try again." :
                     window_offset_ > 0 ? "…" : "");
        set_edge_row(bottom_row_, request_ == Request::Append ? "Loading…" :
                     edge_error && error_request_ == Request::Append ? "Couldn't load. Tap to try again." :
                     window_offset_ + count_ < total_ ? "…" : "");
    }

    /* ---- Requests and responses ----------------------------------------- */

    void request(Request kind, size_t offset, size_t anchor) {
        if (kind == Request::Replace) {
            ++generation_;
            media_thumbnails_begin(generation_, "");
            restore_anchor_ = anchor;
        }
        request_ = kind;
        request_offset_ = offset;
        error_ = nullptr;
        if (panel_commands_media_browse(type_, id_, offset, kind == Request::Replace && !index_known_) == ESP_OK) {
            lv_timer_reset(timer_);
            lv_timer_resume(timer_);
        } else {
            fail("Couldn't reach Home Assistant");
        }
        render();
    }

    void fail(const char *message) {
        lv_timer_pause(timer_);
        error_request_ = request_;
        error_ = message;
        request_ = Request::None;
    }

    Anchor capture_anchor() const {
        const int32_t scroll = lv_obj_get_scroll_y(list_);
        for (size_t i = 0; i < count_; ++i) {
            const int32_t y = lv_obj_get_y(cells_[i].root);
            if (y + lv_obj_get_height(cells_[i].root) > scroll) return {true, window_offset_ + i, y - scroll};
        }
        return {false, 0, 0};
    }

    void scroll_to_index(size_t index, int32_t dy) {
        lv_obj_update_layout(list_);
        if (index < window_offset_ || index >= window_offset_ + count_) return;
        lv_obj_scroll_to_y(list_, lv_obj_get_y(cells_[index - window_offset_].root) - dy, LV_ANIM_OFF);
    }

    void reset_item(Item &item, const Item &source) {
        uint16_t *thumbnail = item.thumbnail;
        item = source;
        item.thumbnail = thumbnail;
        item.thumbnail_ready = false;
    }

    /* Rotate the window so that buffer ownership moves with the items. */
    void drop_front(size_t drop) {
        if (drop == 0) return;
        std::memcpy(scratch_, items_, sizeof(Item) * drop);
        std::memmove(items_, items_ + drop, sizeof(Item) * (kWindow - drop));
        std::memcpy(items_ + kWindow - drop, scratch_, sizeof(Item) * drop);
        window_offset_ += drop;
        count_ -= drop;
    }

    void shift_back(size_t shift) {
        if (shift == 0) return;
        std::memcpy(scratch_, items_ + kWindow - shift, sizeof(Item) * shift);
        std::memmove(items_ + shift, items_, sizeof(Item) * (kWindow - shift));
        std::memcpy(items_, scratch_, sizeof(Item) * shift);
    }

    void request_thumbnails(size_t first, size_t count) {
        if (!thumbnails_) return;
        for (size_t i = first; i < first + count && i < count_; ++i) {
            if (items_[i].has_thumbnail && items_[i].thumbnail != nullptr && !items_[i].thumbnail_ready)
                media_thumbnail_request(generation_, static_cast<uint32_t>(window_offset_ + i), static_cast<uint16_t>(thumbnail_size_));
        }
    }

    void replace_window(const Page &page) {
        window_offset_ = page.offset;
        count_ = page.count < kWindow ? page.count : kWindow;
        for (size_t i = 0; i < count_; ++i) reset_item(items_[i], page.items[i]);
    }

    void apply(const Page &page) {
        if (!open_ || request_ == Request::None) return;
        /* A response to an earlier request; a failure echoes its offset too. */
        if (page.offset != request_offset_) return;
        if (page.failed) {
            fail(request_ == Request::Replace ? "Couldn't open this folder" : "Couldn't load more");
            render();
            return;
        }
        lv_timer_pause(timer_);
        const Request kind = request_;
        request_ = Request::None;
        total_ = page.total;

        if (kind == Request::Replace) {
            std::snprintf(title_, sizeof(title_), "%s", page.title);
            bool any_thumbnail = false;
            for (size_t i = 0; i < page.count; ++i) any_thumbnail |= page.items[i].has_thumbnail;
            thumbnails_ = pool_ != nullptr && page.thumbnail_base[0] != '\0' && any_thumbnail;
            grid_ = thumbnails_ && grid_class(page.children_class);
            if (!index_known_) {
                index_known_ = true;
                index_ = page.index;
                layout_index();
            }
            apply_mode();
            media_thumbnails_begin(generation_, thumbnails_ ? page.thumbnail_base : "");
            replace_window(page);
            render();
            lv_obj_update_layout(list_);
            /* Below the "…" row when the folder has earlier items. */
            if (window_offset_ > 0 || restore_anchor_ > 0) scroll_to_index(restore_anchor_, 0);
            else lv_obj_scroll_to_y(list_, 0, LV_ANIM_OFF);
            request_thumbnails(0, count_);
        } else if (kind == Request::Append) {
            if (page.offset != window_offset_ + count_) { render(); return; }
            const Anchor anchor = capture_anchor();
            size_t overflow = count_ + page.count > kWindow ? count_ + page.count - kWindow : 0;
            /* Drop whole grid rows so the remaining covers keep their columns. */
            overflow = (overflow + columns() - 1) / columns() * columns();
            drop_front(overflow < count_ ? overflow : count_);
            const size_t first = count_;
            for (size_t i = 0; i < page.count && count_ < kWindow; ++i) reset_item(items_[count_++], page.items[i]);
            render();
            if (anchor.valid) scroll_to_index(anchor.index, anchor.dy);
            request_thumbnails(first, count_ - first);
        } else {
            const Anchor anchor = capture_anchor();
            if (page.offset + page.count < window_offset_ || page.offset >= window_offset_) {
                /* A shortened response left a gap: restart the window there. */
                replace_window(page);
                render();
                scroll_to_index(window_offset_ + count_ - 1, 0);
                request_thumbnails(0, count_);
            } else {
                const size_t added = window_offset_ - page.offset;
                if (count_ + added > kWindow) count_ = kWindow - added;
                shift_back(added);
                for (size_t i = 0; i < added; ++i) reset_item(items_[i], page.items[i]);
                window_offset_ = page.offset;
                count_ += added;
                render();
                if (anchor.valid) scroll_to_index(anchor.index, anchor.dy);
                request_thumbnails(0, added);
            }
        }
        maybe_load_more();
    }

    void maybe_load_more() {
        if (!open_ || request_ != Request::None || error_ != nullptr || count_ == 0) return;
        if (lv_obj_get_scroll_bottom(list_) < kEdgeThreshold && window_offset_ + count_ < total_) {
            request(Request::Append, window_offset_ + count_, 0);
        } else if (lv_obj_get_scroll_top(list_) < kEdgeThreshold && window_offset_ > 0) {
            request(Request::Prepend, window_offset_ > kPageMax ? window_offset_ - kPageMax : 0, 0);
        }
    }

    void open_item(size_t index) {
        /* A pending append always has a non-zero offset, so its late response
         * cannot be mistaken for this folder's first page. */
        if ((request_ != Request::None && request_ != Request::Append) || index >= count_ || depth_ >= kStackDepth) return;
        const Item &item = items_[index];
        Location &parent = stack_[depth_++];
        std::snprintf(parent.type, sizeof(parent.type), "%s", type_);
        std::snprintf(parent.id, sizeof(parent.id), "%s", id_);
        std::snprintf(parent.title, sizeof(parent.title), "%s", title_);
        const Anchor anchor = capture_anchor();
        parent.anchor = anchor.valid ? anchor.index : window_offset_;
        std::snprintf(type_, sizeof(type_), "%s", item.type);
        std::snprintf(id_, sizeof(id_), "%s", item.id);
        std::snprintf(title_, sizeof(title_), "%s", item.title);
        forget_index();
        request(Request::Replace, 0, 0);
    }

    void jump_to_letter(size_t letter) {
        if (letter >= index_.count) return;
        const size_t target = index_.entries[letter].offset;
        const size_t loaded_end = window_offset_ + count_;
        const bool list_visible = request_ != Request::Replace && !(error_ != nullptr && error_request_ == Request::Replace);
        /* Scroll when a full screen from the letter on is loaded already. */
        if (list_visible && target >= window_offset_ && target < loaded_end &&
            (loaded_end - target >= (grid_ ? 3 * kGridColumns : kPageMax) || loaded_end >= total_)) {
            scroll_to_index(target, 0);
            return;
        }
        /* Only the offset differs from a pending request for this folder, so
         * apply() ignores that request's late response. */
        request(Request::Replace, target / columns() * columns(), target);
    }

    void play_item(size_t index) {
        if (index >= count_ || !items_[index].can_play) return;
        const Item &item = items_[index];
        if (panel_commands_media_play(item.type, item.id) == ESP_OK)
            lv_label_set_text_fmt(strip_label_, "Starting %s…", item.title);
        else
            lv_label_set_text(strip_label_, "Couldn't start playback");
    }

    size_t cell_index(lv_obj_t *root) const {
        for (size_t i = 0; i < kWindow; ++i) if (cells_[i].root == root) return i;
        return kWindow;
    }

    /* ---- Event callbacks ------------------------------------------------ */

    static MediaBrowser *self(lv_event_t *event) { return static_cast<MediaBrowser *>(lv_event_get_user_data(event)); }

    static void cell_cb(lv_event_t *event) {
        MediaBrowser *browser = self(event);
        const size_t index = browser->cell_index(static_cast<lv_obj_t *>(lv_event_get_current_target(event)));
        if (index >= browser->count_) return;
        if (browser->items_[index].can_expand) browser->open_item(index);
        else browser->play_item(index);
    }

    static void play_cb(lv_event_t *event) {
        MediaBrowser *browser = self(event);
        lv_obj_t *button = static_cast<lv_obj_t *>(lv_event_get_current_target(event));
        browser->play_item(browser->cell_index(lv_obj_get_parent(button)));
    }

    static void back_cb(lv_event_t *event) {
        MediaBrowser *browser = self(event);
        /* Responses carry no request ID: never overlap folder requests. */
        if (browser->depth_ == 0 || browser->request_ != Request::None) return;
        const Location &parent = browser->stack_[--browser->depth_];
        std::snprintf(browser->type_, sizeof(browser->type_), "%s", parent.type);
        std::snprintf(browser->id_, sizeof(browser->id_), "%s", parent.id);
        std::snprintf(browser->title_, sizeof(browser->title_), "%s", parent.title);
        browser->forget_index();
        /* Reload the page holding the remembered item, aligned to grid rows. */
        const size_t aligned = parent.anchor / kPageMax * kPageMax;
        browser->request(Request::Replace, aligned, parent.anchor);
    }

    static void close_cb(lv_event_t *event) { self(event)->close(); }

    static void retry_cb(lv_event_t *event) {
        MediaBrowser *browser = self(event);
        browser->request(Request::Replace, browser->request_offset_, browser->restore_anchor_);
    }

    static void edge_retry_cb(lv_event_t *event) {
        MediaBrowser *browser = self(event);
        if (browser->error_ == nullptr || browser->request_ != Request::None) return;
        browser->request(browser->error_request_, browser->request_offset_, 0);
    }

    /* Slide along the letters and let go to jump: each jump is a request to
     * Home Assistant, so passing letters are only shown. */
    static void index_cb(lv_event_t *event) {
        MediaBrowser *browser = self(event);
        const lv_event_code_t code = lv_event_get_code(event);
        lv_indev_t *input = lv_indev_active();
        if (code == LV_EVENT_PRESS_LOST || input == nullptr || browser->index_.count == 0) {
            lv_obj_set_hidden(browser->bubble_, true);
            return;
        }
        lv_point_t point;
        lv_area_t strip;
        lv_indev_get_point(input, &point);
        lv_obj_get_coords(browser->index_strip_, &strip);
        const size_t letter = media_index_hit(browser->index_.count, point.y - strip.y1,
                                              browser->index_top_, browser->index_pitch_);
        if (code == LV_EVENT_RELEASED) {
            lv_obj_set_hidden(browser->bubble_, true);
            browser->jump_to_letter(letter);
            return;
        }
        if (code == LV_EVENT_PRESSING && letter == browser->bubble_letter_) return;
        browser->bubble_letter_ = letter;
        lv_label_set_text(lv_obj_get_child(browser->bubble_, 0), browser->index_.entries[letter].label);
        const int32_t center = browser->index_top_ + static_cast<int32_t>(letter) * browser->index_pitch_ + browser->index_pitch_ / 2;
        lv_obj_align(browser->bubble_, LV_ALIGN_TOP_RIGHT, -(kIndexWidth + 16),
                     kHeaderHeight + LV_CLAMP(0, center - kIndexBubble / 2, kListHeight - kIndexBubble));
        lv_obj_set_hidden(browser->bubble_, false);
    }

    static void scroll_cb(lv_event_t *event) { self(event)->maybe_load_more(); }

    static void strip_play_cb(lv_event_t *event) {
        LV_UNUSED(event);
        if (ui_actions_emit({UI_ACTION_PLAY_PAUSE, 0}) != ESP_OK) ESP_LOGW(kTag, "Play/pause could not be queued");
    }

    static void timeout_cb(lv_timer_t *timer) {
        auto *browser = static_cast<MediaBrowser *>(lv_timer_get_user_data(timer));
        if (browser->request_ == Request::None) { lv_timer_pause(timer); return; }
        browser->fail("Home Assistant didn't answer");
        browser->render();
    }

    lv_obj_t *panel_ = nullptr;
    lv_obj_t *heading_ = nullptr;
    lv_obj_t *back_ = nullptr;
    lv_obj_t *list_ = nullptr;
    lv_obj_t *top_row_ = nullptr;
    lv_obj_t *bottom_row_ = nullptr;
    lv_obj_t *status_ = nullptr;
    lv_obj_t *retry_ = nullptr;
    lv_obj_t *strip_label_ = nullptr;
    lv_obj_t *strip_play_ = nullptr;
    lv_obj_t *index_strip_ = nullptr;
    lv_obj_t *index_labels_[MEDIA_INDEX_MAX]{};
    lv_obj_t *bubble_ = nullptr;
    lv_timer_t *timer_ = nullptr;
    media_index_t index_{};
    bool index_known_ = false;
    int32_t index_top_ = 0;
    int32_t index_pitch_ = kIndexPitchMax;
    size_t bubble_letter_ = 0;
    Cell cells_[kWindow]{};
    Item items_[kWindow]{};
    Item scratch_[kWindow]{};  /* Rotation space; too large for the LVGL task stack. */
    Page incoming_{};
    Location stack_[kStackDepth]{};
    size_t depth_ = 0;
    char type_[65]{};
    char id_[257]{};
    char title_[80]{};
    size_t count_ = 0;
    size_t window_offset_ = 0;
    size_t total_ = 0;
    size_t restore_anchor_ = 0;
    size_t request_offset_ = 0;
    Request request_ = Request::None;
    Request error_request_ = Request::None;
    const char *error_ = nullptr;
    uint32_t generation_ = 0;
    uint16_t *pool_ = nullptr;
    int32_t thumbnail_size_ = kRowArt;
    bool thumbnails_ = false;
    bool grid_ = false;
    bool open_ = false;
};

}  // namespace

struct media_browser {
    MediaBrowser implementation;
};

extern "C" media_browser_t *media_browser_create(lv_obj_t *screen) {
    /* Item buffers are large; keep the component in PSRAM. */
    void *memory = heap_caps_malloc(sizeof(media_browser), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (memory == nullptr) return nullptr;
    auto *browser = new (memory) media_browser{};
    if (browser->implementation.create(screen) != ESP_OK) {
        browser->~media_browser();
        heap_caps_free(memory);
        return nullptr;
    }
    return browser;
}

extern "C" void media_browser_open(media_browser_t *browser, media_browser_section_t section) {
    if (browser != nullptr) browser->implementation.open(section);
}

extern "C" void media_browser_close(media_browser_t *browser) {
    if (browser != nullptr && browser->implementation.is_open()) browser->implementation.close();
}

extern "C" bool media_browser_is_open(const media_browser_t *browser) {
    return browser != nullptr && browser->implementation.is_open();
}

extern "C" esp_err_t media_browser_set_response(media_browser_t *browser, const char *json) {
    return browser == nullptr ? ESP_ERR_INVALID_STATE : browser->implementation.set_response(json);
}

extern "C" esp_err_t media_browser_set_thumbnail(media_browser_t *browser, uint32_t generation, uint32_t index,
                                                 const uint16_t *pixels, uint16_t size) {
    return browser == nullptr ? ESP_ERR_INVALID_STATE
                              : browser->implementation.set_thumbnail(generation, index, pixels, size);
}

extern "C" esp_err_t media_browser_set_now_playing(media_browser_t *browser, const char *title, const char *artist,
                                                   bool playing) {
    return browser == nullptr ? ESP_ERR_INVALID_STATE
                              : browser->implementation.set_now_playing(title, artist, playing);
}
