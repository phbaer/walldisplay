"""Button symbols: one list in firmware, integration, blueprint and docs; forms that HA can serialize."""
import json
from pathlib import Path
import re
import unittest

import yaml
from homeassistant.helpers import config_validation as cv
# The converter Home Assistant uses to send forms to the frontend.
from probatio import to_field_list
import voluptuous as vol

from custom_components.walldisplay_sync import configuration as conf
from custom_components.walldisplay_sync.config_flow import OPTIONS_MENU_OPTIONS, SETUP_MENU_OPTIONS, WallDisplayConfigFlow
from custom_components.walldisplay_sync.pages import grid_configured, grid_payload
from custom_components.walldisplay_sync.symbols import (
    AUTO_SYMBOL, BUTTON_SYMBOLS, DEVICE_CLASS_SYMBOLS, NO_SYMBOL, chip_symbol, chip_symbol_options, symbol_name, symbol_options)

ROOT = Path(__file__).resolve().parents[1]
FIRMWARE_NAMES = re.findall(r'^\s*\{"([a-z_]+)", 0x[0-9A-F]+\},', (ROOT / "src/ui_symbols.c").read_text(), re.M)


class InputLoader(yaml.SafeLoader):
    pass


InputLoader.add_constructor("!input", lambda loader, node: ("input", loader.construct_scalar(node)))


def blueprint_inputs():
    blueprint = yaml.load((ROOT / "config/blueprints/automation/walldisplay/mqtt_sync.yaml").read_text(), Loader=InputLoader)
    return {name: spec for section in blueprint["blueprint"]["input"].values() for name, spec in section["input"].items()}


class SymbolListTests(unittest.TestCase):
    def test_every_path_offers_the_firmware_symbols(self):
        self.assertTrue(FIRMWARE_NAMES)
        self.assertEqual([name for name, _ in BUTTON_SYMBOLS], FIRMWARE_NAMES)
        docs = re.findall(r"^\| `([a-z_]+)` \| [^`|]+ \|", (ROOT / "docs/reference/button-symbols.md").read_text(), re.M)
        self.assertEqual(docs, FIRMWARE_NAMES)
        for name, spec in blueprint_inputs().items():
            if re.fullmatch(r"chip\d_icon", name):
                self.assertEqual(spec["selector"]["select"]["options"], chip_symbol_options(), name)
                self.assertEqual(spec["default"], AUTO_SYMBOL, name)
            elif name.endswith("_icon"):
                self.assertEqual(spec["selector"]["select"]["options"], symbol_options(), name)
                self.assertEqual(spec["default"], NO_SYMBOL, name)

    def test_symbol_inputs_exist_for_every_button(self):
        inputs = blueprint_inputs()
        self.assertTrue(all(f"grid{n}_icon" in inputs for n in range(1, 7)))
        self.assertTrue(all(f"button{n}_icon" in inputs for n in range(1, 6)))
        self.assertTrue(all(f"chip{n}_icon" in inputs for n in range(1, 5)))

    def test_payloads_and_visibility(self):
        self.assertEqual(symbol_name(NO_SYMBOL), "")
        self.assertEqual(symbol_name("not-a-symbol"), "")
        config = {"grid1_label": "", "grid1_icon": "light"}
        self.assertEqual(grid_payload(config, 1, "on"), {"label": "", "icon": "light", "state": "on"})
        self.assertTrue(grid_configured(config, 1))
        self.assertFalse(grid_configured({"grid2_label": "", "grid2_icon": NO_SYMBOL}, 2))

    def test_configuration_normalizes_and_rejects_symbols(self):
        data = conf._complete_config({"panel_topic": "panel/test", "grid1_icon": "", "footer2_icon": "music"})
        self.assertEqual((data["grid1_icon"], data["footer2_icon"], data["grid3_icon"]), (NO_SYMBOL, "music", NO_SYMBOL))
        with self.assertRaises(vol.Invalid):
            conf._complete_config({"panel_topic": "panel/test", "grid1_icon": "rocket"})


def blueprint_variables():
    blueprint = yaml.load((ROOT / "config/blueprints/automation/walldisplay/mqtt_sync.yaml").read_text(), Loader=InputLoader)
    return blueprint["variables"], yaml.safe_dump(blueprint)


