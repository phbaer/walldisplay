#include "walldisplay/ui_symbols.h"

#include <string.h>

/*
 * The canonical list of button symbols. tools/generate_ui_fonts.sh reads the
 * code points from this table, and the tests check that the integration and
 * the blueprint offer exactly these names. Keep one entry per line.
 */
const ui_symbol_t ui_symbols[] = {
    {"light", 0xF0EB},        /* lightbulb */
    {"power", 0xF011},        /* power-off */
    {"socket", 0xF1E6},       /* plug */
    {"fan", 0xF72E},          /* wind */
    {"heating", 0xF06D},      /* fire */
    {"cooling", 0xF2DC},      /* snowflake */
    {"thermometer", 0xF2C9},  /* thermometer-half */
    {"water", 0xF043},        /* tint */
    {"shower", 0xF2CC},       /* shower */
    {"bath", 0xF2CD},         /* bath */
    {"up", 0xF062},           /* arrow-up */
    {"down", 0xF063},         /* arrow-down */
    {"stop", 0xF04D},         /* stop */
    {"lock", 0xF023},         /* lock */
    {"unlock", 0xF3C1},       /* lock-open */
    {"door", 0xF52B},         /* door-open */
    {"garage", 0xF494},       /* warehouse */
    {"home", 0xF015},         /* home */
    {"leave", 0xF2F5},        /* sign-out-alt */
    {"alarm", 0xF3ED},        /* shield-alt */
    {"bell", 0xF0F3},         /* bell */
    {"camera", 0xF03D},       /* video */
    {"tv", 0xF26C},           /* tv */
    {"music", 0xF001},        /* music */
    {"speaker", 0xF028},      /* volume-up */
    {"play", 0xF04B},         /* play */
    {"pause", 0xF04C},        /* pause */
    {"movie", 0xF008},        /* film */
    {"game", 0xF11B},         /* gamepad */
    {"scene", 0xF0D0},        /* magic */
    {"day", 0xF185},          /* sun */
    {"night", 0xF186},        /* moon */
    {"bed", 0xF236},          /* bed */
    {"sofa", 0xF4B8},         /* couch */
    {"kitchen", 0xF2E7},      /* utensils */
    {"coffee", 0xF0F4},       /* coffee */
    {"laundry", 0xF553},      /* tshirt */
    {"cleaning", 0xF51A},     /* broom */
    {"vacuum", 0xF544},       /* robot */
    {"plant", 0xF4D8},        /* seedling */
    {"garden", 0xF1BB},       /* tree */
    {"car", 0xF1B9},          /* car */
    {"charging", 0xF5E7},     /* charging-station */
    {"energy", 0xF0E7},       /* bolt */
    {"wifi", 0xF1EB},         /* wifi */
    {"clock", 0xF017},        /* clock */
    {"star", 0xF005},         /* star */
    {"heart", 0xF004},        /* heart */
    {"baby", 0xF77C},         /* baby */
    {"pet", 0xF6D3},          /* dog */
    {"gauge", 0xF3FD},        /* tachometer-alt */
    {"battery", 0xF240},      /* battery-full */
    {"rain", 0xF73D},         /* cloud-rain */
    {"air", 0xF75F},          /* smog */
    {"weight", 0xF496},       /* weight */
};

const size_t ui_symbol_count = sizeof(ui_symbols) / sizeof(ui_symbols[0]);

bool ui_symbol_utf8(const char *name, char *out, size_t out_size) {
    if (out == NULL || out_size < 5) return false;
    out[0] = '\0';
    if (name == NULL || name[0] == '\0') return false;
    for (size_t i = 0; i < ui_symbol_count; ++i) {
        if (strcmp(ui_symbols[i].name, name) != 0) continue;
        const uint32_t cp = ui_symbols[i].code_point;  /* All entries lie in the BMP private-use area. */
        out[0] = (char) (0xE0 | (cp >> 12));
        out[1] = (char) (0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char) (0x80 | (cp & 0x3F));
        out[3] = '\0';
        return true;
    }
    return false;
}
