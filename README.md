# Guition Wall Panel Firmware

Firmware for the ESP32-4848S040 wall panel, built with ESP-IDF, LVGL, MQTT, and Home Assistant MQTT Discovery. It shows time, weather, media, a full-screen music library, and an About page with live device and network diagnostics, optional measurement chips, a configurable sequence of weather, media, buttons, and About pages selected from right-edge tabs, and up to five footer buttons; supports display dimming, HTTPS OTA with rollback, diagnostics, and screenshots.

## Panel screenshots

Actual panel captures from firmware 1.4.0 with only the device name, hostname, and IP addresses redacted; page names and layout are preserved. See the [screenshot gallery](docs/screenshots/README.md) for full-size images and capture instructions.

| Weather | Media | About |
| --- | --- | --- |
| ![Weather page](docs/screenshots/weather-redacted.png) | ![Media playback page](docs/screenshots/media-redacted.png) | ![About page with identifying details redacted](docs/screenshots/about-redacted.png) |

## Install a precompiled release (normal users)

Signed firmware releases are published on the [Forgejo releases page](https://git.baer.one/phbaer/walldisplay/releases). A normal user does not need ESP-IDF or this source tree to flash a release:

1. Confirm that the panel is an ESP32-S3 Guition ESP32-4848S040 with 16 MB flash, and connect its USB port. Use a data-capable USB cable.
2. Open the release you want and download `walldisplay-<version>-factory.bin` for normal factory flashing and `walldisplay-<version>.bin` for signed OTA updates. The release also includes `walldisplay-<version>-factory.tar.gz` with the individual partition files for advanced recovery or selective flashing.
3. Install Espressif's `esptool` in a temporary Python environment:

   ```sh
   python -m venv /tmp/walldisplay-esptool
   /tmp/walldisplay-esptool/bin/pip install esptool
   ```

4. Replace `<PORT>` with the panel's serial device (`/dev/ttyUSB0`, `/dev/ttyACM0`, or the corresponding Windows COM port), then flash the complete factory image at offset zero:

   ```sh
   /tmp/walldisplay-esptool/bin/esptool \
     --chip esp32s3 --port <PORT> write-flash \
     --flash-mode dio --flash-size keep --flash-freq 80m \
     0x0000 walldisplay-<version>-factory.bin
   ```

   A factory flash replaces the firmware partitions but does not create Wi-Fi or MQTT credentials. After reboot, continue with [Initial setup](#initial-setup) and [Home Assistant](#home-assistant).

Published firmware releases are signed and can be configured on first boot through the local setup AP. Ordinary branch and PR workflow artifacts are unsigned development builds and cannot be installed through OTA. A maintainer can request a signed PR preview by adding the `firmware-preview` label after reviewing the exact PR head; Home Assistant's **Install Firmware Update** button or Repairs flow can then install the published preview on panels with a trusted signed baseline, if **Offer pull request previews** is on for that panel. Existing panels on that baseline can also use a normal signed release through the same flow. Before advertising a generic factory image as production-ready, run the [SoftAP provisioning acceptance procedure](docs/acceptance/softap-provisioning.md); the provisioning design is captured in the [SoftAP provisioning handover](docs/plans/softap-provisioning-handover.md).

For advanced recovery, unpack the factory archive and flash its individual files at the offsets in `partitions.csv`; the current layout uses bootloader `0x0000`, partition table `0x8000`, OTA data `0x14000`, and application `0x30000`. The merged factory image is the recommended normal-user path.

## Build and configuration

Install ESP-IDF 6.1.1, the version of the `espressif/idf:v6.1.1` container that release and CI builds use. The firmware builds with ESP-IDF 6.1.1; the dependency lock file records the ESP-IDF and component versions. Adjust the path below to your installed version, then configure and flash:

```sh
source "$HOME/.espressif/v6.1.1/esp-idf/export.sh"
cp config/panel_config.example.yaml config/panel_config.yaml
# Edit Wi-Fi, MQTT, discovery, and the base topic.
idf.py set-target esp32s3
idf.py build
idf.py -p <PORT> flash monitor
```

For an existing `sdkconfig`, run `idf.py menuconfig`, search for `LV_USE_CUSTOM_MALLOC`, and select **Implement the functions externally** under **Malloc functions source**. Save and rebuild. This preserves local settings. The build rejects older allocator selections because the [display and networking memory budget](docs/explanation/hardware-and-updates.md) depends on PSRAM.

There are two supported deployment modes:

* **Preconfigured deployment:** put the target Wi-Fi and MQTT values in
  `config/panel_config.yaml` before building. These values are compiled into
  the firmware as defaults, so a new device can connect immediately even when
  its `appcfg` and runtime `nvs` partitions are blank. Provisioned values saved
  later take precedence over those defaults.
* **Generic factory/provisioning deployment:** build with the example or an
  otherwise non-credentialed `panel_config.yaml`, and ship blank `appcfg` and
  runtime `nvs` partitions. With no valid stored credentials the device starts
  its setup access point and the user completes configuration through the
  portal. Do not include a customer Wi-Fi password, MQTT secret, or screenshot
  token in this image.

The partitions are deliberately separate: `appcfg` is the factory/provisioning
NVS area and writable runtime `nvs` stores user overrides. Erasing only one can
leave the other source of settings intact. Give each panel a distinct base
topic, such as `panel/guition-4848s040-kitchen`. Changing the discovered
**Panel MQTT Topic** entity persists the new topic and restarts the panel;
update the matching Home Assistant configuration to publish to the new topic.

## IPv4 and IPv6 networking

The station supports dual-stack Wi-Fi and IPv6-only networks using SLAAC.
Routers on IPv6-only networks must advertise an autonomous IPv6 prefix and DNS
servers through Router Advertisement RDNSS; stateful DHCPv6 address assignment
and DHCPv6-only DNS provisioning are not supported by this firmware. No
static IPv6 configuration is required. Existing development workspaces with an
older generated `sdkconfig` must enable the IPv6/SLAAC/RDNSS settings and
`CONFIG_LWIP_DNS_SETSERVER_WITH_NETIF` in
`idf.py menuconfig` or regenerate that file from `sdkconfig.defaults`; fresh
release builds use the committed defaults. The setup AP and captive DNS remain
IPv4 at `192.168.4.1`.

Startup and portal Wi-Fi validation accept either an IPv4 address or a preferred
IPv6 ULA/global address. A link-local address alone does not complete validation.
If Wi-Fi or router advertisements arrive after the initial 15-second boot wait,
a background worker starts MQTT once the station is ready. Disconnects and
address expiry are reflected by live interface queries rather than a latched
connection flag. The About page and `state/device.ipv6_global` show a preferred
ULA address when present, otherwise a global address; the existing field name is
retained. `ipv6_linklocal` remains a separate diagnostic.

The panel asks up to two DNS servers advertised by the router first and keeps
the first IPv4 server from DHCP as a backup. A name lookup moves on to the next
server after about seven seconds without an answer, so an advertised server that
does not respond slows connections down but does not take the panel offline.

MQTT, artwork HTTP(S), and signed OTA prefer IPv4 when the station has IPv4,
otherwise IPv6. A connection attempt that never connects moves the next attempt
to the other family: HTTP clients retry immediately, MQTT on its next
reconnect. The family that last connected to each destination (host and port)
is remembered for ten minutes, so the broker, the release host, and each artwork
host keep their own choice: a success on one host never changes another. A
failed attempt forgets its destination's remembered family, so the next attempt
starts from the default again. A remembered family is ignored once the station
no longer has an address of that family. Dropped MQTT sessions reconnect over
the family that worked, and later OTA range requests do not wait for a dead
family. IPv4 literals and bracketed IPv6 literals use only their own family.
The portal MQTT test allows up to 30 seconds for two connection attempts and
fails immediately on broker rejection. IPv6 literals in URIs must use brackets,
for example `mqtts://[fd12:3456:789a::10]:8883`; DNS hostnames matching TLS
certificates are recommended. TLS policy, CA verification, and hostname
verification are identical for both families. HTTP fallback does not restart a
partially downloaded body or bypass HTTP status, image, or firmware validation.
Address-family fallback is sequential, not simultaneous connection racing;
servers with IPv4-only addresses still require IPv4 connectivity (or suitable
network translation) from an IPv6-only panel. Setting a panel hostname does
not advertise an mDNS service; DNS naming remains a network responsibility.

The panel sets its clock (UTC) over NTP once it has an address and again every
hour. It asks the server named by DHCP option 42 first and falls back to
`2.pool.ntp.org`, which needs outbound UDP port 123. Only the
[WireGuard tunnel](#wireguard-tunnel) depends on the clock: without an NTP server
everything else works as before, and TLS connections still do not check
certificate dates. NTP answers are not authenticated, so do not
treat the clock as proof of time. The About page shows the time in UTC, the server
that answered last, and when; Home Assistant still supplies the clock in the header.
Workspaces with an older generated `sdkconfig`
need `CONFIG_LWIP_DHCP_GET_NTP_SRV` and `CONFIG_LWIP_SNTP_MAX_SERVERS=2`.

Screenshot status URLs prefer IPv4, otherwise a bracketed ULA/global IPv6 host.
For direct downloads use `http://[<ipv6-address>]:8080/screenshot.bmp` with the
usual bearer token. The Home Assistant preview proxy retains its private LAN
address policy; see [Home Assistant screenshot previews](docs/reference/mqtt-contract.md#screenshot-preview-in-home-assistant).
Both MQTT Sync and the custom integration use the same topics and network
behavior; the blueprint continues to use a passive integration companion for
image previews. Matter support is not included.

See the [IPv6 implementation and acceptance notes](docs/plans/ipv6.md) for the
fixed release selection and hardware verification matrix.

## WireGuard tunnel

A panel at a remote location can reach Home Assistant through a WireGuard server.
Whoever holds such a panel can read its keys and passwords, so read the
[known limitations](docs/explanation/known-limitations.md) first. The tunnel is off
until you configure it:

1. Create a client for the panel on the WireGuard server and export its file.
   Give every panel its own client.
2. Open the [setup page](docs/how-to/security-and-signing.md) and its **WireGuard
   tunnel** section. Paste the file or choose it.
3. Choose **Save and restart**, then look at the **WireGuard** section of the
   About page. It shows the state of the tunnel, the panel's address in it, the
   server, and the last handshake.

Each [Wi-Fi network](#several-wi-fi-networks) can go without the tunnel. On one that
uses it, the setup page tests only the Wi-Fi network, because the broker
may be out of reach until the restart. Leave the field blank to keep the saved
tunnel; tick **Remove the saved tunnel** to go without one.

- **What uses the tunnel:** the networks in `AllowedIPs`, up to four;
  `0.0.0.0/0` means everything. The panel's own Wi-Fi network stays direct.
- **When the tunnel is down,** the panel tries the direct route. Use `mqtts://`,
  so that this never sends the MQTT password in the clear.
- **DNS:** the server in `DNS` is asked first while the tunnel is up, the Wi-Fi
  network's own server second.
- **Clock:** the tunnel waits for [NTP](#ipv4-and-ipv6-networking), because the
  server refuses a known client with an older time.
- **Recovery:** a tunnel that has been silent for 20 seconds, or without MQTT for
  that long, is rebuilt; the wait doubles up to about five minutes.
- **Screenshots:** while the tunnel is up, screenshot URLs name the panel's tunnel
  address, so Home Assistant must be able to reach it.
- **Limits:** IPv4 only, inside the tunnel and for the server; one `[Peer]`; IPv6
  entries, `MTU`, `PersistentKeepalive` and commands in the file are ignored. An
  address that Home Assistant's name resolves to over IPv6 is reached directly.

The tunnel state is not published over MQTT yet, so neither the blueprint nor the
integration shows it. Workspaces with an older generated `sdkconfig` need
`CONFIG_LWIP_PPP_SUPPORT=y`; without it the panel crashes when the tunnel starts.
The [design notes](docs/plans/wireguard.md) explain the choices.

## Initial setup

The setup page opens on the panel's own Wi-Fi network; its About page shows the
network's name, password, and QR code. The page has three steps: the Wi-Fi
networks, the display name, and the optional connection to Home Assistant over
MQTT. **Test connections** tries them without saving. **Save and restart** tries
them again first, so a typo cannot replace working settings.

On first setup the page shows a **setup code**. Write it down: a configured panel
asks for it before it shows or changes anything. The integration also keeps it,
under **Configure** > **Setup code**, so you can look it up while the panel is
offline. With the blueprint, enable the panel's **Setup Code** and **Show Setup
Code** entities and press the button while the panel is connected; Home
Assistant's history then keeps the code. Without the code, you can only erase
the panel on the setup page and start over.

### Several Wi-Fi networks

A panel remembers up to five networks and joins the strongest one in range. When
it loses the network, it tries the same one first and then the others. Each
network has its own choice whether to use the [WireGuard tunnel](#wireguard-tunnel),
for example at a remote location but not at home. To add a network that is not in range,
tick **Save without testing**.

The setup network opens:

- on a panel without any Wi-Fi network, until it is configured;
- once after the panel was without power, if it has not reached the MQTT broker
  within two minutes. A restart, a crash, or an update does not open it. It closes
  when the panel reaches the broker, or after 15 minutes without use;
- while the **Setup Access Point** switch in Home Assistant is on, for up to 15
  minutes without use.

While someone uses the page, the panel does not look for its known networks.

1. **Prepare the panel and network.** Connect the panel's USB port, identify its serial port, and make sure it can reach the MQTT broker over the configured network. The target is the ESP32-S3 480×480 panel with 16 MB flash and octal PSRAM.
2. **Create the build configuration.** Copy `config/panel_config.example.yaml` to `config/panel_config.yaml` and set the Wi-Fi SSID/password, MQTTS broker URI, broker credentials, Home Assistant discovery prefix, and a unique `homeassistant.base_topic`. Keep `mqtt.require_tls: true` unless the broker is on an isolated trusted LAN; use a CA PEM in `config/` when the broker certificate is not in the ESP-IDF bundle. Set the initial page layout under `display`. Keep local configuration files out of version control.
3. **Flash a baseline.** With ESP-IDF 6.1.1 activated, run:

   ```sh
   idf.py set-target esp32s3
   idf.py build
   idf.py -p <PORT> flash monitor
   ```

   This produces an unsigned development image. It is suitable for first bring-up and local testing, but it rejects remote OTA requests. For OTA, flash a signed factory image from a Forgejo release, or build and sign one locally with the RSA-3072 key described in [Security and upgrading to 1.0.0](docs/how-to/security-and-signing.md). A signed baseline must be installed before later signed OTA updates can be accepted.
4. **Finish Home Assistant setup.** Confirm the panel publishes `online` and appears through MQTT Discovery. Choose exactly one of the [MQTT Sync blueprint](config/blueprints/automation/walldisplay/mqtt_sync.yaml) or the [`walldisplay_sync` custom integration](custom_components/walldisplay_sync). Set the same panel topic in that path, then configure the page sequence, entities, buttons, display timing, and (optionally) screenshots. The complete copy/paste documents are [panel_blueprint.yaml](config/examples/panel_blueprint.yaml) and [panel_integration.yaml](config/examples/panel_integration.yaml).
5. **Check updates.** The custom integration listens for the panel's retained firmware version and checks the configured HTTPS Forgejo releases API every six hours (the default follows this project). When a newer signed manifest is available, Home Assistant creates a fixable **Repairs** issue for that panel. The issue title and confirmation page show the current and available versions; confirming it publishes the manifest URL as a non-retained OTA command and closes the dialog immediately. The integration also has an **Install Firmware Update** button for each panel: each press checks the release feed again and requests the newest signed release, so a failed download is retried by pressing the button again without editing any URL. It reports an error instead of doing nothing when the panel is current, the feed is unreachable, or an update is already running. A per-panel lock rejects duplicate requests while the panel reports `queued`, `checking`, or `installing`; the repair remains until the panel reports the new version or an error. The panel verifies HTTPS, the image hash and size, and its configured signing key before rebooting, and refuses firmware older than its own unless the request [explicitly allows a downgrade](docs/how-to/build-and-release.md#install-older-firmware). Release candidates are offered like stable releases; signed pull request previews are offered only after you turn on **Offer pull request previews** (`update_previews: true`), which is off by default. Set `update_api_url` in the integration YAML or its **Firmware updates** UI step to follow a fork or another anonymously readable compatible release feed; leave it empty to disable checks. The blueprint remains a synchronization-only path and does not perform automatic update checks.

## Home Assistant

Choose exactly one synchronization path per panel topic:

- Import [MQTT Sync](config/blueprints/automation/walldisplay/mqtt_sync.yaml) and set `panel_topic` and the desired panel settings. Weather and media entities are optional, allowing a buttons-only panel. It needs Home Assistant 2025.6 or later. Blueprint templates cannot read Home Assistant's own address, so set **Home Assistant URL for cover art** if your player serves its covers through Home Assistant. It also owns configured footer-action sequences and optional wake-up triggers. These sequences run inside the automation, so a long one (for example with a delay) holds up the clock and other buttons; put it in a script and start that with `script.turn_on`. The integration does not wait for actions.
- Or install [`walldisplay_sync`](custom_components/walldisplay_sync) as a custom integration (the equivalent deployable copy is under `config/custom_components/`). Its native Setup and Configure flows manage panel settings and reload the integration after saving; the **Firmware updates** step accepts an HTTPS release API URL (or an empty value to disable checks) and validates it before saving. The package includes `translations/en.json`, which Home Assistant uses to render config-flow and repair text. After replacing an installed copy, restart Home Assistant and hard-refresh the browser so its integration and translation caches are rebuilt. It provides standard entities and events, so create normal automations for action-only **Footer Button N** and **Buttons Page N** event entities and for external events that press **Wake Panel**.

Both paths publish time, weather, media, chips, and footer state; map media commands to the selected media player. Neither republishes media or chip state when an entity reports only attribute updates that change nothing the panel shows (LMS players, for example, report their position every few seconds); a panel coming online or asking for a sync still receives everything. The integration also refreshes the weather from every configured weather sensor, so it gathers changes for 5 seconds into one refresh and skips an unchanged weather payload; the blueprint refreshes the weather only when the weather entity changes and every 30 minutes, so it needs neither. The media page's **Browse** view can browse the configured player's Home Assistant media tree, including Lyrion Music Server favourites and library categories, and play selected items. It uses Home Assistant's `media_player.browse_media` and `media_player.play_media` actions; results are limited by the player's browse limit. Two buttons at the bottom of the media page open it full screen: **Favourites** goes straight to the player's own favourites (for Lyrion Music Server, its **Favorites** folder), and **Library** opens the rest of the media tree, where that folder is left out. The panel no longer has favourites of its own; configure them in the player. The browser shows a flat list: each row shows a 48 px media-class icon (folder, artist, album, playlist, track, radio, podcast, genre, …), the title on one line, and a chevron for folders or a play glyph for playable items; items that can both open and play have a separate play button. With the custom integration, rows show cover thumbnails, and folders whose children are albums, artists, playlists, podcasts, movies, shows, or seasons switch to a four-column cover grid. Results load eight at a time as the list scrolls in either direction, keeping at most 24 items in memory; a failed page shows **Couldn't load. Tap to try again.** in place. A strip at the bottom shows the current title and artist with a play/pause button, and tapping an item to play it confirms with **Starting …**. Alphabetical folders with at least 20 items, such as albums and artists, show a strip of letters on the right: tap a letter, or slide along the strip and let go, to jump to its first item. Back restores the parent folder and scroll position. Close returns to the media page and its transport controls and favourite shortcuts; the library also closes when the display dims. The blueprint provides the same list with media-class icons but no thumbnails, because serving resized artwork needs the integration's HTTP view. See the [browse MQTT messages](docs/reference/mqtt-contract.md#media-browsing). Do not enable both synchronization paths for one panel, or they will duplicate state and commands. A preview-only integration entry is passive and may accompany the blueprint; see screenshot previews below. The integration is HACS-packaged from the repository-root custom-component directory.

## Configurable pages: YAML and Home Assistant UI

Choose an ordered sequence of up to five page slots with `page1` through `page5`. Each slot accepts `weather`, `media`, `buttons`, `about`, or `none`; skip `none` slots during navigation. Each built-in page can appear once, so the current set provides four distinct page types while the layout and navigation capacity is five. `default_page` must name an enabled page. Defaults remain weather → media, starting on weather. One-page layouts hide navigation and give the page the full width; multi-page layouts show a 72 px tab rail along the right edge, with one full-width tab per enabled page in the configured order. Each tab shows the page's icon (weather, music, grid, info) and spans an equal share of the rail height, so every tab is a large touch target. Set `tab_titles: true` (blueprint input **Show page titles on the tabs**, an integration Pages option, or `display.tab_titles` in the firmware defaults) to show each page's title under its icon; icons only is the default. The current tab is highlighted with an accent edge. Swiping left or right on the page content moves to the next or previous page. Applying a changed layout opens its startup page; repeated identical synchronization messages preserve the currently viewed page.

Set `weather_title`, `media_title`, `buttons_title`, and `about_title` to customize titles (48 UTF-8 bytes each). With `tab_titles` on, titles label the tabs, where about seven characters fit before they end in "…". The buttons page has no header of its own; its tab names it. `panel_name` is a human-readable display label: spaces, capitalization, and other printable UTF-8 characters are preserved. The firmware and `walldisplay_sync` derive a separate lowercase hyphenated `panel_hostname` (up to 32 characters), publish it as `state/hostname`, and use it for Wi-Fi hostname resolution. The About page displays the firmware version, short source commit ID, MQTT contract, hardware model, generated hostname, IPv4 address, a preferred IPv6 ULA or global address and a link-local IPv6 address when available, Wi-Fi MAC, connected SSID/RSSI/channel, Wi-Fi and MQTT configuration status, uptime, reset reason, and the [network time](#ipv4-and-ipv6-networking) with its server and last update. Home Assistant exposes the full commit ID as the **Firmware Build** diagnostic and as an attribute of **Device Diagnostics**. Local builds with source changes are marked `-dirty`. Network values refresh every five seconds and show `unavailable` until the interface has connected; passwords are never shown. The About page is always appended as the final navigation page, and becomes active when setup AP mode is enabled so its credentials are visible. The panel label appears on the About page. Measurement chips show a sensor's value; each chip has four optional limits, `chipN_alert_above`, `chipN_warn_above`, `chipN_warn_below`, and `chipN_alert_below` (the same names in the blueprint and the integration). A reading above an *above* limit or below a *below* limit takes the alert or warning colour, alert first; limits are exclusive, an empty limit is off, and a chip with no limits keeps the normal colour. For a room temperature, for example, warn below 19 and above 24 and alert below 16 and above 28. Empty limits are the default for new configurations; saved integration entries keep their stored values, and blueprint automations that never set a limit no longer turn every positive reading red. The top bar spans the full width: the clock and date at the left, the four measurement chips in fixed places of a 2×2 grid, and two link icons in a column at the right edge (green when healthy, amber while connecting, red when failed): Wi-Fi, and a home symbol that shows MQTT until the broker is connected, then Home Assistant (see the [MQTT contract](docs/reference/mqtt-contract.md) for the layout). The Wi-Fi icon also shows the signal strength, read every 10 seconds: while connected, its three arcs light from -80, -70 and -60 dBm and the arcs above the level are dimmed, so a weak link shows only the dot; the About page gives the exact RSSI. While a link is unhealthy the date is also replaced by a coloured message with an icon, such as **⚠ HA offline** or **⟳ Linking MQTT** (also **Joining Wi-Fi** and **Waiting for HA**), naming the first failing link in that order; the message stays on one line beside the chips. A panel that loses the broker while running turns the home symbol amber at once and shows **⟳ Linking MQTT** until it is connected again; a lost access point shows within 10 seconds as **⟳ Joining Wi-Fi**. The footer is a 56 px full-width bar divided into up to five equal segments with one-line labels, each optionally with a [button symbol](docs/reference/button-symbols.md) to its left or a symbol alone; stateful footer buttons show a small indicator bar that turns blue when on. When no footer button has a label or a symbol the bar is hidden and the page grows into its space. When the display dims after inactivity, the panel returns to the default page (except while the setup AP keeps About visible). A tap on a dark display only wakes it and does not press the control underneath; a dimmed display that is still visible responds to the tap normally. This release provides one instance of each built-in page; it does not yet support multiple media players or multiple button pages.

Both configuration paths support complete YAML and visual editing:

- **MQTT Sync blueprint:** use the automation's visual selectors or edit its `use_blueprint.input` mapping in YAML. [Complete blueprint example](config/examples/panel_blueprint.yaml) includes every input, including action sequences and wake-up triggers. Paste it into a new automation's YAML editor; when maintaining `automations.yaml` directly, add it as a list item. Use Home Assistant's automation editor for subsequent UI changes.
- **Custom integration:** start with **Set up with forms** or **Paste a YAML configuration**. Configuration schema version 2 is shared by YAML, forms, and runtime. Existing version-1 entries migrate automatically without losing settings; future schema versions are rejected. Setup and Configure both open a menu of short, sectioned forms: **Panel and media player**, **Pages and tabs**, **Weather**, **Clock and screen**, **Header chips**, **Footer buttons**, **Buttons page**, **Screenshots**, **Firmware updates**, and **YAML configuration**. The Configure menu starts with an **Open panel device** link to the panel's device, because Home Assistant lists a device only under the integration that owns it, here MQTT; until the panel has been discovered, the menu says so instead. Each field carries a help text; per-button and per-chip settings sit in their own collapsible sections, and unused slots start collapsed. The YAML editor exposes the entire settings mapping, including settings unrelated to pages. Copy it to a file, paste a replacement, then continue editing the same values through forms. In Configure, **Save** in a part saves it, reloads the integration and returns to the menu, so the dialog can be closed at any time without losing saved parts; the panel topic of an existing entry cannot change there. During Setup nothing is saved until **Finish setup**, which creates the entry. The blueprint groups its inputs into the same kind of collapsible sections. [Complete integration example](config/examples/panel_integration.yaml) includes every setting. This YAML is pasted into the integration editor; it is not a `walldisplay_sync:` block in `configuration.yaml`, and changes to an exported file are not automatically loaded. Omitted keys in a pasted replacement reset to defaults. An existing entry must retain its panel topic; create a new entry to configure a different panel.

Page and grid keys are identical in these two documents. Use `page1` through `page5` for the shared page slots. Existing footer keys retain their historical naming (`buttonN` in the blueprint, `footerN` in the integration); each footer button takes a label, an optional symbol (`buttonN_icon` / `footerN_icon`, same names as `gridN_icon`), or both. Header chips take `chipN_icon` in both paths; its default `auto` picks the symbol from the sensor's device class ([table](docs/reference/button-symbols.md#header-chip-symbols-from-the-sensor-type)). Panel favourite keys of earlier releases (`media_favoriteN_*` blueprint inputs, `favoriteN_*` integration keys) are ignored: the integration drops them from stored entries and pasted YAML, and leftover blueprint inputs have no effect. The integration deliberately exposes standard entities and events: manual automations are required for action-only buttons and wake-up triggers, and those automations can also be authored entirely in YAML or with Home Assistant's automation UI. Do not enable both synchronization paths for the same panel topic.

A minimal integration-editor configuration for a buttons-only panel is:

```yaml
panel_topic: panel/living-room
panel_name: walldisplay-living-room
page1: buttons
page2: none
page3: none
page4: none
page5: none
default_page: buttons
buttons_title: Room controls
grid1_label: Lights
grid1_state_entity: light.living_room
grid2_label: Movie night
```

The buttons page has six independent controls in two columns. `gridN_label` names a control and `gridN_icon` adds an optional symbol from the [button symbol list](docs/reference/button-symbols.md) (`none` for no symbol); a control with neither label nor symbol is hidden. Labels allow 96 UTF-8 bytes and are visually ellipsized when needed. An optional `gridN_state_entity` can be a light, switch, input boolean, or fan: pressing toggles it, `on` highlights it, and `unknown` / `unavailable` disables it. Without a state entity, the blueprint runs `gridN_action`, while the integration emits a `pressed` event through **Buttons Page N**. For the Movie night example, attach a manual automation to **Buttons Page 2** that activates your scene. These controls are independent of the existing five footer buttons.

Initial firmware page settings can also be specified in the `display` section of [panel_config.example.yaml](config/panel_config.example.yaml). The precedence is build-time defaults, then a valid saved runtime layout in NVS, then the selected Home Assistant synchronization path's retained layout. Saving an identical layout does not write NVS again. Page selection and titles survive restarts; button labels and state are restored through retained MQTT messages. Invalid layout input preserves the last working layout and reports an error at `state/config/error`.

## Documentation

This README is the overview and the first place to look: installation, build and configuration, networking, initial setup, the Home Assistant paths, page configuration, architecture, and development. Detailed material has one home each under [docs/](docs/README.md):

| Document | Kind | Contents |
| --- | --- | --- |
| [MQTT contract and Home Assistant entities](docs/reference/mqtt-contract.md) | Reference | Current release and contract version, topics, payloads, discovery entities, screenshots and previews. |
| [Security configuration and firmware signing](docs/how-to/security-and-signing.md) | How-to | MQTT TLS, setup AP and portal, command rules, screenshot tokens, OTA trust, broker ACLs, signing keys. |
| [Test builds and releases](docs/how-to/build-and-release.md) | How-to | Forgejo firmware builds and signed releases, GitHub integration releases, tags, recovery. |
| [Known limitations](docs/explanation/known-limitations.md) | Explanation | What the panel does not do or protect, and how to limit the damage of a lost panel. |
| [Hardware, display pipeline, and firmware updates](docs/explanation/hardware-and-updates.md) | Explanation | Frame buffers, memory placement, Wi-Fi limits, OTA behavior and rollback. |
| [SoftAP provisioning acceptance](docs/acceptance/softap-provisioning.md) | How-to | Hardware acceptance procedure for the setup AP and portal. |
| [Implementation notes](docs/plans/) | Explanation | Per-feature scope, fixed release selections, and verification status. |

## Architecture

Platform integration—ESP-IDF, FreeRTOS, MQTT, and LVGL entrypoints—remains C. The UI targets LVGL 9.6 and uses its per-flag object setters (`lv_obj_set_hidden()`, `lv_obj_set_clickable()` and the like) instead of the deprecated `lv_obj_add_flag()` / `lv_obj_remove_flag()`, so it no longer builds with LVGL 9.5. Self-contained components use C++ behind C-compatible headers: `PanelComponent` defines the widget boundary, `MediaWidget` owns media rendering, Unicode-safe media text, and `ArtworkService` owns artwork queuing, HTTP, gap-free JPEG scaling, double-buffered PSRAM artwork, and atomic display swaps. The bundled Noto Sans UI font includes Latin, Greek, Cyrillic, and common punctuation used in media metadata; unsupported scripts safely fall back to `?`. `page_manager.c` owns layout parsing, validation, serialization, and navigation policy independently of LVGL. The UI binds page IDs to LVGL roots, resizes them together, and applies visibility consistently. Weather and the six-button grid now own their rendering state in `WeatherWidget` / `ButtonsWidget` components behind C APIs. Pages are transparent over the wallpaper. The bars, tabs, forecast cards, buttons, and the library are frosted glass (`ui_glass.c`): at start-up the panel blurs the wallpaper once at quarter resolution into two tinted, dithered RGB565 copies in PSRAM (about 920 KB), a clearer one for controls, cards, and the active tab and a darker one for the bars, inactive tabs, and the library. Each glass object draws the slice of a copy that lies beneath it, with its own rounded corners. There are no drop shadows: on the RGB565 panel a soft falloff over the dark wallpaper bands into visible rings, so crisp 1 px borders and dividers separate the surfaces instead. The renderer therefore copies opaque pixels instead of re-blurring or blending translucent layers on every redraw; this only works because the backdrop is the static wallpaper. Without the PSRAM copies, glass falls back to solid surfaces. While media plays and a cover is shown, a blurred, darkened copy of the cover replaces the wallpaper behind every page, and glass darkens its slice of it at draw time with a rounded overlay, so control corners keep their shape; when playback pauses or stops, or the cover is cleared, the wallpaper returns. `ArtworkService` builds that 480 px backdrop on its worker task right after decoding the cover, into whichever of two PSRAM buffers (about 920 KB together, allocated on the first cover) the UI does not hold, so a new cover never changes pixels being drawn. Browse thumbnails use a separate lock from the cover path, because the library requests them with the LVGL lock held. Common visual primitives live in `ui_theme.h`: the 480 px screen grid (64 px top bar, 56 px footer, 72 px tab rail, 56 px minimum touch target), the colour palette, shared fonts, and pressed/checked/disabled styles. `MediaBrowser` (`media_browser.cpp`) owns the full-screen library: a sliding 24-item window with anchor-preserving scroll, a navigation stack of up to 12 levels, the letter strip for alphabetical folders (its index is parsed in `media_index.c`), request timeouts, and a PSRAM thumbnail pool. `ArtworkService` also downloads browse thumbnails from a lower-priority queue, so cover art always wins and a pending cover download interrupts and re-queues a thumbnail. Page and control icons come from a generated Font Awesome subset (`ui_font_icons_24.c`, `ui_icons.h`), and button symbols from the canonical table in `ui_symbols.c`, drawn at 24 px in the footer and 32 px (`ui_font_symbols_32.c`) on the buttons page, media titles use 16 px and media details 13 px Noto Sans, which also labels the weather graph axes; regenerate the fonts with `tools/generate_ui_fonts.sh`. UI callbacks emit typed `ui_action_t` intents; `panel_commands.c` maps them to MQTT independently of rendering.

Inbound MQTT is structured by `panel_topics.c`, which is independent of the MQTT client and unit-tested on the host. Every panel topic is `<base>/<suffix>`: the panel subscribes to the `set/#` and `cmd/#` wildcards plus each legacy `state/...` input alias (never `state/#`, where it publishes its own state), resolves the suffix once per message, and `app_main.c` routes it to one of three handlers: non-retained commands, `set/`-only configuration, and inputs that accept `set/` or the `state/` alias. An accepted `set/<name>` input is echoed as retained `state/<name>`. Because of the wildcards the broker also delivers the panel's own `cmd/...` publications back to it; they match no handler and are ignored. The panel account therefore needs read access to `<base>/set/#` and `<base>/cmd/#`, as in the [ACL example](config/mosquitto-acl.example).

`app_config.c` publishes the configuration as immutable snapshots. `app_config_get()` is safe on any task and returns the current snapshot; every setter runs under one writer lock, persists to NVS, then publishes a changed copy, so readers never see a half-written value. Use the returned pointer only within the current call and fetch it again after an update. The custom MQTT CA certificate is the one value kept outside the snapshots because of its size; it changes only in a portal save or factory reset, both of which reboot.

`wifi_manager.c` owns the station and its choice among the known networks (`wifi_networks.c` holds that list without driver calls), the setup AP with its password and idle timeout, and the candidate Wi-Fi/MQTT connection tests. `setup_access.c` owns the setup code and the session of the setup page. `setup_portal.c` owns the HTTP setup page, form parsing, captive DNS, and the rules for what a portal client may read or change, and calls `wifi_manager` for the tests. `network_client.c` owns address-family selection for MQTT and HTTP, and `dns_servers.c` the order of the DNS servers. `network_time.c` owns the clock; ask `network_time_valid()` before relying on the date. `tunnel.c` owns the optional WireGuard tunnel, its routes and DNS, and `wireguard_config.c` reads the client file. Its settings hold keys, so `app_config` hands them out only through `app_config_get_wireguard()`, not in the snapshots. Media controls and the shared header/footer remain in `ui.c`. Home Assistant field definitions, validation, and explicit migrations live in `configuration.py`, shared by forms, YAML, and runtime.

## Development

The repository's Python tools and tests use the dependencies declared in `pyproject.toml`; use `uv sync` to create the reproducible test environment. `pyproject.toml` is the canonical project-version source. After changing its `MAJOR.MINOR.PATCH` value, run `python tools/sync_project_version.py` and commit the generated updates to the firmware header, both integration manifests and compatibility payloads, and the blueprint metadata. Forgejo and GitHub workflows verify these checked-in references before building or packaging and fail if they drift. Tagged Forgejo builds pass the release tag separately to the signed firmware build, so the runtime version can include an RC suffix without changing the checked-in version. ESP-IDF and its Python environment remain separate prerequisites for firmware builds.

Run `sh tests/run_unit_tests.sh` before merging (power/layout, NVS recovery, MQTT framing, panel topic matching and subscriptions, DNS server order, network time, WireGuard file, known networks, setup code and setup page, replay/authentication, artwork-policy, media-index, and button-symbol tests; requires the managed cJSON dependency downloaded by the firmware build). The Python checks require the managed LittleFS dependency downloaded by `idf.py build`; they include full-size capture replacement and simulated NOR-flash power-loss recovery. They also compile actual firmware discovery and validate its payloads against Home Assistant schemas, endpoint coverage, shared device identity, and display/volume templates. They exercise YAML migrations/round trips, Home Assistant forms, footer/grid command routing and replay rejection, matching blueprint/integration payloads, bounded artwork downloads and race handling, and independent synchronization jobs:

```sh
# With the project environment synchronized:
uv run ruff check && uv run mypy          # defects and types; settings in pyproject.toml
PYTHONPATH=. uv run pytest tests -q       # CI runs the same tests: tools/ci_python_tests.sh
PYTHONPATH=. uv run python tools/acceptance_check.py --help
python tools/sync_custom_component.py --check
# With ESP-IDF active, after building:
python tools/check_ota_stack.py
```

The OTA stack guard requires the firmware download routine to remain a distinct
non-inlined frame; this keeps the static budget check valid in optimized builds.

The release workflow builds firmware before running native tests so the managed cJSON source is available. The Python tests were validated with Home Assistant 2026.9.2 and 2026.12.3. `custom_components/walldisplay_sync` is the canonical integration source; run `python tools/sync_custom_component.py` after changes to refresh `config/custom_components/walldisplay_sync`. See the [firmware structure notes](docs/plans/firmware-structure.md), the [setup portal hardening notes](docs/plans/setup-portal-hardening.md), the [security/reliability implementation plan](docs/plans/security-reliability.md), [configurable-pages implementation plan](docs/plans/configurable-pages.md), and [About page implementation plan](docs/plans/about-page.md) for scope and fixed release selections.

Follow [AGENTS.md](AGENTS.md) and [the maintenance workflow](skills/project-maintenance/SKILL.md): keep this README current, select one aligned firmware/blueprint release (and MQTT contract, when needed) from the feature base and retain it through all follow-up commits, validate affected artifacts, and commit verified closed implementation steps with short descriptive messages.

Licensed under [MIT](LICENSE). Weather condition icons derive from [NSPanel-Easy](https://github.com/edwardtfn/NSPanel-Easy/tree/main/hmi/dev/pics/weather/dark) (MIT). Weather measurements, page tabs, media controls, and library item kinds use Font Awesome Free symbols (icons CC BY 4.0, font SIL OFL 1.1); the bundled Noto Sans font uses the SIL Open Font License 1.1.
