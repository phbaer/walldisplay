#!/usr/bin/env bash
# Build and check firmware. Never signs: no build job receives the signing key.
set -euo pipefail
mode="${1:?Expected build or release}"
case "$mode" in
  build) ;;
  release) : "${FIRMWARE_VERSION:?Release builds require FIRMWARE_VERSION}" ;;
  *) echo 'Expected build or release' >&2; exit 1 ;;
esac
source "${IDF_PATH:?Activate ESP-IDF or use the ESP-IDF container}/export.sh"
test -f config/panel_config.yaml || cp config/panel_config.example.yaml config/panel_config.yaml
if [ "$mode" = release ]; then
  # Unsigned: a separate job that compiles nothing holds the signing key.
  python tools/build_preview_firmware.py --version "$FIRMWARE_VERSION" --build-dir build
else
  idf.py set-target esp32s3
  idf.py build
fi
sh tests/run_unit_tests.sh
python tools/check_ota_stack.py
