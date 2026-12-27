from __future__ import annotations

import voluptuous as vol
from homeassistant import config_entries
from homeassistant.core import callback
from homeassistant.helpers import selector

from .pages import GRID_COUNT, layout_payload

from .const import (
    CHIP_COUNT,
    CONF_PANEL_NAME,
    CONF_PANEL_TOPIC,
    CONF_UPDATE_API_URL,
    CONF_UPDATE_PREVIEWS,
    DOMAIN,
    FOOTER_BUTTON_COUNT,
    chip_sensor_key,
    CHIP_THRESHOLD_KEYS,
    footer_icon_key,
    footer_label_key,
    footer_state_key,
)

from .device import async_find_panel_device
from .runtime import panel_device_identifiers
from .setup_code import async_load_setup_code
from .configuration import (
    _basic_schema, _display_schema, _display_form_schema, _count_schema, _chip_schema, _chip_form_schema,
    _footer_schema, _footer_form_schema, _footer_configured, _configured_count, _clear_unselected,
    _pages_form_schema, _grid_schema, _grid_form_schema, _flatten,
    _weather_schema, _weather_form_schema, _screenshots_schema,
    _updates_form_schema, _update_api_url, _screenshot_token, _complete_config, _merge_form, migrate_configuration,
    _hostname_from_display_name,
)

# Menu order follows the panel from top to bottom, then the maintenance steps.
MENU_OPTIONS = ["basic", "pages", "weather", "display", "chips", "footer", "grid",
                "screenshots", "updates", "yaml"]
# A new entry exists only once setup is finished; Configure saves each part.
SETUP_MENU_OPTIONS = [*MENU_OPTIONS, "finish"]


# Only a panel that has connected has sent its setup code.
OPTIONS_MENU_OPTIONS = [*MENU_OPTIONS[:-1], "setup_code", MENU_OPTIONS[-1]]


