"""Shared configuration schema and migrations for forms, YAML and runtime."""
from __future__ import annotations

import re

import voluptuous as vol
from homeassistant.data_entry_flow import section
from homeassistant.helpers import selector

from .pages import DEFAULT_PAGE_SLOTS, GRID_COUNT, MAX_PAGE_SLOTS, PAGE_LABELS, PAGE_NAMES, layout_payload
from .symbols import AUTO_SYMBOL, NO_SYMBOL, chip_symbol_options, symbol_options, valid_chip_symbol, valid_symbol

from .const import (
    CHIP_COUNT,
    CONF_CHIP_ALERT_COLOR,
    CONF_CHIP_NEUTRAL_COLOR,
    CONF_CHIP_OK_COLOR,
    CONF_CHIP_WARN_COLOR,
    CONF_DIM_AFTER,
    CONF_DIM_BRIGHTNESS,
    CONF_MEDIA_ENTITY,
    CONF_MEDIA_POWER_SWITCH,
    CONF_PANEL_NAME,
    CONF_PANEL_HOSTNAME,
    CONF_PANEL_TOPIC,
    CONF_SCREEN_OFF_AFTER,
    CONF_TIME_FORMAT,
    CONF_UPDATE_API_URL,
    CONF_UPDATE_PREVIEWS,
    DEFAULT_UPDATE_API_URL,
    CONF_WEATHER_ENTITY,
    CONF_TEMPERATURE_ENTITY,
    CONF_HUMIDITY_ENTITY,
    CONF_PRESSURE_ENTITY,
    CONF_WIND_SPEED_ENTITY,
    CONF_RAINFALL_ENTITY,
    CONF_IRRADIANCE_ENTITY,
    FOOTER_BUTTON_COUNT,
    RETIRED_FAVORITE_COUNT,
    chip_icon_key,
    chip_sensor_key,
    CHIP_THRESHOLD_KEYS,
    retired_favorite_keys,
    footer_icon_key,
    footer_label_key,
    footer_state_key,
)



def _panel_hostname(value: object) -> str:
    """Validate the panel name as the ESP32's single-label hostname."""
    hostname = str(value).strip().lower()
    if not hostname or len(hostname) > 32 or not hostname.isascii():
        raise vol.Invalid("Panel hostname must be 1-32 ASCII characters")
    if hostname[0] == "-" or hostname[-1] == "-":
        raise vol.Invalid("Panel hostname cannot start or end with a hyphen")
    if any(char not in "abcdefghijklmnopqrstuvwxyz0123456789-" for char in hostname):
        raise vol.Invalid("Panel hostname may contain only letters, numbers, and hyphens")
    return hostname


def _hostname_from_display_name(value: object) -> str:
    """Generate the station hostname while preserving the human label."""
    text = str(value).strip().lower()
    if not text or len(text.encode("utf-8")) > 64 or any(ord(char) < 0x20 or ord(char) == 0x7f for char in text):
        raise vol.Invalid("Display name must be 1-64 printable UTF-8 bytes")
    candidate = "".join(char if char.isascii() and char.isalnum() else "-" for char in text)
    while "--" in candidate:
        candidate = candidate.replace("--", "-")
    candidate = candidate[:32].strip("-")
    if not candidate:
        raise vol.Invalid("Display name must contain at least one letter or number")
    return candidate


def _hostname_from_topic(value: object) -> str:
    """Create a safe migration fallback for older human-readable names."""
    topic = str(value).strip().rstrip("/")
    candidate = topic.rsplit("/", 1)[-1].lower()
    candidate = "".join(char if char.isascii() and (char.isalnum() or char == "-") else "-" for char in candidate)
    candidate = candidate[:32].strip("-")
    return candidate or "walldisplay"


def _update_api_url(value):
    value = str(value).strip()
    if value and (not value.startswith("https://") or len(value) > 512):
        raise vol.Invalid("Update API URL must be an HTTPS URL of at most 512 characters")
    return value


