# Pages, buttons, and display settings

What you can configure in Home Assistant, with the integration or the blueprint. Both
offer the same settings unless this page says otherwise. The setting names in
`code` are the ones used in YAML.

## Forms or YAML

- **Integration:** choose **Set up with forms** or **Paste a YAML configuration** when you
  add it. Later, **Configure** opens a menu with one form per topic. **Save** stores a
  form at once and returns to the menu. **YAML configuration** in the same menu holds
  all settings: copy it as a backup or paste a replacement. Settings missing from the
  pasted text return to their defaults. The panel topic of an existing entry
  cannot change; add a new entry for another panel.
  Example: [panel_integration.yaml](../../config/examples/panel_integration.yaml). It belongs in
  this editor, not in `configuration.yaml`.
- **Blueprint:** use the automation editor, or edit the automation's YAML.
  Example: [panel_blueprint.yaml](../../config/examples/panel_blueprint.yaml).

The Home Assistant settings win: values that you change on the panel's MQTT
device, such as a label, last only until the next synchronization.

## Pages and tabs

- `page1` to `page5` set the order of the pages: `weather`, `media`, `buttons`, `about`, or
  `none`. Each page can appear once. The About page is always reachable as the last
  one, even if you do not list it.
- `default_page` is the page after a start and after the display dims. It must be one of
  the pages above.
- `tab_titles: true` shows titles under the tab icons. `weather_title`, `media_title`,
  `buttons_title`, and `about_title` change them; about seven characters fit.
- With a single page the tabs disappear and the page uses the full width.

A panel with buttons only:

```yaml
panel_topic: panel/living-room
panel_name: Living room
page1: buttons
page2: none
page3: none
page4: none
page5: none
default_page: buttons
grid1_label: Lights
grid1_icon: light
grid1_state_entity: light.living_room
grid2_label: Movie night
grid2_icon: movie
```

## Top bar

The top bar shows the time and date, up to four sensor values ("chips"), and two
status icons.

**Chips:** `chipN_sensor` picks a sensor. `chipN_icon` picks its
[symbol](../reference/button-symbols.md); `auto` takes it from the type of the sensor.
Four optional limits colour the value:

| Setting | Effect |
| --- | --- |
| `chipN_alert_above`, `chipN_alert_below` | Alert colour above or below this value. |
| `chipN_warn_above`, `chipN_warn_below` | Warning colour above or below this value. |

For a room temperature, for example, warn below 19 and above 24, and alert below 16
and above 28. A chip without limits keeps the normal colour.

**Status icons:** the first shows Wi-Fi and its signal strength. The home symbol shows
the MQTT connection and then Home Assistant. Green means healthy, amber connecting,
red failed. While something is wrong, a message such as **Linking MQTT** or **HA offline**
replaces the date.

## Weather page

Choose a weather entity. Optional sensors for temperature, humidity, pressure, wind,
rain, and solar irradiance replace the values of the weather service.

The graph shows the last 24 hours of temperature and, if the weather service offers an
hourly forecast, the next 12. Blue bars show rain, a violet line air pressure. The past
values come from Home Assistant's long-term statistics, so they need a sensor with
`state_class: measurement` (a rain counter can also be a total). Without statistics
that part of the graph is missing.

## Media page

Choose a media player. `media_power_switch` adds a power button that toggles a switch,
for example that of the amplifier.

- **Favourites** opens the favourites of the player, for example those of a Lyrion Music
  Server. Set them up in the player.
- **Library** opens its media folders. In long alphabetical folders, tap a letter at the
  right edge to jump to it.

Home Assistant limits how many entries of a folder it returns, depending on the player.
Covers must be reachable from the panel. The blueprint passes on the address of the
cover unchanged, so the cover must be a baseline JPEG; the integration converts it.

## Buttons

The buttons page has six buttons (`grid1` to `grid6`). The footer has five, called
`footer1` to `footer5` in the integration and `button1` to `button5` in the blueprint. A
footer without buttons is hidden.

| Setting | Effect |
| --- | --- |
| `gridN_label`, `footerN_label` | The text. |
| `gridN_icon`, `footerN_icon` | A [symbol](../reference/button-symbols.md), with or without text. |
| `gridN_state_entity`, `footerN_state_entity` | A light, switch, input boolean, or fan. Pressing the button toggles it, and the button shows its state. |

A button without a state entity runs an action:

- **Blueprint:** choose the action next to the button. A long action holds up the clock
  and the other buttons; put it in a script and start that with `script.turn_on`.
- **Integration:** the button sends a `pressed` event through its **Buttons Page N** or
  **Footer Button N** entity. Create an automation that reacts to it.

## Clock and screen

| Setting | Effect |
| --- | --- |
| `time_format` | `24h` or `12h`. |
| `dim_after` | Seconds without a touch before the display dims; 0 never dims. |
| `screen_off_after` | Seconds after dimming before the screen turns off; 0 keeps it dimmed. |
| `dim_brightness` | Brightness while dimmed, in percent. |

A tap on a dark screen only wakes it. To wake the screen by a motion sensor, choose
**Wake-up triggers** in the blueprint, or press the **Wake Panel** button from an
automation with the integration.

## Firmware updates (integration only)

`update_api_url` is the release address that the integration checks; empty turns the
check off. **Offer pull request previews** (`update_previews`) also offers signed test
builds and is off by default.

## Name and topic

`panel_name` is the name shown on the panel. The panel derives its hostname from it: lower
case, with hyphens, up to 32 characters. Give every panel its own MQTT topic. When you
change the topic with the **Panel MQTT Topic** entity, the panel restarts; then enter
the new topic in the blueprint, or add a new integration entry.
