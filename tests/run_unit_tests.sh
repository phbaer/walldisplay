#!/bin/sh
set -eu

test_binary="$(mktemp /tmp/walldisplay-unit-tests.XXXXXX)"
trap 'rm -f "$test_binary"' EXIT

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
    src/display_power_policy.c tests/test_display_power_policy.c \
    -o "$test_binary"
"$test_binary"

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
    -Imanaged_components/espressif__cjson/cJSON \
    src/page_manager.c managed_components/espressif__cjson/cJSON/cJSON.c \
    tests/test_page_manager.c -lm -o "$test_binary"
"$test_binary"

cc -std=c11 -Wall -Wextra -Werror -Iinclude \
    src/mqtt_receive.c src/security_policy.c tests/test_mqtt_receive.c -o "$test_binary"
"$test_binary"
c++ -std=c++17 -Wall -Wextra -Werror -Iinclude \
    tests/test_artwork_policy.cpp -o "$test_binary"
"$test_binary"
cc -std=c11 -Wall -Wextra -Werror -Iinclude \
    src/security_policy.c tests/test_security_policy.c -o "$test_binary"
"$test_binary"
cc -std=c11 -Wall -Wextra -Werror -Iinclude \
    -Imanaged_components/espressif__cjson/cJSON \
    src/ota_request.c src/security_policy.c managed_components/espressif__cjson/cJSON/cJSON.c \
    tests/test_ota_request.c -lm -o "$test_binary"
"$test_binary"
cc -std=c11 -Wall -Wextra -Werror -Iinclude \
    src/panel_topics.c tests/test_panel_topics.c -o "$test_binary"
"$test_binary"
cc -std=c11 -Wall -Wextra -Werror -Itests/stubs -Iinclude \
    -Imanaged_components/espressif__cjson/cJSON \
    tests/test_config_persistence.c src/page_manager.c \
    managed_components/espressif__cjson/cJSON/cJSON.c -lm -o "$test_binary"
"$test_binary"
cc -std=c11 -Wall -Wextra -Werror -Iinclude \
    -Imanaged_components/espressif__cjson/cJSON \
    src/media_index.c managed_components/espressif__cjson/cJSON/cJSON.c \
    tests/test_media_index.c -lm -o "$test_binary"
"$test_binary"
cc -std=c11 -Wall -Wextra -Werror -Iinclude \
    src/ui_symbols.c tests/test_ui_symbols.c -o "$test_binary"
"$test_binary"

grep -qx 'CONFIG_LV_USE_CUSTOM_MALLOC=y' sdkconfig.defaults
cc -std=c11 -Wall -Wextra -Werror -Itests/stubs -Imanaged_components/lvgl__lvgl \
    -DLV_CONF_SKIP -DLV_USE_STDLIB_MALLOC=LV_STDLIB_CUSTOM \
    src/lvgl_memory.c tests/test_lvgl_memory.c -o "$test_binary"
"$test_binary"
for allocator in LV_STDLIB_BUILTIN LV_STDLIB_CLIB; do
    if errors=$(cc -std=c11 -Itests/stubs -Imanaged_components/lvgl__lvgl \
        -DLV_CONF_SKIP -DLV_USE_STDLIB_MALLOC="$allocator" \
        -fsyntax-only src/lvgl_memory.c 2>&1); then
        echo "Unexpectedly accepted stale allocator $allocator" >&2
        exit 1
    fi
    printf '%s\n' "$errors" | grep -q 'Select LV_USE_CUSTOM_MALLOC'
done