def _screenshot_token(value: object) -> str:
    token = str(value)
    if token and (not 32 <= len(token) <= 64 or not token.isascii() or not token.isalnum()):
        raise vol.Invalid("Screenshot token must contain 32-64 ASCII letters or digits")
    return token


_THRESHOLD_SELECTOR = selector.NumberSelector(
    selector.NumberSelectorConfig(mode=selector.NumberSelectorMode.BOX, step="any"))


def _threshold(value):
    """A chip limit: a number, or empty (None or "") when the limit is off."""
    if value is None or value == "": return ""
    if isinstance(value, bool): raise vol.Invalid("Chip thresholds must be numbers")
    return vol.Coerce(float)(value)


def _form_schema(fields):
    """Optional entity selectors must omit empty defaults to remain valid in HA."""
    return vol.Schema({
        vol.Optional(key.schema) if isinstance(validator, selector.EntitySelector) and
        key.default is not vol.UNDEFINED and key.default() == "" else key: validator
        for key, validator in fields.items()
    })


def _flatten(user_input):
    """Form sections nest their fields; configuration keys stay flat."""
    flat = {}
    for key, value in (user_input or {}).items():
        if isinstance(value, dict):
            flat.update(value)
        else:
            flat[key] = value
    return flat


def _sectioned(schema, groups):
    """Group a flat form schema into collapsible sections.

    groups lists (section key, field keys, collapsed); fields that no group
    names stay at the top of the form, before the sections.
    """
    fields = dict(schema.schema)
    by_name = {key.schema: key for key in fields}
    grouped = {name for _, names, _ in groups for name in names}
    result = {key: validator for key, validator in fields.items() if key.schema not in grouped}
    for section_key, names, collapsed in groups:
        inner = {by_name[name]: fields[by_name[name]] for name in names if name in by_name}
        if inner:
            result[vol.Required(section_key)] = section(vol.Schema(inner), {"collapsed": collapsed})
    return vol.Schema(result)


def _merge_form(data, user_input, schema):
    user_input = _flatten(user_input)
    for key, validator in schema.schema.items():
        if (isinstance(validator, selector.EntitySelector) or validator is _THRESHOLD_SELECTOR) and key.schema not in user_input:
            data[key.schema] = ""
    data.update(user_input)


def _basic_schema(defaults: dict[str, object]) -> vol.Schema:
    return _form_schema({
        vol.Required(CONF_PANEL_TOPIC, default=defaults.get(CONF_PANEL_TOPIC, "")): str,
        vol.Optional(CONF_PANEL_NAME, default=defaults.get(CONF_PANEL_NAME, "WallDisplay")): str,
        vol.Optional(CONF_MEDIA_ENTITY, default=defaults.get(CONF_MEDIA_ENTITY, "")): selector.EntitySelector(
            selector.EntitySelectorConfig(domain="media_player")
        ),
        vol.Optional(CONF_MEDIA_POWER_SWITCH, default=defaults.get(CONF_MEDIA_POWER_SWITCH, "")): selector.EntitySelector(
            selector.EntitySelectorConfig(domain="switch")
        ),
    })


def _updates_schema(defaults: dict[str, object]) -> vol.Schema:
    return _form_schema({
        vol.Optional(CONF_UPDATE_API_URL, default=defaults.get(CONF_UPDATE_API_URL, DEFAULT_UPDATE_API_URL)): vol.All(str, _update_api_url),
        vol.Optional(CONF_UPDATE_PREVIEWS, default=defaults.get(CONF_UPDATE_PREVIEWS, False)): bool,
    })


def _updates_form_schema(defaults: dict[str, object]) -> vol.Schema:
    """Return the UI schema without a custom validator.

    Home Assistant serializes config-flow schemas to send them to the
    frontend. Arbitrary callables inside ``vol.All`` cannot be serialized, so
    validate the submitted value in the flow and keep the frontend schema to a
    standard string field.
    """
    return _form_schema({
        vol.Optional(CONF_UPDATE_API_URL, default=defaults.get(CONF_UPDATE_API_URL, DEFAULT_UPDATE_API_URL)): str,
        vol.Optional(CONF_UPDATE_PREVIEWS, default=defaults.get(CONF_UPDATE_PREVIEWS, False)): bool,
    })


