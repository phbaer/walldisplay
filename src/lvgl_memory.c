#include "esp_heap_caps.h"
#include "lvgl.h"

#if LV_USE_STDLIB_MALLOC != LV_STDLIB_CUSTOM
#error "Select LV_USE_CUSTOM_MALLOC in menuconfig or regenerate sdkconfig from sdkconfig.defaults"
#endif

// Never fall back to internal RAM. Wi-Fi and TLS need it even at peak UI load.
#define LVGL_CAPS (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

void *lv_malloc_core(size_t size) {
    return heap_caps_malloc(size, LVGL_CAPS);
}

void *lv_realloc_core(void *ptr, size_t size) {
    return heap_caps_realloc(ptr, size, LVGL_CAPS);
}

void lv_free_core(void *ptr) {
    heap_caps_free(ptr);
}

// ESP-IDF owns the heap for the lifetime of the system, with no LVGL subpools.
void lv_mem_init(void) {}
void lv_mem_deinit(void) {}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes) {
    (void)mem;
    (void)bytes;
    return NULL;
}

void lv_mem_remove_pool(lv_mem_pool_t pool) {
    (void)pool;
}

lv_result_t lv_mem_test_core(void) {
    return heap_caps_check_integrity(LVGL_CAPS, false) ? LV_RESULT_OK : LV_RESULT_INVALID;
}

// Statistics describe the shared PSRAM heap, including non-LVGL allocations.
void lv_mem_monitor_core(lv_mem_monitor_t *monitor) {
    multi_heap_info_t info;
    heap_caps_get_info(&info, LVGL_CAPS);
    const size_t total = info.total_free_bytes + info.total_allocated_bytes;
    *monitor = (lv_mem_monitor_t){
        .total_size = total,
        .free_cnt = info.free_blocks,
        .free_size = info.total_free_bytes,
        .free_biggest_size = info.largest_free_block,
        .used_cnt = info.allocated_blocks,
        .max_used = total - info.minimum_free_bytes,
        .used_pct = total ? 100 * info.total_allocated_bytes / total : 0,
        .frag_pct = info.total_free_bytes ? 100 - 100 * info.largest_free_block / info.total_free_bytes : 0,
    };
}
