#include "walldisplay/ui_symbols.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    char glyph[8];
    assert(ui_symbol_count > 0);
    assert(ui_symbol_utf8("light", glyph, sizeof(glyph)));
    assert(strcmp(glyph, "\xEF\x83\xAB") == 0);  /* U+F0EB */
    assert(!ui_symbol_utf8("", glyph, sizeof(glyph)) && glyph[0] == '\0');
    assert(!ui_symbol_utf8(NULL, glyph, sizeof(glyph)) && glyph[0] == '\0');
    assert(!ui_symbol_utf8("no-such-symbol", glyph, sizeof(glyph)) && glyph[0] == '\0');
    assert(!ui_symbol_utf8("light", glyph, 4));
    for (size_t i = 0; i < ui_symbol_count; ++i) {
        const char *name = ui_symbols[i].name;
        assert(strlen(name) > 0 && strlen(name) < UI_SYMBOL_NAME_MAX);
        assert(ui_symbols[i].code_point >= 0xF000 && ui_symbols[i].code_point <= 0xF8FF);
        for (size_t j = i + 1; j < ui_symbol_count; ++j) assert(strcmp(name, ui_symbols[j].name) != 0);
        assert(ui_symbol_utf8(name, glyph, sizeof(glyph)) && strlen(glyph) == 3);
    }
    puts("UI symbol tests passed");
    return 0;
}
