# Button and chip symbols

Status: implemented for release 1.4.0 (contract 14). Verified 2026-12-24 on the panel (buttons page, footer and header chips) against `src/ui_symbols.c`.

Buttons on the buttons page and footer buttons can show one of these symbols, alone or with their text, and header chips show one before their value. Pick them by label in the integration's forms or the blueprint, or send the name in MQTT: the `icon` field of `set/grid/N`, the `set/buttonN/icon` topic, or the `set/chipN/icon` topic (see the [MQTT contract](mqtt-contract.md)). An empty or unknown name shows no symbol, so a newer synchronization path can offer names an older panel does not know yet.

The canonical list is the table in [`src/ui_symbols.c`](../../src/ui_symbols.c); [`tools/generate_ui_fonts.sh`](../../tools/generate_ui_fonts.sh) builds the symbol fonts from its code points, and the tests check that the integration, the blueprint and this page offer exactly the same names. The glyphs come from the Font Awesome 5 Free font bundled with LVGL; the fan uses its wind symbol, because that font version has no fan.

| Name | Label | Font Awesome glyph |
| --- | --- | --- |
| `light` | Light | `lightbulb` (U+F0EB) |
| `power` | Power | `power-off` (U+F011) |
| `socket` | Socket | `plug` (U+F1E6) |
| `fan` | Fan | `wind` (U+F72E) |
| `heating` | Heating | `fire` (U+F06D) |
| `cooling` | Cooling | `snowflake` (U+F2DC) |
| `thermometer` | Thermometer | `thermometer-half` (U+F2C9) |
| `water` | Water | `tint` (U+F043) |
| `shower` | Shower | `shower` (U+F2CC) |
| `bath` | Bath | `bath` (U+F2CD) |
| `up` | Up / open | `arrow-up` (U+F062) |
| `down` | Down / close | `arrow-down` (U+F063) |
| `stop` | Stop | `stop` (U+F04D) |
| `lock` | Lock | `lock` (U+F023) |
| `unlock` | Unlock | `lock-open` (U+F3C1) |
| `door` | Door | `door-open` (U+F52B) |
| `garage` | Garage | `warehouse` (U+F494) |
| `home` | Home | `home` (U+F015) |
| `leave` | Leave home | `sign-out-alt` (U+F2F5) |
| `alarm` | Alarm | `shield-alt` (U+F3ED) |
| `bell` | Doorbell | `bell` (U+F0F3) |
| `camera` | Camera | `video` (U+F03D) |
| `tv` | TV | `tv` (U+F26C) |
| `music` | Music | `music` (U+F001) |
| `speaker` | Speaker | `volume-up` (U+F028) |
| `play` | Play | `play` (U+F04B) |
| `pause` | Pause | `pause` (U+F04C) |
| `movie` | Movie | `film` (U+F008) |
| `game` | Game | `gamepad` (U+F11B) |
| `scene` | Scene | `magic` (U+F0D0) |
| `day` | Day | `sun` (U+F185) |
| `night` | Night | `moon` (U+F186) |
| `bed` | Bed | `bed` (U+F236) |
| `sofa` | Sofa | `couch` (U+F4B8) |
| `kitchen` | Kitchen | `utensils` (U+F2E7) |
| `coffee` | Coffee | `coffee` (U+F0F4) |
| `laundry` | Laundry | `tshirt` (U+F553) |
| `cleaning` | Cleaning | `broom` (U+F51A) |
| `vacuum` | Robot vacuum | `robot` (U+F544) |
| `plant` | Plant | `seedling` (U+F4D8) |
| `garden` | Garden | `tree` (U+F1BB) |
| `car` | Car | `car` (U+F1B9) |
| `charging` | Charging | `charging-station` (U+F5E7) |
| `energy` | Energy | `bolt` (U+F0E7) |
| `wifi` | Wi-Fi | `wifi` (U+F1EB) |
| `clock` | Clock | `clock` (U+F017) |
| `star` | Star | `star` (U+F005) |
| `heart` | Heart | `heart` (U+F004) |
| `baby` | Baby | `baby` (U+F77C) |
| `pet` | Pet | `dog` (U+F6D3) |
| `gauge` | Gauge / pressure | `tachometer-alt` (U+F3FD) |
| `battery` | Battery | `battery-full` (U+F240) |
| `rain` | Rain | `cloud-rain` (U+F73D) |
| `air` | Air quality | `smog` (U+F75F) |
| `weight` | Weight | `weight` (U+F496) |

## Header chip symbols from the sensor type

A chip's symbol setting (`chipN_icon` in both synchronization paths) defaults to `auto`, shown as **From sensor type**: the chip takes the symbol for its sensor's `device_class` from this table. A device class that is not listed, or a sensor without one, shows no symbol. Choose `none` for no symbol, or any name above to override the sensor type. In pasted integration YAML an empty value means `none`, and a missing key means `auto`. The canonical mapping is `DEVICE_CLASS_SYMBOLS` in [`symbols.py`](../../custom_components/walldisplay_sync/symbols.py); the blueprint carries the same table, and the tests check that both match this page.

| Sensor device class | Symbol |
| --- | --- |
| `temperature` | `thermometer` |
| `humidity` | `water` |
| `moisture` | `water` |
| `water` | `water` |
| `volume_flow_rate` | `water` |
| `power` | `energy` |
| `apparent_power` | `energy` |
| `reactive_power` | `energy` |
| `power_factor` | `energy` |
| `energy` | `energy` |
| `energy_storage` | `energy` |
| `voltage` | `energy` |
| `current` | `energy` |
| `frequency` | `energy` |
| `battery` | `battery` |
| `pressure` | `gauge` |
| `atmospheric_pressure` | `gauge` |
| `speed` | `gauge` |
| `illuminance` | `day` |
| `irradiance` | `day` |
| `aqi` | `air` |
| `carbon_dioxide` | `air` |
| `carbon_monoxide` | `air` |
| `nitrogen_dioxide` | `air` |
| `nitrogen_monoxide` | `air` |
| `nitrous_oxide` | `air` |
| `ozone` | `air` |
| `pm1` | `air` |
| `pm10` | `air` |
| `pm25` | `air` |
| `sulphur_dioxide` | `air` |
| `volatile_organic_compounds` | `air` |
| `volatile_organic_compounds_parts` | `air` |
| `precipitation` | `rain` |
| `precipitation_intensity` | `rain` |
| `wind_speed` | `fan` |
| `gas` | `heating` |
| `weight` | `weight` |
| `signal_strength` | `wifi` |
| `data_rate` | `wifi` |
| `duration` | `clock` |
| `sound_pressure` | `speaker` |
