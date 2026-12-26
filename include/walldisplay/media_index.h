#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cJSON.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Letter index of an alphabetical media folder: '#', A to Z and '…'. */
#define MEDIA_INDEX_MAX 28

typedef struct {
    char label[5];   /* One UTF-8 character. */
    uint32_t offset; /* Absolute position of the letter's first item. */
} media_index_entry_t;

typedef struct {
    media_index_entry_t entries[MEDIA_INDEX_MAX];
    size_t count;
} media_index_t;

/* Reads [["A",0],["B",12]]. Offsets must rise and stay below `total`;
 * anything else leaves the index empty and returns false. */
bool media_index_parse(const cJSON *value, size_t total, media_index_t *index);

/* The entry at height `y` of a strip that starts at `top` and has rows of
 * `pitch` pixels; positions beyond the ends select the first or last entry.
 * `count` and `pitch` must not be zero. */
size_t media_index_hit(size_t count, int32_t y, int32_t top, int32_t pitch);

#ifdef __cplusplus
}
#endif