def _screenshots_schema(defaults: dict[str, object]) -> vol.Schema:
    return _form_schema({
        vol.Optional("screenshots_enabled", default=defaults.get("screenshots_enabled", False)): bool,
        vol.Optional("screenshot_token", default=defaults.get("screenshot_token", "")): selector.TextSelector(
            selector.TextSelectorConfig(type=selector.TextSelectorType.PASSWORD)
        ),
        vol.Optional("screenshot_preview_only", default=defaults.get("screenshot_preview_only", False)): bool,
    })


def _weather_schema(defaults: dict[str, object]) -> vol.Schema:
    return _form_schema({
        vol.Optional(CONF_WEATHER_ENTITY, default=defaults.get(CONF_WEATHER_ENTITY, "")): selector.EntitySelector(
            selector.EntitySelectorConfig(domain="weather")
        ),
        vol.Optional(CONF_TEMPERATURE_ENTITY, default=defaults.get(CONF_TEMPERATURE_ENTITY, "")): selector.EntitySelector(selector.EntitySelectorConfig(domain="sensor")),
        vol.Optional(CONF_HUMIDITY_ENTITY, default=defaults.get(CONF_HUMIDITY_ENTITY, "")): selector.EntitySelector(selector.EntitySelectorConfig(domain="sensor")),
        vol.Optional(CONF_PRESSURE_ENTITY, default=defaults.get(CONF_PRESSURE_ENTITY, "")): selector.EntitySelector(selector.EntitySelectorConfig(domain="sensor")),
        vol.Optional(CONF_WIND_SPEED_ENTITY, default=defaults.get(CONF_WIND_SPEED_ENTITY, "")): selector.EntitySelector(selector.EntitySelectorConfig(domain="sensor")),
        vol.Optional(CONF_RAINFALL_ENTITY, default=defaults.get(CONF_RAINFALL_ENTITY, "")): selector.EntitySelector(selector.EntitySelectorConfig(domain="sensor")),
        vol.Optional(CONF_IRRADIANCE_ENTITY, default=defaults.get(CONF_IRRADIANCE_ENTITY, "")): selector.EntitySelector(selector.EntitySelectorConfig(domain="sensor")),
    })


def _weather_form_schema(defaults):
    return _sectioned(_weather_schema(defaults), [("sensors", [
        CONF_TEMPERATURE_ENTITY, CONF_HUMIDITY_ENTITY, CONF_PRESSURE_ENTITY, CONF_WIND_SPEED_ENTITY,
        CONF_RAINFALL_ENTITY, CONF_IRRADIANCE_ENTITY], False)])


def _display_schema(defaults: dict[str, object]) -> vol.Schema:
    """Clock format and the screen saver."""
    return _form_schema({
        vol.Optional(CONF_TIME_FORMAT, default=defaults.get(CONF_TIME_FORMAT, "24h")): selector.SelectSelector(
            selector.SelectSelectorConfig(options=[selector.SelectOptionDict(value="24h", label="24-hour (13:45)"),
                                                   selector.SelectOptionDict(value="12h", label="12-hour (1:45 PM)")])
        ),
        vol.Optional(CONF_DIM_AFTER, default=defaults.get(CONF_DIM_AFTER, 300)): vol.All(vol.Coerce(int), vol.Range(min=0, max=86400)),
        vol.Optional(CONF_SCREEN_OFF_AFTER, default=defaults.get(CONF_SCREEN_OFF_AFTER, 600)): vol.All(vol.Coerce(int), vol.Range(min=0, max=86400)),
        vol.Optional(CONF_DIM_BRIGHTNESS, default=defaults.get(CONF_DIM_BRIGHTNESS, 20)): vol.All(vol.Coerce(int), vol.Range(min=0, max=100)),
    })


