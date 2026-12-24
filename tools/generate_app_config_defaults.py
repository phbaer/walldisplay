#!/usr/bin/env python3
"""Generate C header with app defaults from a simple YAML file."""

from __future__ import annotations

import sys
import json
from pathlib import Path


REQUIRED_KEYS = [
    ("wifi", "ssid"),
    ("wifi", "password"),
    ("mqtt", "uri"),
    ("mqtt", "username"),
    ("mqtt", "password"),
    ("homeassistant", "discovery_prefix"),
    ("homeassistant", "base_topic"),
    ("homeassistant", "enable_discovery"),
]


def parse_value(raw: str):
    value = raw.strip()
    if value.startswith('"') and value.endswith('"'):
        return value[1:-1]
    if value.startswith("'") and value.endswith("'"):
        return value[1:-1]

    lower = value.lower()
    if lower in ("true", "false"):
        return lower == "true"

    return value


def parse_simple_yaml(path: Path):
    data = {}
    section = None

    for idx, line in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        stripped = line.strip()

        if not stripped or stripped.startswith("#"):
            continue

        if not line.startswith(" "):
            if not stripped.endswith(":"):
                raise ValueError(f"{path}:{idx}: expected top-level section ending with ':'")
            section = stripped[:-1].strip()
            if not section:
                raise ValueError(f"{path}:{idx}: empty section name")
            data.setdefault(section, {})
            continue

        if section is None:
            raise ValueError(f"{path}:{idx}: found nested key before any section")

        if not line.startswith("  "):
            raise ValueError(f"{path}:{idx}: expected two-space indentation for keys")

        key_line = line[2:].strip()
        if ":" not in key_line:
            raise ValueError(f"{path}:{idx}: expected key:value entry")

        key, raw_value = key_line.split(":", 1)
        key = key.strip()
        if not key:
            raise ValueError(f"{path}:{idx}: empty key")

        data[section][key] = parse_value(raw_value)

    return data


def escape_c_string(value: str) -> str:
    return value.replace("\\", "\\\\").replace('"', '\\"')


def main(argv: list[str]) -> int:
    if len(argv) != 3:
        print("Usage: generate_app_config_defaults.py <input_yaml> <output_header>", file=sys.stderr)
        return 2

    input_yaml = Path(argv[1])
    output_header = Path(argv[2])

    config = parse_simple_yaml(input_yaml)

    missing = [(s, k) for (s, k) in REQUIRED_KEYS if s not in config or k not in config[s]]
    if missing:
        missing_text = ", ".join(f"{s}.{k}" for (s, k) in missing)
        raise ValueError(f"Missing required keys: {missing_text}")

    enable_discovery = config["homeassistant"]["enable_discovery"]
    if not isinstance(enable_discovery, bool):
        raise ValueError("homeassistant.enable_discovery must be true or false")

    display = config.get("display", {})
    pages = [display.get(f"page{i}", default) for i, default in enumerate(("weather", "media", "none", "none", "none"), 1)]
    pages = [page for page in pages if page != "none"]
    initial = display.get("default_page", "weather")
    names = ("weather", "media", "buttons", "about")
    if not pages or any(page not in names for page in pages) or len(set(pages)) != len(pages) or initial not in pages:
        raise ValueError("display requires unique enabled pages and an enabled default_page")
    titles = {name: display.get(f"{name}_title", name.title()) for name in names}
    if any(not isinstance(title, str) or len(title.encode("utf-8")) > 48 for title in titles.values()):
        raise ValueError("display titles must be at most 48 UTF-8 bytes")
    tab_titles = display.get("tab_titles", False)
    if not isinstance(tab_titles, bool):
        raise ValueError("display.tab_titles must be true or false")
    layout_json = json.dumps({"pages": pages, "default_page": initial, "titles": titles, "tab_titles": tab_titles},
                             ensure_ascii=False)

    require_tls = config["mqtt"].get("require_tls", True)
    if not isinstance(require_tls, bool):
        raise ValueError("mqtt.require_tls must be true or false")
    ca_file = config["mqtt"].get("ca_certificate_file", "")
    if ca_file and (not isinstance(ca_file, str) or Path(ca_file).name != ca_file or not ca_file.endswith(".pem")):
        raise ValueError("mqtt.ca_certificate_file must be a PEM filename in config/")
    ca_pem = (input_yaml.parent / ca_file).read_text() if ca_file else ""
    token = config.get("security", {}).get("screenshot_token", "")
    if token and (not isinstance(token, str) or not 32 <= len(token) <= 64 or not token.isascii() or not token.isalnum()):
        raise ValueError("security.screenshot_token must be empty or 32–64 ASCII alphanumeric characters")

    output = f"""#pragma once

/* Auto-generated from config/panel_config.yaml. Do not edit manually. */
#define APPCFG_DEFAULT_WIFI_SSID \"{escape_c_string(str(config['wifi']['ssid']))}\"
#define APPCFG_DEFAULT_WIFI_PASSWORD \"{escape_c_string(str(config['wifi']['password']))}\"
#define APPCFG_DEFAULT_MQTT_URI \"{escape_c_string(str(config['mqtt']['uri']))}\"
#define APPCFG_DEFAULT_MQTT_USERNAME \"{escape_c_string(str(config['mqtt']['username']))}\"
#define APPCFG_DEFAULT_MQTT_PASSWORD \"{escape_c_string(str(config['mqtt']['password']))}\"
#define APPCFG_DEFAULT_DISCOVERY_PREFIX \"{escape_c_string(str(config['homeassistant']['discovery_prefix']))}\"
#define APPCFG_DEFAULT_BASE_TOPIC \"{escape_c_string(str(config['homeassistant']['base_topic']))}\"
#define APPCFG_DEFAULT_ENABLE_DISCOVERY {1 if enable_discovery else 0}
#define APPCFG_MQTT_REQUIRE_TLS {1 if require_tls else 0}
#define APPCFG_MQTT_CA_CERTIFICATE {json.dumps(ca_pem)}
#define APPCFG_SCREENSHOT_TOKEN {json.dumps(token)}
#define APPCFG_DEFAULT_LAYOUT_JSON "{escape_c_string(layout_json)}"
"""

    output_header.parent.mkdir(parents=True, exist_ok=True)
    output_header.write_text(output, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
