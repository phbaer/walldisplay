# Development

For people who change the code. The working rules are in [AGENTS.md](../AGENTS.md), the
build in [Builds, updates, and releases](how-to/build-and-release.md#build-your-own-firmware).

## Structure

| Part | Location |
| --- | --- |
| Firmware (C, C++ for the widgets) | `src/`, `include/walldisplay/` |
| Integration | `custom_components/walldisplay_sync/`; the copy under `config/` is generated |
| Blueprint | `config/blueprints/automation/walldisplay/mqtt_sync.yaml` |
| Tests | `tests/` |
| WireGuard trial in the emulator | `experiments/wireguard/` |

The main firmware modules:

| Module | Task |
| --- | --- |
| `app_config.c` | Settings. Readers get immutable snapshots; setters write to NVS first, then publish a new snapshot. Fetch it again after a change. WireGuard keys are not in the snapshots. |
| `panel_topics.c`, `app_main.c` | MQTT topics, and the handlers for commands, configuration, and state. |
| `panel_commands.c` | Turns actions of the user interface into MQTT messages. |
| `page_manager.c` | Page layout and navigation, independent of LVGL. |
| `ui.c`, `*_widget.cpp`, `media_browser.cpp`, `ui_glass.c`, `ui_theme.h` | Display. |
| `ArtworkService` | Downloads and scales covers and thumbnails; covers come first. |
| `wifi_manager.c`, `wifi_networks.c` | Station, known networks, setup network, connection tests. |
| `setup_portal.c`, `setup_access.c` | Setup page, setup code, and its session. |
| `network_client.c`, `dns_servers.c`, `network_time.c`, `tunnel.c`, `wireguard_config.c` | IPv4/IPv6 choice, DNS order, clock, WireGuard. |
| `ota_manager.c` | Updates and rollback. |

## Constraints that are easy to break

- **Memory:** LVGL allocates only from PSRAM (`lvgl_memory.c`). Internal RAM is needed for
  Wi-Fi, DMA, and TLS. The serial log reports it every minute; a small `largest` value
  means that it is fragmented.
- **Display:** two full frame buffers in PSRAM, a 10 MHz pixel clock, and opaque surfaces.
  Translucent layers and shadows cost too much bandwidth and show bands.
- **OTA stack:** the download function must stay a separate frame; `check_ota_stack.py`
  checks this.
- **lwIP:** never call `esp_sntp_setservername()` from lwIP's own thread; it waits for that
  thread and the panel freezes. The WireGuard library, in contrast, must be called there.
- **WireGuard:** `CONFIG_LWIP_PPP_SUPPORT=y` is required, or the panel crashes when the
  tunnel starts. `CONFIG_WIREGUARD_MAX_SRC_IPS` must be above 1. The MTU stays at 1280,
  because lwIP does not reassemble packets. The library does not notice a restarted
  server, so `tunnel.c` rebuilds a silent tunnel.
- **Storage:** the `storage` partition keeps the type `spiffs`, although it holds LittleFS, so
  that updates need no new partition table.
- **Symbols:** the list is in `ui_symbols.c`. The integration, the blueprint, and the
  [symbol page](reference/button-symbols.md) must offer the same names; the tests check it.
- **Two paths:** the blueprint and the integration implement the same behaviour. Change
  both.

## Known debt

- `async_setup_entry` in the integration and `app_config_set_portal_config` in the firmware
  have grown too large to change safely.
- There is no `SECURITY.md` that says how to report a vulnerability.
- Security decisions are in the [threat model](explanation/threat-model.md); there are no
  separate decision records.

## Checks

Build the firmware first; the tests compile parts of it with its downloaded components.

```sh
sh tests/run_unit_tests.sh
uv run ruff check && uv run mypy
PYTHONPATH=. uv run pytest tests -q
python tools/sync_custom_component.py --check
python tools/check_ota_stack.py          # with ESP-IDF active
```

After a change to the integration, run `python tools/sync_custom_component.py`. After a
change of the version in `pyproject.toml` or of the MQTT contract in `app_config.h`, run
`python tools/sync_project_version.py`. Fonts come from `tools/generate_ui_fonts.sh`.

## Try on a panel before a stable release

Automated tests do not cover the radio, the display, or a loss of power. On one panel:

- [ ] Flash the factory image to an erased panel and complete the setup with a phone.
- [ ] A wrong Wi-Fi password and an unreachable broker leave the saved settings intact.
- [ ] The setup page of a configured panel shows nothing before the right code.
- [ ] The setup network opens after a loss of power without a known network, and not after
      a restart.
- [ ] Both ways to connect Home Assistant fill every page, and all buttons work.
- [ ] An update from the previous release succeeds, and firmware that cannot reach the
      broker is rolled back.
- [ ] The panel runs for an hour without a restart and with steady memory.

`tools/acceptance_check.py` checks the factory image and the manifest before you start.