def _display_form_schema(defaults):
    """The form shows the timers as sliders and boxes with units."""
    seconds = selector.NumberSelector(selector.NumberSelectorConfig(
        min=0, max=86400, step=1, mode=selector.NumberSelectorMode.BOX, unit_of_measurement="s"))
    return _form_schema({
        **{key: value for key, value in _display_schema(defaults).schema.items() if key.schema == CONF_TIME_FORMAT},
        vol.Optional(CONF_DIM_AFTER, default=defaults.get(CONF_DIM_AFTER, 300)): seconds,
        vol.Optional(CONF_SCREEN_OFF_AFTER, default=defaults.get(CONF_SCREEN_OFF_AFTER, 600)): seconds,
        vol.Optional(CONF_DIM_BRIGHTNESS, default=defaults.get(CONF_DIM_BRIGHTNESS, 20)): selector.NumberSelector(
            selector.NumberSelectorConfig(min=0, max=100, step=1, mode=selector.NumberSelectorMode.SLIDER, unit_of_measurement="%")),
    })


def _symbol_selector():
    return selector.SelectSelector(selector.SelectSelectorConfig(
        options=symbol_options(), mode=selector.SelectSelectorMode.DROPDOWN))


def _count_schema(key: str, maximum: int, count: int) -> vol.Schema:
    return _form_schema({
        vol.Required(key, default=str(count)): selector.SelectSelector(
            selector.SelectSelectorConfig(options=[str(value) for value in range(maximum + 1)])
        )
    })


def _chip_schema(defaults: dict[str, object], count: int) -> vol.Schema:
    fields: dict[vol.Marker, object] = {
        vol.Optional(CONF_CHIP_OK_COLOR, default=defaults.get(CONF_CHIP_OK_COLOR, "ok")): str,
        vol.Optional(CONF_CHIP_WARN_COLOR, default=defaults.get(CONF_CHIP_WARN_COLOR, "warn")): str,
        vol.Optional(CONF_CHIP_ALERT_COLOR, default=defaults.get(CONF_CHIP_ALERT_COLOR, "alert")): str,
        vol.Optional(CONF_CHIP_NEUTRAL_COLOR, default=defaults.get(CONF_CHIP_NEUTRAL_COLOR, "neutral")): str,
    }
    for slot in range(1, count + 1):
        fields[vol.Optional(chip_sensor_key(slot), default=defaults.get(chip_sensor_key(slot), ""))] = selector.EntitySelector(
            selector.EntitySelectorConfig(domain="sensor")
        )
        fields[vol.Optional(chip_icon_key(slot), default=defaults.get(chip_icon_key(slot), AUTO_SYMBOL) or NO_SYMBOL)] = (
            selector.SelectSelector(selector.SelectSelectorConfig(
                options=chip_symbol_options(), mode=selector.SelectSelectorMode.DROPDOWN)))
        for key in CHIP_THRESHOLD_KEYS:
            # A blank box disables the limit, so there is no default to fall back to.
            current = defaults.get(key(slot), "")
            marker = vol.Optional(key(slot), description={"suggested_value": current}) if current != "" else vol.Optional(key(slot))
            fields[marker] = _THRESHOLD_SELECTOR
    return _form_schema(fields)


def _chip_form_schema(defaults, count):
    return _sectioned(_chip_schema(defaults, count), [
        *((f"chip_{slot}", [chip_sensor_key(slot), chip_icon_key(slot), *(key(slot) for key in CHIP_THRESHOLD_KEYS)], False)
          for slot in range(1, count + 1)),
        ("colours", [CONF_CHIP_OK_COLOR, CONF_CHIP_WARN_COLOR, CONF_CHIP_ALERT_COLOR, CONF_CHIP_NEUTRAL_COLOR], True)])


