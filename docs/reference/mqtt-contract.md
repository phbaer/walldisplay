# MQTT contract

The topics, payloads, and Home Assistant entities of a panel, for release `1.4.0` with MQTT
contract `14`. You need this page to write your own automations, restrict broker rights,
or find a fault. The integration and the blueprint handle all of it for you.

## Topics

Every topic starts with the panel's MQTT topic, here `<base>`, for example
`panel/living-room`.

| Topic | Meaning | Retained |
| --- | --- | --- |
| `<base>/status` | `online`, or `offline` when the connection ends, also unexpectedly | Yes |
| `<base>/set/...` | What the panel shows and how it is configured | Yes |
| `<base>/cmd/...` | Commands to the panel and presses on it. The panel ignores retained commands. | No |
| `<base>/state/...` | What the panel reports: accepted values and diagnostics | Yes, except the setup code |

The panel accepts messages of up to 2047 bytes and ignores longer ones. It reports a
rejected page layout in `state/config/error` and keeps the last working one.

`set/blueprint_info` carries the version of the sending side, for example
`{"version":"1.4.0","contract":"14"}`. The **Contract Compatible** entity shows whether it
matches the panel. Update both sides together: an older side ignores fields it does not
know.

## What the panel shows

| Topic under `<base>/set/` | Payload |
| --- | --- |
| `name` | Name of the panel. It derives the hostname and reports it in `state/hostname`. |
| `clock`, `date` | Text for the top bar. A clock message also tells the panel that Home Assistant is alive, so it is sent every minute. |
| `chipN` (N = 1–4) | Text of the chip; empty hides it. |
| `chipN/color` | `#RRGGBB`, or `ok`, `warn`, `alert`, `blue`, `neutral`. |
| `chipN/icon`, `buttonN/icon` | Name of a [symbol](button-symbols.md); empty or unknown shows none. |
| `buttonN/label` (N = 1–5) | Text of the footer button. |
| `buttonN/state` | `on`, `off`, or another state of its entity. |
| `grid/N` (N = 1–6) | `{"label":"Lights","icon":"light","state":"on"}`; the state `stateless` marks a button that only runs an action. |
| `pages` | [Page layout](#page-layout) |
| `display_power` | `{"dim_after":300,"off_after":600,"dim_percent":20}`; 0 seconds turns a step off. |
| `weather` | [Weather](#weather) |
| `media`, `media/power`, `media/browse` | [Media](#media) |
| `screenshots_enabled` | `ON` or `OFF` |

The inputs for name, clock, date, weather, media, chips, footer buttons, and
`display_power` also work as retained `state/...` topics.

### Page layout

```json
{"pages":["weather","media","about"],"default_page":"weather","titles":{"weather":"Weather","media":"Media","buttons":"Buttons","about":"About"},"tab_titles":false}
```

`pages` holds up to five different pages. The payload must be shorter than 1024 bytes. The
accepted layout is in `state/config/pages`.

### Weather

Plain text, or JSON with these fields, all optional:

| Field | Meaning |
| --- | --- |
| `condition` | Weather condition of Home Assistant, for example `rainy`. |
| `temperature`, `humidity`, `pressure`, `wind_speed`, `rainfall`, `irradiance` | Current values. |
| `wind_unit`, `rainfall_unit`, `irradiance_unit`, `pressure_unit` | Units; `pressure_unit` defaults to `hPa`. |
| `forecast` | Up to three days: `[{"day":"Mon","condition":"sunny","high":21,"low":12}]`. |
| `trend` | Up to 25 hourly temperatures, the current one last. |
| `trend_day_start` | Position in `trend` of the first value of today, or `null`. |
| `trend_forecast` | Up to 12 hourly temperatures after now. |
| `rain_history`, `rain_forecast` | Rain per hour for `trend` and `trend_forecast`. |
| `rain_forecast_unit` | Unit of both rain series; default `mm`. |
| `pressure_trend`, `pressure_forecast` | Air pressure per hour, `null` where unknown. The forecast is shifted to continue from the current value. |

### Media

```json
{"state":"playing","title":"Track","artist":"Artist","album":"Album","source":"Radio","volume_level":0.4,"artwork_url":"https://example.invalid/cover.jpg"}
```

`set/media` also accepts plain text. The panel loads the cover from `artwork_url`, which
must be a baseline JPEG. `set/media/power` is
`{"configured":true,"state":"on"}`; the power button appears only when `configured` is
true.

## Commands

| Topic under `<base>/cmd/` | Payload and effect |
| --- | --- |
| `wake` | Wakes the display. |
| `sync` | Asks Home Assistant to send everything again. |
| `page` | Shows an enabled page, or `about`. |
| `screenshot` | Captures the screen; an optional name of letters, digits, `_`, `-`. |
| `update` | Installs firmware: the HTTPS address of a manifest, or `{"url":"https://…","allow_downgrade":true}`. |
| `config/default_page` | Changes the startup page. |
| `config/base_topic` | Changes the MQTT topic and restarts the panel. |
| `config/screenshot_token` | Sets the screenshot token. It is never reported back. |
| `config/setup_code` | Any text; the panel answers once in `state/config/setup_code`. |
| `config/ap` | `ON` or `OFF`: opens or closes the setup network. |
| `config/reboot` | Restarts the panel. `cmd/reboot` does the same. |
| `config/factory_reset` | Erases all settings and restarts the panel. |

The panel itself sends these when someone presses a button:

| Topic under `<base>/cmd/` | Sent when |
| --- | --- |
| `buttonN` | Footer button: `toggle`. |
| `gridN` | Button on the buttons page: `press`. |
| `media/previous`, `media/play_pause`, `media/next`, `media/volume_down`, `media/volume_up` | The media buttons. |
| `media/volume` | The volume slider: 0 to 100. |
| `media/power_off` | The power button; it toggles the configured switch. |
| `media/browse`, `media/play` | The library, see below. |

## Media browsing

The panel asks for a folder with a message to `cmd/media/browse`:

```json
{"media_content_type":"album","media_content_id":"42","offset":0,"index":true}
```

Without type and ID it asks for the top folder. The favourites have `favorites` as both.
Home Assistant answers on `set/media/browse`, not retained, with up to eight entries:

```json
{"title":"Albums","children_media_class":"album","offset":0,"total":3,"items":[{"title":"Album","media_content_type":"album","media_content_id":"42","media_class":"album","can_expand":true,"can_play":true}]}
```

| Field | Meaning |
| --- | --- |
| `offset`, `total` | Position of the first entry, and the number of entries. The panel ignores an answer with another `offset` than it asked for. |
| `media_class`, `children_media_class` | Choose the symbols, and a grid of covers for albums, artists, and similar. |
| `thumbnail` (entry), `thumbnail_base` | Integration only: entry `N` has a cover at `<thumbnail_base>N`. |
| `index` | On request, for alphabetical folders with at least 20 entries: `[["#",0],["A",7]]`, the first position of each letter. |
| `error` | The request failed. |

Without an answer the panel reports a failure after eight seconds. `cmd/media/play` carries
the type and ID of the entry to play. An index for names that the player sorts by surname
can start a few entries off.

The integration serves covers without a login, at addresses that contain a random token.

## What the panel reports

| Topic under `<base>/state/` | Content |
| --- | --- |
| `device` | Addresses, Wi-Fi, versions, uptime, last reset reason, memory, and flags. `ipv6_global` prefers a local address (ULA) over a global one. `firmware_build` is the source commit, with `-dirty` for a build with local changes. |
| `update` | `state` (`idle`, `queued`, `checking`, `installing`, `error`), with details and version. |
| `screenshot` | State, name, address, and size of the last capture, or the error and where it happened. |
| `page` | The page that is shown. |
| `config/pages`, `config/default_page`, `config/ap`, `config/base_topic` | Current configuration. |
| `config/error` | The last rejected configuration. |
| `config/setup_code` | The setup code, once after a request, not retained. |
| `contract_version` | The panel's MQTT contract. |
| `buttonN_action` | Last press of a footer button. |

Other `state/...` topics repeat the accepted `set/...` value. Passwords and tokens are never
reported.

## Entities in Home Assistant

The panel announces its entities through MQTT Discovery, whether you use the integration or
the blueprint. The integration adds its own buttons, events, and the screenshot picture to
the same device.

| Entities | Purpose |
| --- | --- |
| **Current Panel Page**, **Default Panel Widget** | Show a page now; choose the startup page. |
| **Wake Panel**, **Sync Panel**, **Reboot Panel** | Commands without a setting. |
| **Factory Reset and Reboot** | Erases all settings. |
| **Dim After**, **Screen Off After**, **Dim Brightness** | Display settings. |
| **Panel Name**, **Panel MQTT Topic** | Name and topic. |
| **Setup Access Point**, **Setup Code**, **Show Setup Code** | The [setup page](../../README.md#open-the-setup-page-again). The last two are disabled by default. |
| **Firmware Update Status**, **Panel Update Manifest URL** | [Updates](../how-to/build-and-release.md#install-an-update-by-hand). |
| **Capture Screenshot**, **Capture Named Screenshot**, **Screenshot Status**, **Screenshot Token**, **Enable Screenshots** | [Screenshots](../how-to/screenshots.md). |
| **Device Diagnostics**, **IP Address**, **Wi-Fi Signal**, **Uptime**, **Last Reset Reason**, and others | Diagnostics. |
| **Footer N …**, **Buttons Page N …**, **Chip N …**, **Media …**, and the entities ending in **Payload** | Every topic above as an entity, mainly for tests. Text entities take at most 255 characters. |

Changes on these entities last until the integration or blueprint sends its own values
again. Edit the configuration there for lasting changes.
