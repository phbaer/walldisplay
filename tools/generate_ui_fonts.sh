#!/bin/sh
# Regenerate the static LVGL fonts added for the attached-bar UI.
#
# ui_font_noto_22 / ui_font_noto_13: Latin title and small-print fonts. Other
#   scripts fall back to the full 16 px Noto Sans font, which keeps the
#   firmware within its app partition.
# ui_font_icons_24: Font Awesome 5 Free subset bundled with LVGL. Keep the
#   code points in sync with include/walldisplay/ui_icons.h; it also carries
#   the button symbols for the footer.
# ui_font_symbols_32: the button symbols for the buttons page.
# ui_font_chip_symbols_14: the same symbols for the header chips. All three
#   take the symbol code points from the canonical table in src/ui_symbols.c.
#
# Requires Node.js (npx) and the managed LVGL component (run a build first).
set -eu
cd "$(dirname "$0")/.."
converter="npx -y lv_font_conv@1.5.3"
awesome=managed_components/lvgl__lvgl/scripts/built_in_font/FontAwesome5-Solid+Brands+Regular.woff
# Button symbols: code points from the canonical table in src/ui_symbols.c.
symbols=$(sed -n 's/^ *{"[a-z_]*", \(0x[0-9A-F]*\)},.*/\1/p' src/ui_symbols.c | paste -sd, -)
test -n "$symbols"
icons=0xF6C4,0xF001,0xF009,0xF05A,0xF07B,0xF51F,0xF007,0xF0C0,0xF0CA,0xF2CE,0xF130,0xF519,0xF02C,0xF008,0xF26C,0xF03E,0xF11B,0xF00A,0xF0C1,0xF04B,0xF04C,0xF048,0xF051,0xF054,0xF053,0xF00D,0xF027,0xF028,0xF011,0xF005,0xF021,0xF025

$converter --bpp 4 --size 24 --no-compress --no-prefilter --font "$awesome" \
    --range "$icons,$symbols" --format lvgl -o src/ui_font_icons_24.c --force-fast-kern-format
$converter --bpp 4 --size 32 --no-compress --no-prefilter --font "$awesome" \
    --range "$symbols" --format lvgl -o src/ui_font_symbols_32.c --force-fast-kern-format
$converter --bpp 4 --size 14 --no-compress --no-prefilter --font "$awesome" \
    --range "$symbols" --format lvgl -o src/ui_font_chip_symbols_14.c --force-fast-kern-format
$converter --bpp 4 --size 22 --no-compress --no-prefilter --font src/assets/noto_sans_regular.ttf \
    --range 0x20-0x17F,0x2000-0x2027,0x2030-0x205E,0x20AC,0x2122 \
    --format lvgl -o src/ui_font_noto_22.c --force-fast-kern-format
$converter --bpp 4 --size 13 --no-compress --no-prefilter --font src/assets/noto_sans_regular.ttf \
    --range 0x20-0x17F,0x2000-0x2027,0x2030-0x205E,0x20AC,0x2122 \
    --format lvgl -o src/ui_font_noto_13.c --force-fast-kern-format

# ESP-IDF exposes LVGL as "lvgl.h"; link the title font to the full UI font.
python3 - <<'PY'
from pathlib import Path
include = '#ifdef LV_LVGL_H_INCLUDE_SIMPLE\n#include "lvgl.h"\n#else\n#include "lvgl/lvgl.h"\n#endif\n'
for name in ("src/ui_font_icons_24.c", "src/ui_font_symbols_32.c", "src/ui_font_chip_symbols_14.c", "src/ui_font_noto_22.c", "src/ui_font_noto_13.c"):
    path = Path(name)
    text = path.read_text()
    if include not in text:
        raise SystemExit(f"{name}: unexpected converter include block")
    text = text.replace(include, '#include "lvgl.h"\n')
    if name.endswith(("noto_22.c", "noto_13.c")):
        text = text.replace('#include "lvgl.h"\n', '#include "lvgl.h"\n\nextern const lv_font_t ui_font_noto_16;\n', 1)
        if "    .fallback = NULL," not in text:
            raise SystemExit(f"{name}: fallback field not found")
        text = text.replace("    .fallback = NULL,", "    .fallback = &ui_font_noto_16,")
    path.write_text(text.rstrip() + "\n")  # The converter leaves a blank line at the end.
PY
