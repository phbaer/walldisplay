#include "esp_heap_caps.h"
#include "lvgl.h"
#include <assert.h>

static const uint32_t expected = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
static unsigned char block[32];
static bool freed;

void *heap_caps_malloc(size_t size, uint32_t caps) {
    assert(caps == expected);
    return size <= sizeof(block) ? block : NULL;
}

void *heap_caps_realloc(void *ptr, size_t size, uint32_t caps) {
    assert(ptr == block && caps == expected);
    return size <= sizeof(block) ? block : NULL;
}

void heap_caps_free(void *ptr) {
    assert(ptr == block && !freed);
    freed = true;
}

bool heap_caps_check_integrity(uint32_t caps, bool print_errors) {
    assert(caps == expected && !print_errors);
    return false;
}

void heap_caps_get_info(multi_heap_info_t *info, uint32_t caps) {
    assert(caps == expected);
    *info = (multi_heap_info_t){
        .total_free_bytes = 40, .largest_free_block = 30,
        .total_allocated_bytes = 60, .minimum_free_bytes = 10,
    };
}

int main(void) {
    lv_mem_init();
    assert(lv_malloc_core(64) == NULL);
    unsigned char *p = lv_malloc_core(8);
    assert(p == block);
    *p = 42;
    assert(lv_realloc_core(p, 32) == p);
    assert(lv_realloc_core(p, 64) == NULL);
    assert(!freed && *p == 42);
    lv_free_core(p);
    assert(freed);
    lv_mem_monitor_t stats;
    lv_mem_monitor_core(&stats);
    assert(stats.free_biggest_size == 30 && stats.max_used == 90);
    assert(stats.used_pct == 60 && stats.frag_pct == 25);
    assert(lv_mem_test_core() == LV_RESULT_INVALID);
    lv_mem_deinit();
}