def _footer_schema(defaults: dict[str, object], count: int) -> vol.Schema:
    fields: dict[vol.Marker, object] = {}
    for slot in range(1, count + 1):
        fields[vol.Optional(footer_label_key(slot), default=defaults.get(footer_label_key(slot), ""))] = str
        fields[vol.Optional(footer_icon_key(slot), default=defaults.get(footer_icon_key(slot), NO_SYMBOL) or NO_SYMBOL)] = _symbol_selector()
        fields[vol.Optional(footer_state_key(slot), default=defaults.get(footer_state_key(slot), ""))] = selector.EntitySelector(
            selector.EntitySelectorConfig()
        )
    return _form_schema(fields)


def _footer_form_schema(defaults, count):
    return _sectioned(_footer_schema(defaults, count), [
        (f"button_{slot}", [footer_label_key(slot), footer_icon_key(slot), footer_state_key(slot)], False)
        for slot in range(1, count + 1)])


def _footer_configured(defaults, slot):
    return bool(defaults.get(footer_label_key(slot)) or defaults.get(footer_icon_key(slot), NO_SYMBOL) not in ("", NO_SYMBOL))


def _configured_count(defaults: dict[str, object], maximum: int, key) -> int:
    return max((slot for slot in range(1, maximum + 1) if defaults.get(key(slot))), default=0)


def _clear_unselected(data: dict[str, object], maximum: int, count: int, keys: tuple) -> None:
    for slot in range(count + 1, maximum + 1):
        for key in keys:
            data[key(slot)] = ""


def _pages_schema(defaults):
    fields = {}
    for slot, initial in enumerate(DEFAULT_PAGE_SLOTS, 1):
        key = f"page{slot}"
        fields[vol.Optional(key, default=defaults.get(key, initial))] = selector.SelectSelector(
            selector.SelectSelectorConfig(options=[{"value": page, "label": PAGE_LABELS[page]} for page in (*PAGE_NAMES, "none")]))
    fields[vol.Optional("default_page", default=defaults.get("default_page", "weather"))] = selector.SelectSelector(
        selector.SelectSelectorConfig(options=[{"value": page, "label": PAGE_LABELS[page]} for page in PAGE_NAMES]))
    for page in PAGE_NAMES:
        fields[vol.Optional(f"{page}_title", default=defaults.get(f"{page}_title", page.title()))] = str
    fields[vol.Optional("tab_titles", default=defaults.get("tab_titles", False))] = selector.BooleanSelector()
    return _form_schema(fields)


def _pages_form_schema(defaults):
    return _sectioned(_pages_schema(defaults), [
        ("order", [*(f"page{slot}" for slot in range(1, MAX_PAGE_SLOTS + 1)), "default_page"], False),
        ("tabs", ["tab_titles", *(f"{page}_title" for page in PAGE_NAMES)], True)])


def _grid_schema(defaults):
    fields = {}
    for slot in range(1, GRID_COUNT + 1):
        key = f"grid{slot}"
        fields[vol.Optional(f"{key}_label", default=defaults.get(f"{key}_label", ""))] = str
        fields[vol.Optional(f"{key}_icon", default=defaults.get(f"{key}_icon", NO_SYMBOL) or NO_SYMBOL)] = _symbol_selector()
        fields[vol.Optional(f"{key}_state_entity", default=defaults.get(f"{key}_state_entity", ""))] = selector.EntitySelector(
            selector.EntitySelectorConfig(domain=["light", "switch", "input_boolean", "fan"]))
    return _form_schema(fields)


def _grid_form_schema(defaults):
    """One section per control, in panel order; unused controls start collapsed."""
    def used(slot):
        return bool(defaults.get(f"grid{slot}_label") or defaults.get(f"grid{slot}_icon", NO_SYMBOL) not in ("", NO_SYMBOL)
                    or defaults.get(f"grid{slot}_state_entity"))
    return _sectioned(_grid_schema(defaults), [
        (f"button_{slot}", [f"grid{slot}_label", f"grid{slot}_icon", f"grid{slot}_state_entity"], slot > 1 and not used(slot))
        for slot in range(1, GRID_COUNT + 1)])


