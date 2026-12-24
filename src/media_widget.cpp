#include "walldisplay/media_widget.h"
#include "walldisplay/media_artwork.h"
#include "walldisplay/panel_component.hpp"
#include "walldisplay/ui_theme.h"

#include "cJSON.h"
#include "esp_lvgl_port.h"
#include "walldisplay/ui_font_noto_16.h"

#include <cstdio>
#include <cstring>
#include <new>

namespace {

constexpr int kMediaFieldMax = 96;
constexpr int32_t kArtwork = MEDIA_ARTWORK_SIZE;
constexpr int32_t kTextX = kArtwork + 14;
constexpr int32_t kTextWidth = UI_CONTENT_WIDTH - 2 * 12 - kTextX - MEDIA_WIDGET_SIDE_RESERVE;

void normalize_text(char *text) {
    char *read = text;
    char *write = text;
    while (*read != '\0') {
        const unsigned char first = static_cast<unsigned char>(*read);
        unsigned codepoint = first;
        size_t length = 1;
        if ((first & 0xe0) == 0xc0 && (static_cast<unsigned char>(read[1]) & 0xc0) == 0x80) {
            codepoint = ((first & 0x1f) << 6) | (static_cast<unsigned char>(read[1]) & 0x3f); length = 2;
        } else if ((first & 0xf0) == 0xe0 && (static_cast<unsigned char>(read[1]) & 0xc0) == 0x80 && (static_cast<unsigned char>(read[2]) & 0xc0) == 0x80) {
            codepoint = ((first & 0x0f) << 12) | ((static_cast<unsigned char>(read[1]) & 0x3f) << 6) | (static_cast<unsigned char>(read[2]) & 0x3f); length = 3;
        } else if ((first & 0xf8) == 0xf0 && (static_cast<unsigned char>(read[1]) & 0xc0) == 0x80 && (static_cast<unsigned char>(read[2]) & 0xc0) == 0x80 && (static_cast<unsigned char>(read[3]) & 0xc0) == 0x80) {
            codepoint = 0x110000; length = 4;
        }
        if (codepoint == '\n' || (codepoint >= 0x20 && codepoint <= 0x052f) ||
            (codepoint >= 0x2000 && codepoint <= 0x2027) || (codepoint >= 0x2030 && codepoint <= 0x205e) ||
            codepoint == 0x20ac || codepoint == 0x2122) {
            for (size_t i = 0; i < length; ++i) *write++ = read[i];
        } else if (codepoint == 0x2018 || codepoint == 0x2019) *write++ = '\'';
        else if (codepoint == 0x201c || codepoint == 0x201d) *write++ = '"';
        else if (codepoint == 0x2013 || codepoint == 0x2014 || codepoint == 0x2212) *write++ = '-';
        else if (codepoint == 0x2026) { *write++ = '.'; *write++ = '.'; *write++ = '.'; }
        else *write++ = '?';
        read += length;
    }
    *write = '\0';
}

class MediaWidget final : public PanelComponent {
public:
    esp_err_t create(lv_obj_t *page) {
        if (page == nullptr) return ESP_ERR_INVALID_ARG;
        page_ = page;
        /* The cover and its text form one row that the page places. */
        row_ = lv_obj_create(page_);
        lv_obj_remove_style_all(row_);
        lv_obj_set_size(row_, kTextX + kTextWidth, kArtwork);
        lv_obj_remove_flag(row_, (lv_obj_flag_t) (LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
        /* Title and details are centred against the cover. */
        const int32_t title_height = 2 * lv_font_get_line_height(font_ui_16());
        const int32_t detail_height = 3 * lv_font_get_line_height(font_ui_13());
        const int32_t text_top = LV_MAX(0, (kArtwork - (title_height + 4 + detail_height)) / 2);

        /* Title in the large font; artist, album and source as muted lines.
         * The play/pause icon already shows the playback state. */
        title_label_ = lv_label_create(row_);
        lv_label_set_text(title_label_, "Waiting for media...");
        lv_obj_set_size(title_label_, kTextWidth, title_height);
        lv_label_set_long_mode(title_label_, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(title_label_, font_ui_16(), 0);
        lv_obj_set_style_text_color(title_label_, lv_color_hex(UI_COLOR_TEXT), 0);
        lv_obj_align(title_label_, LV_ALIGN_TOP_LEFT, kTextX, text_top);

        detail_label_ = lv_label_create(row_);
        lv_label_set_text(detail_label_, "");
        lv_obj_set_size(detail_label_, kTextWidth, detail_height);
        lv_label_set_long_mode(detail_label_, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(detail_label_, font_ui_13(), 0);
        lv_obj_set_style_text_color(detail_label_, lv_color_hex(UI_COLOR_TEXT_MUTED), 0);
        lv_obj_align(detail_label_, LV_ALIGN_TOP_LEFT, kTextX, text_top + title_height + 4);

        placeholder_ = lv_obj_create(row_);
        lv_obj_remove_style_all(placeholder_);
        lv_obj_set_size(placeholder_, kArtwork, kArtwork);
        lv_obj_set_style_bg_color(placeholder_, lv_color_hex(UI_COLOR_CONTROL), 0);
        lv_obj_set_style_bg_opa(placeholder_, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(placeholder_, 10, 0);
        lv_obj_align(placeholder_, LV_ALIGN_TOP_LEFT, 0, 0);
        lv_obj_remove_flag(placeholder_, LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *symbol = create_icon_label(placeholder_, UI_ICON_MUSIC, UI_COLOR_TEXT_MUTED);
        lv_obj_center(symbol);

        artwork_ = lv_image_create(row_);
        lv_obj_set_size(artwork_, kArtwork, kArtwork);
        lv_obj_align(artwork_, LV_ALIGN_TOP_LEFT, 0, 0);
        lv_obj_add_flag(artwork_, LV_OBJ_FLAG_HIDDEN);
        return ESP_OK;
    }

    void set_play_label(lv_obj_t *play_label) { play_label_ = play_label; }
    void set_top(int32_t y) { if (row_ != nullptr) lv_obj_set_y(row_, y); }

    esp_err_t update(const char *payload) override {
        if (payload == nullptr || title_label_ == nullptr) return ESP_ERR_INVALID_ARG;
        cJSON *root = cJSON_Parse(payload);
        if (!cJSON_IsObject(root)) {
            const esp_err_t result = set_text(payload, "", false, false);
            cJSON_Delete(root);
            return result;
        }

        const cJSON *title = cJSON_GetObjectItemCaseSensitive(root, "title");
        const cJSON *state = cJSON_GetObjectItemCaseSensitive(root, "state");
        char title_text[kMediaFieldMax + 1];
        std::snprintf(title_text, sizeof(title_text), "%s",
                      cJSON_IsString(title) && title->valuestring[0] ? title->valuestring : "Nothing playing");
        char details[3 * (kMediaFieldMax + 1)] = "";
        static const char *const detail_keys[] = {"artist", "album", "source"};
        for (const char *key : detail_keys) {
            const cJSON *value = cJSON_GetObjectItemCaseSensitive(root, key);
            if (!cJSON_IsString(value) || value->valuestring[0] == '\0') continue;
            const size_t used = std::strlen(details);
            std::snprintf(details + used, sizeof(details) - used, "%s%.*s", used ? "\n" : "", kMediaFieldMax, value->valuestring);
        }
        normalize_text(title_text);
        normalize_text(details);
        const bool playing = cJSON_IsString(state) && std::strcmp(state->valuestring, "playing") == 0;
        cJSON_Delete(root);
        return set_text(title_text, details, playing, true);
    }

    void set_visible(bool visible) override {
        if (page_ == nullptr) return;
        if (visible) lv_obj_clear_flag(page_, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(page_, LV_OBJ_FLAG_HIDDEN);
    }

    esp_err_t set_artwork(const uint16_t *pixels, size_t width, size_t height) {
        if (artwork_ == nullptr || placeholder_ == nullptr) return ESP_ERR_INVALID_STATE;
        if (pixels == nullptr || width == 0 || height == 0 || width > UINT16_MAX || height > UINT16_MAX) {
            lv_obj_add_flag(artwork_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(placeholder_, LV_OBJ_FLAG_HIDDEN);
            return pixels == nullptr ? ESP_OK : ESP_ERR_INVALID_ARG;
        }
        artwork_dsc_ = {};
        artwork_dsc_.header.magic = LV_IMAGE_HEADER_MAGIC;
        artwork_dsc_.header.cf = LV_COLOR_FORMAT_RGB565;
        artwork_dsc_.header.w = static_cast<uint16_t>(width);
        artwork_dsc_.header.h = static_cast<uint16_t>(height);
        artwork_dsc_.header.stride = static_cast<uint32_t>(width * 2);
        artwork_dsc_.data_size = static_cast<uint32_t>(width * height * 2);
        artwork_dsc_.data = reinterpret_cast<const uint8_t *>(pixels);
        lv_image_set_src(artwork_, &artwork_dsc_);
        lv_obj_clear_flag(artwork_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(placeholder_, LV_OBJ_FLAG_HIDDEN);
        return ESP_OK;
    }

private:
    esp_err_t set_text(const char *title, const char *details, bool playing, bool update_play_icon) {
        if (!lvgl_port_lock(0)) return ESP_FAIL;
        lv_label_set_text(title_label_, title);
        lv_label_set_text(detail_label_, details);
        if (update_play_icon && play_label_ != nullptr) lv_label_set_text(play_label_, playing ? UI_ICON_PAUSE : UI_ICON_PLAY);
        lvgl_port_unlock();
        return ESP_OK;
    }

    lv_obj_t *page_ = nullptr;
    lv_obj_t *row_ = nullptr;
    lv_obj_t *title_label_ = nullptr;
    lv_obj_t *detail_label_ = nullptr;
    lv_obj_t *play_label_ = nullptr;
    lv_obj_t *artwork_ = nullptr;
    lv_obj_t *placeholder_ = nullptr;
    lv_image_dsc_t artwork_dsc_{};
};

}  // namespace

struct media_widget {
    MediaWidget implementation;
};

extern "C" media_widget_t *media_widget_create(lv_obj_t *page) {
    auto *widget = new (std::nothrow) media_widget;
    if (widget == nullptr || widget->implementation.create(page) != ESP_OK) {
        delete widget;
        return nullptr;
    }
    return widget;
}

extern "C" void media_widget_destroy(media_widget_t *widget) {
    delete widget;
}

extern "C" void media_widget_set_play_label(media_widget_t *widget, lv_obj_t *play_label) {
    if (widget != nullptr) widget->implementation.set_play_label(play_label);
}

extern "C" void media_widget_set_top(media_widget_t *widget, int32_t y) {
    if (widget != nullptr) widget->implementation.set_top(y);
}

extern "C" esp_err_t media_widget_update(media_widget_t *widget, const char *payload) {
    return widget == nullptr ? ESP_ERR_INVALID_STATE : widget->implementation.update(payload);
}

extern "C" esp_err_t media_widget_set_artwork(media_widget_t *widget, const uint16_t *pixels, size_t width, size_t height) {
    if (widget == nullptr || !lvgl_port_lock(0)) return ESP_FAIL;
    const esp_err_t result = widget->implementation.set_artwork(pixels, width, height);
    lvgl_port_unlock();
    return result;
}