class WallDisplayFlowSteps:
    async def async_step_configure(self, user_input=None):
        return self.async_show_menu(step_id="configure", menu_options=SETUP_MENU_OPTIONS)

    async def async_save_part(self):
        """Take over a submitted part and return to the menu."""
        return await self.async_step_configure()

    async def async_step_pages(self, user_input=None):
        errors = {}
        if user_input is not None:
            user_input = _flatten(user_input)
            try:
                layout_payload({**self._data, **user_input})
            except ValueError:
                errors["base"] = "invalid_pages"
            else:
                self._data.update(user_input)
                return await self.async_save_part()
        return self.async_show_form(step_id="pages", data_schema=_pages_form_schema({**self._data, **(user_input or {})}),
                                    errors=errors)

    async def async_step_grid(self, user_input=None):
        errors = {}
        if user_input is not None:
            user_input = _flatten(user_input)
            if any(len(user_input.get(f"grid{i}_label", "").encode("utf-8")) > 96 for i in range(1, GRID_COUNT + 1)):
                errors["base"] = "invalid_grid_label"
            else:
                _merge_form(self._data, user_input, _grid_schema(self._data))
                return await self.async_save_part()
        return self.async_show_form(step_id="grid", data_schema=_grid_form_schema({**self._data, **(user_input or {})}),
                                    errors=errors)

    async def async_step_yaml(self, user_input=None):
        errors = {}
        if not hasattr(self, "_data"):
            self._data = {}
        if user_input is not None:
            try:
                raw_configuration = user_input["configuration"]
                if isinstance(raw_configuration, dict) and CONF_PANEL_NAME in raw_configuration:
                    _hostname_from_display_name(raw_configuration[CONF_PANEL_NAME])
                data = migrate_configuration(raw_configuration)
                if isinstance(self, config_entries.OptionsFlow) and data[CONF_PANEL_TOPIC] != self.config_entry.data[CONF_PANEL_TOPIC].rstrip("/"):
                    raise ValueError("Changing panel identity requires a new entry")
            except (vol.Invalid, ValueError, TypeError):
                errors["base"] = "invalid_config"
            else:
                if isinstance(self, config_entries.ConfigFlow):
                    await self.async_set_unique_id(data[CONF_PANEL_TOPIC])
                    self._abort_if_unique_id_configured()
                self._data = data
                return await self.async_save_part()
        value = user_input["configuration"] if user_input else self._data
        if not user_input and self._data.get(CONF_PANEL_TOPIC):
            try:
                value = _complete_config(self._data)
            except (vol.Invalid, ValueError, TypeError):
                pass
        return self.async_show_form(step_id="yaml", data_schema=vol.Schema({
            vol.Required("configuration", default=value): selector.ObjectSelector(),
        }), errors=errors)

    async def async_step_basic(self, user_input=None):
        errors = {}
        if user_input is not None:
            try:
                user_input[CONF_PANEL_NAME] = str(user_input.get(CONF_PANEL_NAME, "")).strip()
                _hostname_from_display_name(user_input[CONF_PANEL_NAME])
            except vol.Invalid:
                errors[CONF_PANEL_NAME] = "invalid_display_name"
            if (isinstance(self, config_entries.OptionsFlow)
                    and user_input[CONF_PANEL_TOPIC].rstrip("/") != self.config_entry.data[CONF_PANEL_TOPIC].rstrip("/")):
                errors[CONF_PANEL_TOPIC] = "panel_topic_fixed"
            if not errors:
                _merge_form(self._data, user_input, _basic_schema(self._data))
                return await self.async_save_part()
        return self.async_show_form(step_id="basic", data_schema=_basic_schema({**self._data, **(user_input or {})}),
                                    errors=errors)

    async def async_step_updates(self, user_input=None):
        errors = {}
        if user_input is not None:
            try:
                self._data[CONF_UPDATE_API_URL] = _update_api_url(user_input.get(CONF_UPDATE_API_URL, ""))
            except vol.Invalid:
                errors[CONF_UPDATE_API_URL] = "invalid_update_api_url"
            else:
                self._data[CONF_UPDATE_PREVIEWS] = user_input.get(CONF_UPDATE_PREVIEWS, False)
                return await self.async_save_part()
        return self.async_show_form(step_id="updates", errors=errors,
                                    data_schema=_updates_form_schema({**self._data, **(user_input or {})}))

    async def async_step_weather(self, user_input=None):
        if user_input is not None:
            _merge_form(self._data, user_input, _weather_schema(self._data))
            return await self.async_save_part()
        return self.async_show_form(step_id="weather", data_schema=_weather_form_schema(self._data))

    async def async_step_display(self, user_input=None):
        if user_input is not None:
            _merge_form(self._data, user_input, _display_schema(self._data))
            return await self.async_save_part()
        return self.async_show_form(step_id="display", data_schema=_display_form_schema(self._data))

    async def async_step_screenshots(self, user_input=None):
        if user_input is not None:
            try:
                _screenshot_token(user_input.get("screenshot_token", ""))
            except vol.Invalid:
                return self.async_show_form(step_id="screenshots", data_schema=_screenshots_schema(user_input),
                                            errors={"screenshot_token": "invalid_screenshot_token"})
            _merge_form(self._data, user_input, _screenshots_schema(self._data))
            return await self.async_save_part()
        return self.async_show_form(step_id="screenshots", data_schema=_screenshots_schema(self._data))

    async def async_step_chips(self, user_input=None):
        if user_input is not None:
            self._chip_count = int(user_input["chip_count"])
            return await self.async_step_chip_fields()
        count = _configured_count(self._data, CHIP_COUNT, chip_sensor_key)
        return self.async_show_form(step_id="chips", data_schema=_count_schema("chip_count", CHIP_COUNT, count),
                                    last_step=False)

    async def async_step_chip_fields(self, user_input=None):
        if user_input is not None:
            _merge_form(self._data, user_input, _chip_schema(self._data, self._chip_count))
            _clear_unselected(self._data, CHIP_COUNT, self._chip_count, (chip_sensor_key, *CHIP_THRESHOLD_KEYS))
            return await self.async_save_part()
        return self.async_show_form(step_id="chip_fields", data_schema=_chip_form_schema(self._data, self._chip_count))

    async def async_step_footer(self, user_input=None):
        if user_input is not None:
            self._footer_count = int(user_input["footer_count"])
            return await self.async_step_footer_fields()
        count = max((slot for slot in range(1, FOOTER_BUTTON_COUNT + 1) if _footer_configured(self._data, slot)), default=0)
        return self.async_show_form(step_id="footer", data_schema=_count_schema("footer_count", FOOTER_BUTTON_COUNT, count),
                                    last_step=False)

    async def async_step_footer_fields(self, user_input=None):
        if user_input is not None:
            _merge_form(self._data, user_input, _footer_schema(self._data, self._footer_count))
            _clear_unselected(self._data, FOOTER_BUTTON_COUNT, self._footer_count, (footer_label_key, footer_icon_key, footer_state_key))
            return await self.async_save_part()
        return self.async_show_form(step_id="footer_fields", data_schema=_footer_form_schema(self._data, self._footer_count))


