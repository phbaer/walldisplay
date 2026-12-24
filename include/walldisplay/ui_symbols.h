#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Longest symbol name accepted on MQTT, including room for future names. */
#define UI_SYMBOL_NAME_MAX 32

/* A button symbol: its MQTT name and its Font Awesome 5 code point. */
typedef struct {
    const char *name;
    uint32_t code_point;
} ui_symbol_t;

/* The symbols that buttons can show, in the order the configuration offers them. */
extern const ui_symbol_t ui_symbols[];
extern const size_t ui_symbol_count;

/*
 * Writes the UTF-8 glyph of the named symbol into out (at least 5 bytes).
 * Returns false and writes an empty string for an unknown or empty name,
 * so callers can treat unknown symbols as "no symbol".
 */
bool ui_symbol_utf8(const char *name, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif
