#include "walldisplay/network_client.h"
#include "walldisplay/media_artwork.h"
#include "walldisplay/ui.h"
#include "walldisplay/artwork_policy.hpp"
#include "walldisplay/ui_glass.h"
#include "freertos/semphr.h"

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp32s3/rom/tjpgd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include <cstdio>
#include <cstring>

namespace {

constexpr size_t kArtworkSize = MEDIA_ARTWORK_SIZE;
constexpr size_t kArtworkBytes = kArtworkSize * kArtworkSize * sizeof(uint16_t);
constexpr size_t kArtworkUrlMax = 384;
constexpr size_t kMaxDownload = 1024 * 1024;
/* Thumbnails are small JPEGs prepared by Home Assistant. */
constexpr size_t kMaxThumbnailDownload = 256 * 1024;
constexpr size_t kThumbnailBytes = MEDIA_THUMBNAIL_MAX_SIZE * MEDIA_THUMBNAIL_MAX_SIZE * sizeof(uint16_t);
constexpr size_t kThumbnailQueueLength = 32;
constexpr size_t kWorkSize = 8192;
constexpr size_t kArtworkTaskStackBytes = 12288;
constexpr const char *kTag = "media_art";

struct ArtworkRequest {
    char url[kArtworkUrlMax];
    uint32_t generation;
};

struct ThumbnailRequest {
    uint32_t generation;
    uint32_t index;
    uint16_t size;
};

struct DecodeContext {
    const uint8_t *data;
    size_t size;
    size_t position;
    uint16_t *pixels;
    UINT target;
    UINT width;
    UINT height;
};

class ArtworkService {
public:
    esp_err_t init() {
        for (auto &pixels : pixels_) {
            /* Keep artwork in PSRAM; internal DMA-capable RAM is reserved for
             * the RGB driver's bounce buffers and LVGL's control structures. */
            pixels = static_cast<uint16_t *>(heap_caps_malloc(kArtworkBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        }
        thumbnail_pixels_ = static_cast<uint16_t *>(heap_caps_malloc(kThumbnailBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        mutex_ = xSemaphoreCreateMutex();
        thumbnail_mutex_ = xSemaphoreCreateMutex();
        queue_ = xQueueCreate(1, sizeof(ArtworkRequest));
        thumbnail_queue_ = xQueueCreateWithCaps(kThumbnailQueueLength, sizeof(ThumbnailRequest),
                                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (pixels_[0] == nullptr || pixels_[1] == nullptr || thumbnail_pixels_ == nullptr || queue_ == nullptr ||
            thumbnail_queue_ == nullptr || mutex_ == nullptr || thumbnail_mutex_ == nullptr ||
            xTaskCreateWithCaps(task_entry, "artwork", kArtworkTaskStackBytes, this, 4, &task_,
                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) return ESP_ERR_NO_MEM;
        return ESP_OK;
    }

    esp_err_t request(const char *url) {
        if (url == nullptr) url = "";
        if (std::strlen(url) >= kArtworkUrlMax) return ESP_ERR_INVALID_SIZE;
        xSemaphoreTake(mutex_, portMAX_DELAY);
        if (!policy_.request(url)) { xSemaphoreGive(mutex_); return ESP_OK; }
        esp_err_t result;
        if (!url[0]) result = ui_set_media_artwork(nullptr, 0, 0);
        else {
            ArtworkRequest request{};
            std::strcpy(request.url, url);
            request.generation = policy_.generation;
            result = xQueueOverwrite(queue_, &request) == pdPASS ? ESP_OK : ESP_ERR_TIMEOUT;
            if (result != ESP_OK) policy_.finish(request.generation, false);
        }
        xSemaphoreGive(mutex_);
        if (result == ESP_OK && url[0]) xTaskNotifyGive(task_);
        return result;
    }

    esp_err_t thumbnails_begin(uint32_t generation, const char *base_url) {
        if (base_url == nullptr) base_url = "";
        if (std::strlen(base_url) + 12 >= kArtworkUrlMax) return ESP_ERR_INVALID_SIZE;
        xSemaphoreTake(thumbnail_mutex_, portMAX_DELAY);
        thumbnail_generation_ = generation;
        std::strcpy(thumbnail_base_, base_url);
        xQueueReset(thumbnail_queue_);
        xSemaphoreGive(thumbnail_mutex_);
        return ESP_OK;
    }

    void thumbnails_cancel() {
        xSemaphoreTake(thumbnail_mutex_, portMAX_DELAY);
        ++thumbnail_generation_;
        thumbnail_base_[0] = '\0';
        xQueueReset(thumbnail_queue_);
        xSemaphoreGive(thumbnail_mutex_);
    }

    esp_err_t thumbnail_request(uint32_t generation, uint32_t index, uint16_t size) {
        if (size == 0 || size > MEDIA_THUMBNAIL_MAX_SIZE) return ESP_ERR_INVALID_ARG;
        xSemaphoreTake(thumbnail_mutex_, portMAX_DELAY);
        const bool current = generation == thumbnail_generation_ && thumbnail_base_[0] != '\0';
        xSemaphoreGive(thumbnail_mutex_);
        if (!current) return ESP_ERR_INVALID_STATE;
        const ThumbnailRequest request{generation, index, size};
        if (xQueueSend(thumbnail_queue_, &request, 0) != pdPASS) return ESP_ERR_NO_MEM;
        xTaskNotifyGive(task_);
        return ESP_OK;
    }

private:
    bool is_current(uint32_t generation) {
        xSemaphoreTake(mutex_, portMAX_DELAY);
        const bool current = generation == policy_.generation;
        xSemaphoreGive(mutex_);
        return current;
    }

    bool thumbnail_is_current(uint32_t generation) {
        xSemaphoreTake(thumbnail_mutex_, portMAX_DELAY);
        const bool current = generation == thumbnail_generation_;
        xSemaphoreGive(thumbnail_mutex_);
        return current;
    }

    struct Completion {
        ArtworkService &owner;
        uint32_t generation;
        bool success = false;
        ~Completion() {
            xSemaphoreTake(owner.mutex_, portMAX_DELAY);
            owner.policy_.finish(generation, success);
            xSemaphoreGive(owner.mutex_);
        }
    };
    static void task_entry(void *argument) {
        static_cast<ArtworkService *>(argument)->run();
        vTaskDeleteWithCaps(nullptr);
    }

    static UINT jpeg_input(JDEC *decoder, BYTE *buffer, UINT count) {
        auto *context = static_cast<DecodeContext *>(decoder->device);
        if (context == nullptr || context->position >= context->size) return 0;
        size_t available = context->size - context->position;
        size_t read_count = count > available ? available : count;
        if (buffer != nullptr) std::memcpy(buffer, context->data + context->position, read_count);
        context->position += read_count;
        return static_cast<UINT>(read_count);
    }

    static UINT jpeg_output(JDEC *decoder, void *bitmap, JRECT *rect) {
        auto *context = static_cast<DecodeContext *>(decoder->device);
        const auto *rgb = static_cast<const uint8_t *>(bitmap);
        const UINT block_width = rect->right - rect->left + 1;
        const UINT target = context->target;
        for (UINT y = rect->top; y <= rect->bottom; ++y) {
            const UINT target_y_first = y * target / context->height;
            const UINT target_y_end = (y + 1) * target / context->height;
            for (UINT x = rect->left; x <= rect->right; ++x) {
                const UINT target_x_first = x * target / context->width;
                const UINT target_x_end = (x + 1) * target / context->width;
                const size_t pixel = (static_cast<size_t>(y - rect->top) * block_width + x - rect->left) * 3;
                const uint16_t color = static_cast<uint16_t>(
                    ((rgb[pixel] & 0xf8) << 8) | ((rgb[pixel + 1] & 0xfc) << 3) | (rgb[pixel + 2] >> 3));
                for (UINT target_y = target_y_first; target_y < target_y_end && target_y < target; ++target_y) {
                    for (UINT target_x = target_x_first; target_x < target_x_end && target_x < target; ++target_x) {
                        context->pixels[target_y * target + target_x] = color;
                    }
                }
            }
        }
        return 1;
    }

    /* Download one HTTP(S) resource into the shared buffer. Returns its size,
     * or zero after a failure or once `still_wanted` reports cancellation. */
    template <typename StillWanted>
    size_t download(const char *url, size_t limit, StillWanted still_wanted) {
        const bool is_https = std::strncmp(url, "https://", 8) == 0;
        if ((!is_https && std::strncmp(url, "http://", 7) != 0) || download_ == nullptr || work_ == nullptr) {
            ESP_LOGW(kTag, "Artwork URL must use HTTP(S), and PSRAM must be available");
            return 0;
        }
        esp_http_client_config_t config{};
        config.url = url;
        config.timeout_ms = 15000;
        if (is_https) config.crt_bundle_attach = esp_crt_bundle_attach;
        esp_http_client_handle_t client = nullptr;
        const esp_err_t open_result = network_http_open(&config, nullptr, &client);
        const int content_length = open_result == ESP_OK ? esp_http_client_fetch_headers(client) : -1;
        const int status_code = client == nullptr ? 0 : esp_http_client_get_status_code(client);
        if (client == nullptr || open_result != ESP_OK || status_code != 200 || content_length > static_cast<int>(limit)) {
            ESP_LOGW(kTag, "Image download failed (open=%s, status=%d, length=%d)", esp_err_to_name(open_result), status_code, content_length);
            if (client != nullptr) esp_http_client_cleanup(client);
            return 0;
        }
        size_t total = 0;
        int received = 0;
        while (total < limit && still_wanted() &&
               (received = esp_http_client_read(client, reinterpret_cast<char *>(download_ + total), limit - total)) > 0) {
            total += static_cast<size_t>(received);
        }
        const bool cancelled = !still_wanted();
        const bool complete = !cancelled && esp_http_client_is_complete_data_received(client);
        esp_http_client_cleanup(client);
        return cancelled || !complete || received < 0 ? 0 : total;
    }

    /* Decode a baseline JPEG and scale it to fill a square target. */
    bool decode(size_t size, uint16_t *pixels, UINT target) {
        DecodeContext context{};
        context.data = download_;
        context.size = size;
        context.pixels = pixels;
        context.target = target;
        JDEC decoder{};
        if (jd_prepare(&decoder, jpeg_input, work_, kWorkSize, &context) != JDR_OK) {
            ESP_LOGW(kTag, "Image is not a baseline JPEG (header=%02x%02x%02x%02x)",
                     size > 0 ? download_[0] : 0, size > 1 ? download_[1] : 0,
                     size > 2 ? download_[2] : 0, size > 3 ? download_[3] : 0);
            return false;
        }
        if (!decoder.width || !decoder.height || static_cast<uint64_t>(decoder.width) * decoder.height > 4096ULL * 4096ULL) return false;
        BYTE scale = 0;
        while (scale < 3 && ((decoder.width >> scale) > target * 2 || (decoder.height >> scale) > target * 2)) ++scale;
        context.width = decoder.width >> scale;
        context.height = decoder.height >> scale;
        std::memset(pixels, 0, static_cast<size_t>(target) * target * sizeof(uint16_t));
        if (jd_decomp(&decoder, jpeg_output, scale) != JDR_OK) {
            ESP_LOGW(kTag, "Image JPEG decode failed");
            return false;
        }
        return true;
    }

    void process_artwork(const ArtworkRequest &request) {
        Completion completion{*this, request.generation};
        if (!is_current(request.generation)) return;
        const size_t total = download(request.url, kMaxDownload, [&] { return is_current(request.generation); });
        if (total == 0) return;
        const size_t decode_buffer = active_buffer_ ^ 1U;
        if (!decode(total, pixels_[decode_buffer], kArtworkSize)) return;
        ESP_LOGI(kTag, "Artwork rendered (%u bytes)", static_cast<unsigned>(total));
        /* Built here, off the UI thread; only this worker builds backdrops. */
        const int backdrop = is_current(request.generation) ? ui_glass_build_backdrop(pixels_[decode_buffer], kArtworkSize) : -1;
        xSemaphoreTake(mutex_, portMAX_DELAY);
        if (request.generation == policy_.generation && ui_set_media_artwork(pixels_[decode_buffer], kArtworkSize, kArtworkSize) == ESP_OK) {
            (void) ui_set_media_backdrop(backdrop);
            active_buffer_ = decode_buffer;
            completion.success = true;
        }
        xSemaphoreGive(mutex_);
    }

    void process_thumbnail(const ThumbnailRequest &request) {
        char url[kArtworkUrlMax + 16];  /* Base plus a decimal index. */
        xSemaphoreTake(thumbnail_mutex_, portMAX_DELAY);
        const bool current = request.generation == thumbnail_generation_ && thumbnail_base_[0] != '\0';
        if (current) std::snprintf(url, sizeof(url), "%s%u", thumbnail_base_, static_cast<unsigned>(request.index));
        xSemaphoreGive(thumbnail_mutex_);
        if (!current) return;
        const size_t total = download(url, kMaxThumbnailDownload, [&] {
            /* Current cover art takes precedence over browser thumbnails. */
            return thumbnail_is_current(request.generation) && uxQueueMessagesWaiting(queue_) == 0;
        });
        if (total == 0) {
            /* Retry a thumbnail that yielded to new cover art. */
            if (thumbnail_is_current(request.generation) && uxQueueMessagesWaiting(queue_) != 0)
                xQueueSendToFront(thumbnail_queue_, &request, 0);
            return;
        }
        if (!decode(total, thumbnail_pixels_, request.size)) return;
        /* The UI copies the pixels and rejects stale generations itself. */
        ui_set_media_browse_thumbnail(request.generation, request.index, thumbnail_pixels_, request.size);
    }

    void run() {
        download_ = static_cast<uint8_t *>(heap_caps_malloc(kMaxDownload, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        work_ = static_cast<uint8_t *>(heap_caps_malloc(kWorkSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        for (;;) {
            ArtworkRequest artwork{};
            ThumbnailRequest thumbnail{};
            if (xQueueReceive(queue_, &artwork, 0) == pdTRUE) process_artwork(artwork);
            else if (xQueueReceive(thumbnail_queue_, &thumbnail, 0) == pdTRUE) process_thumbnail(thumbnail);
            else ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        }
    }

    QueueHandle_t queue_ = nullptr;
    QueueHandle_t thumbnail_queue_ = nullptr;
    TaskHandle_t task_ = nullptr;
    uint16_t *pixels_[2]{};
    uint16_t *thumbnail_pixels_ = nullptr;
    uint8_t *download_ = nullptr;
    uint8_t *work_ = nullptr;
    size_t active_buffer_ = 0;
    SemaphoreHandle_t mutex_ = nullptr;
    /* Thumbnail state has its own lock: the browser takes it with the LVGL
     * lock held, while the cover path holds mutex_ when calling the UI, so
     * sharing one lock could deadlock. Never call the UI holding this one. */
    SemaphoreHandle_t thumbnail_mutex_ = nullptr;
    ArtworkPolicy policy_;
    uint32_t thumbnail_generation_ = 0;
    char thumbnail_base_[kArtworkUrlMax]{};
};

ArtworkService s_artwork_service;

}  // namespace

extern "C" esp_err_t media_artwork_init(void) {
    return s_artwork_service.init();
}

extern "C" esp_err_t media_artwork_request(const char *url) {
    return s_artwork_service.request(url);
}

extern "C" esp_err_t media_artwork_cancel(void) {
    s_artwork_service.thumbnails_cancel();
    return s_artwork_service.request("");
}

extern "C" esp_err_t media_thumbnails_begin(uint32_t generation, const char *base_url) {
    return s_artwork_service.thumbnails_begin(generation, base_url);
}

extern "C" esp_err_t media_thumbnail_request(uint32_t generation, uint32_t index, uint16_t size) {
    return s_artwork_service.thumbnail_request(generation, index, size);
}