class WallDisplayConfigFlow(WallDisplayFlowSteps, config_entries.ConfigFlow, domain=DOMAIN):
    VERSION = 2

    async def async_step_user(self, user_input=None):
        self._data = {}
        return self.async_show_menu(step_id="user", menu_options=["guided", "yaml"])

    async def async_step_guided(self, user_input=None):
        if user_input is not None:
            await self.async_set_unique_id(user_input[CONF_PANEL_TOPIC].rstrip("/"))
            self._abort_if_unique_id_configured()
            self._data = user_input
            return await self.async_step_configure()
        return self.async_show_form(step_id="guided", data_schema=_basic_schema({}))

    async def async_step_finish(self, user_input=None):
        try:
            self._data = _complete_config(self._data)
        except (vol.Invalid, ValueError, TypeError):
            return await self.async_step_yaml({"configuration": self._data})
        await self.async_set_unique_id(self._data[CONF_PANEL_TOPIC])
        self._abort_if_unique_id_configured()
        return self.async_create_entry(title=self._data[CONF_PANEL_TOPIC], data=self._data)

    @staticmethod
    @callback
    def async_get_options_flow(config_entry):
        return WallDisplayOptionsFlow()


class WallDisplayOptionsFlow(WallDisplayFlowSteps, config_entries.OptionsFlow):
    async def async_step_init(self, user_input=None):
        self._data = {**self.config_entry.data, **self.config_entry.options}
        return await self.async_step_configure()

    async def async_step_configure(self, user_input=None):
        """Show the menu with a link to the panel's device, which MQTT owns.

        Home Assistant lists a device only under the integration that owns it,
        so the integration page itself cannot link to the panel.
        """
        topic = self.config_entry.data[CONF_PANEL_TOPIC].rstrip("/")
        device = async_find_panel_device(self.hass, panel_device_identifiers(topic))
        if device is None:
            return self.async_show_menu(step_id="configure_no_device", menu_options=OPTIONS_MENU_OPTIONS)
        return self.async_show_menu(
            step_id="configure", menu_options=OPTIONS_MENU_OPTIONS,
            description_placeholders={"device_url": f"/config/devices/device/{device.id}"})

    async def async_step_setup_code(self, user_input=None):
        """Show the code that the panel's setup page asks for."""
        if user_input is not None:
            return await self.async_step_configure()
        code = await async_load_setup_code(self.hass, self.config_entry.entry_id)
        if code is None:
            return self.async_show_form(step_id="setup_code_missing", data_schema=vol.Schema({}))
        return self.async_show_form(step_id="setup_code", data_schema=vol.Schema({}),
                                    description_placeholders={"code": code})

    async_step_setup_code_missing = async_step_setup_code

    async def async_save_part(self):
        """Save and apply each part at once, so closing the dialog loses nothing."""
        try:
            data = _complete_config(self._data)
            if data[CONF_PANEL_TOPIC] != self.config_entry.data[CONF_PANEL_TOPIC].rstrip("/"):
                raise ValueError("Changing panel identity requires a new entry")
        except (vol.Invalid, ValueError, TypeError):
            return await self.async_step_yaml({"configuration": self._data})
        self._data = data
        # The entry's update listener reloads the integration when this changes it.
        self.hass.config_entries.async_update_entry(self.config_entry, options=dict(data))
        return await self.async_step_configure()
