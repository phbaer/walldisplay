#include "walldisplay/media_index.h"

#include <string.h>

bool media_index_parse(const cJSON *value, size_t total, media_index_t *index) {
    memset(index, 0, sizeof(*index));
    if (!cJSON_IsArray(value)) return false;
    const cJSON *pair = NULL;
    cJSON_ArrayForEach(pair, value) {
        const cJSON *label = cJSON_IsArray(pair) ? cJSON_GetArrayItem(pair, 0) : NULL;
        const cJSON *offset = cJSON_IsArray(pair) ? cJSON_GetArrayItem(pair, 1) : NULL;
        const size_t length = cJSON_IsString(label) && label->valuestring != NULL ? strlen(label->valuestring) : 0;
        if (index->count >= MEDIA_INDEX_MAX || length == 0 || length >= sizeof(index->entries[0].label) ||
            !cJSON_IsNumber(offset) || !(offset->valuedouble >= 0 && offset->valuedouble < (double)total) ||
            (index->count > 0 && offset->valuedouble <= index->entries[index->count - 1].offset)) {
            memset(index, 0, sizeof(*index));
            return false;
        }
        media_index_entry_t *entry = &index->entries[index->count++];
        memcpy(entry->label, label->valuestring, length + 1);
        entry->offset = (uint32_t)offset->valuedouble;
    }
    return index->count > 0;
}

size_t media_index_hit(size_t count, int32_t y, int32_t top, int32_t pitch) {
    if (y < top) return 0;
    const size_t row = (size_t)((y - top) / pitch);
    return row < count ? row : count - 1;
}