def _symbol(value):
    """YAML may leave a symbol empty; store "none" for no symbol."""
    try:
        return valid_symbol(value)
    except ValueError as err:
        raise vol.Invalid(str(err)) from err


def _chip_symbol(value):
    """Chips follow the sensor type unless a symbol, or none, is chosen."""
    try:
        return valid_chip_symbol(value)
    except ValueError as err:
        raise vol.Invalid(str(err)) from err


def _complete_config(value):
    if not isinstance(value, dict):
        raise vol.Invalid("Configuration must be a mapping")
    # `panel_hostname` is derived from the human display name, but accept it
    # in persisted/configuration payloads so older entries and YAML round trips
    # remain loadable. It is normalized below and never trusted as input.
    schema = vol.Schema({vol.Optional("schema_version", default=2): vol.In([2]),
                         vol.Optional(CONF_PANEL_HOSTNAME, default=""): str})
    # Older entries and YAML exports may still carry panel favourites.
    retired = {key for slot in range(1, RETIRED_FAVORITE_COUNT + 1) for key in retired_favorite_keys(slot)}
    value = {key: item for key, item in value.items() if key not in retired}
    for part in (_basic_schema({}), _updates_schema({}), _display_schema({}), _weather_schema({}), _screenshots_schema({}),
                 _chip_schema({}, CHIP_COUNT), _footer_schema({}, FOOTER_BUTTON_COUNT),
                 _pages_schema({}), _grid_schema({})):
        schema = schema.extend({key: vol.Any("", validator) if isinstance(validator, selector.EntitySelector)
                                else _threshold if validator is _THRESHOLD_SELECTOR
                                else _chip_symbol if re.fullmatch(r"chip\d+_icon", key.schema)
                                else _symbol if key.schema.endswith("_icon") else validator
                                for key, validator in part.schema.items()})
    data = schema(value)
    for key, validator in schema.schema.items():
        if (isinstance(validator, vol.Any) or validator is _threshold) and key.schema not in data:
            data[key.schema] = ""
    topic = data[CONF_PANEL_TOPIC].rstrip("/")
    if not topic or len(topic) > 128 or any(c not in "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/_-" for c in topic):
        raise vol.Invalid("Invalid panel topic")
    data[CONF_PANEL_TOPIC] = topic
    data[CONF_PANEL_NAME] = str(data.get(CONF_PANEL_NAME, "WallDisplay")).strip()
    if not data[CONF_PANEL_NAME] or len(data[CONF_PANEL_NAME].encode("utf-8")) > 64:
        raise vol.Invalid("Display name must be 1-64 UTF-8 bytes")
    data[CONF_PANEL_HOSTNAME] = _hostname_from_display_name(data[CONF_PANEL_NAME])
    data["screenshot_token"] = _screenshot_token(data.get("screenshot_token", ""))
    layout_payload(data)
    for slot in range(1, GRID_COUNT + 1):
        if len(data[f"grid{slot}_label"].encode("utf-8")) > 96:
            raise vol.Invalid("Button labels must be at most 96 UTF-8 bytes")
    return data


def migrate_configuration(value):
    """Explicit v1 → v2 migration; future schemas fail instead of being guessed."""
    data = dict(value)
    version = data.get("schema_version", 1)
    if version == 1:
        data["schema_version"] = 2
    elif version != 2:
        raise vol.Invalid("Unsupported configuration schema version")
    if data.get(CONF_PANEL_NAME):
        try:
            data[CONF_PANEL_HOSTNAME] = _hostname_from_display_name(data[CONF_PANEL_NAME])
        except vol.Invalid:
            # Versions before hostname semantics allowed labels such as
            # "Living room". Keep those entries loadable while steering the
            # saved value to the panel topic's stable hostname.
            data[CONF_PANEL_NAME] = _hostname_from_topic(data.get(CONF_PANEL_TOPIC, ""))
            data[CONF_PANEL_HOSTNAME] = _hostname_from_display_name(data[CONF_PANEL_NAME])
    return _complete_config(data)
