#!/usr/bin/env bash
# Lint, type-check, and test the Python code with the locked dependencies. They compile firmware
# sources against managed components, so build the firmware first.
set -euo pipefail
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
python3 -m venv "$work/uv"
"$work/uv/bin/pip" install --quiet --no-cache-dir --require-hashes -r tools/uv-requirements.txt
# Keep the environment out of the checkout and leave a developer's .venv alone.
export UV_PROJECT_ENVIRONMENT="$work/venv" UV_CACHE_DIR="$work/cache"
"$work/uv/bin/uv" sync --locked --quiet
"$work/uv/bin/uv" run --locked ruff check
"$work/uv/bin/uv" run --locked mypy
"$work/uv/bin/uv" run --locked python tools/sync_custom_component.py --check
PYTHONPATH=. "$work/uv/bin/uv" run --locked pytest tests -q -p no:cacheprovider