class ChipSymbolTests(unittest.TestCase):
    def test_device_classes_map_to_known_symbols(self):
        self.assertTrue(set(DEVICE_CLASS_SYMBOLS.values()) <= set(FIRMWARE_NAMES))
        self.assertEqual(chip_symbol(AUTO_SYMBOL, "temperature"), "thermometer")
        self.assertEqual(chip_symbol(None, "pm25"), "air")
        self.assertEqual(chip_symbol(AUTO_SYMBOL, "monetary"), "")
        self.assertEqual(chip_symbol(AUTO_SYMBOL, None), "")
        self.assertEqual(chip_symbol(NO_SYMBOL, "temperature"), "")
        self.assertEqual(chip_symbol("battery", "temperature"), "battery")

    def test_configuration_defaults_to_the_sensor_type(self):
        data = conf._complete_config({"panel_topic": "panel/test", "chip2_icon": "", "chip3_icon": "gauge"})
        self.assertEqual((data["chip1_icon"], data["chip2_icon"], data["chip3_icon"]), (AUTO_SYMBOL, NO_SYMBOL, "gauge"))
        with self.assertRaises(vol.Invalid):
            conf._complete_config({"panel_topic": "panel/test", "chip1_icon": "rocket"})
        with self.assertRaises(vol.Invalid):
            conf._complete_config({"panel_topic": "panel/test", "grid1_icon": AUTO_SYMBOL})

    def test_docs_list_the_device_class_symbols(self):
        text = (ROOT / "docs/reference/button-symbols.md").read_text()
        rows = dict(re.findall(r"^\| `([a-z_0-9]+)` \| `([a-z_]+)` \|$", text, re.M))
        self.assertEqual(rows, DEVICE_CLASS_SYMBOLS)

    def test_blueprint_maps_device_classes_like_the_integration(self):
        variables, _ = blueprint_variables()
        self.assertEqual(variables["chip_device_class_symbols"], DEVICE_CLASS_SYMBOLS)
        for n in range(1, 5):
            self.assertEqual(variables[f"chip{n}_icon"], ("input", f"chip{n}_icon"))

    def test_blueprint_icon_template(self):
        import jinja2
        blueprint = (ROOT / "config/blueprints/automation/walldisplay/mqtt_sync.yaml").read_text()
        payloads = re.findall(r'topic: "\{\{ panel_topic \}\}/set/chip1/icon"\n(?: +.*\n){2} +payload: "(.*)"', blueprint)
        self.assertEqual(len(payloads), 2)
        classes = {"sensor.temp": "temperature", "sensor.cost": "monetary", "sensor.raw": None}
        for payload in payloads:
            template = jinja2.Environment().from_string(payload)
            render = lambda sensor, icon, template=template: template.render(
                chip1_sensor=sensor, chip1_icon=icon, chip_device_class_symbols=DEVICE_CLASS_SYMBOLS,
                state_attr=lambda entity, attribute: classes.get(entity))
            self.assertEqual(render("sensor.temp", AUTO_SYMBOL), "thermometer")
            self.assertEqual(render("sensor.cost", AUTO_SYMBOL), "")
            self.assertEqual(render("sensor.raw", AUTO_SYMBOL), "")
            self.assertEqual(render("sensor.temp", NO_SYMBOL), "")
            self.assertEqual(render("sensor.temp", "battery"), "battery")
            self.assertEqual(render("", AUTO_SYMBOL), "")


class FormTests(unittest.IsolatedAsyncioTestCase):
    def test_strings_and_english_translation_are_identical(self):
        root = ROOT / "custom_components/walldisplay_sync"
        strings = json.loads((root / "strings.json").read_text())
        self.assertEqual(strings, json.loads((root / "translations/en.json").read_text()))
        for flow, options in (("config", SETUP_MENU_OPTIONS), ("options", OPTIONS_MENU_OPTIONS)):
            self.assertEqual(set(strings[flow]["step"]["configure"]["menu_options"]), set(options))
        self.assertEqual(strings["options"]["step"]["configure_no_device"]["menu_options"],
                         strings["options"]["step"]["configure"]["menu_options"])

    async def test_every_form_serializes_for_the_frontend(self):
        flow = WallDisplayConfigFlow()
        flow._data = {"panel_topic": "panel/test", "grid1_label": "Lights"}
        flow._chip_count = 4
        flow._footer_count = 5
        for step in ("basic", "pages", "weather", "display", "chip_fields", "footer_fields", "grid", "screenshots", "updates"):
            with self.subTest(step=step):
                result = await getattr(flow, f"async_step_{step}")()
                self.assertEqual(result["type"], "form")
                fields = to_field_list(result["data_schema"], custom_serializer=cv.custom_serializer)
                texts = json.loads((ROOT / "custom_components/walldisplay_sync/strings.json").read_text())
                for flow_kind in ("config", "options"):
                    step_text = texts[flow_kind]["step"][step]
                    for field in fields:
                        if field.get("type") == "expandable":
                            section_text = step_text["sections"][field["name"]]
                            self.assertTrue(section_text["name"])
                            for inner in field["schema"]:
                                self.assertIn(inner["name"], section_text["data"], (flow_kind, step, inner["name"]))
                        else:
                            self.assertIn(field["name"], step_text["data"], (flow_kind, step, field["name"]))

    async def test_sectioned_input_is_saved_flat(self):
        flow = WallDisplayConfigFlow()
        flow._data = {"panel_topic": "panel/test"}
        await flow.async_step_grid({"button_1": {"grid1_label": "", "grid1_icon": "fan"},
                                    "button_2": {"grid2_label": "Scene", "grid2_icon": NO_SYMBOL}})
        self.assertEqual((flow._data["grid1_icon"], flow._data["grid2_label"]), ("fan", "Scene"))
        self.assertEqual(flow._data["grid1_state_entity"], "")
        flow._footer_count = 1
        await flow.async_step_footer_fields({"button_1": {"footer1_label": "", "footer1_icon": "light"}})
        self.assertEqual(flow._data["footer1_icon"], "light")
        result = await flow.async_step_footer()
        self.assertEqual(result["data_schema"]({})["footer_count"], "1")


if __name__ == "__main__":
    unittest.main()
