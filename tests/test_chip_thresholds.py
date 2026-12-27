"""Measurement chip limits: optional above/below thresholds in both sync paths."""
from pathlib import Path
import unittest

from homeassistant.core import HomeAssistant  # noqa: F401 - Initialize HA validation before other imports.
from jinja2 import Environment
import voluptuous as vol
import yaml

from custom_components.walldisplay_sync.configuration import (
    _chip_schema, _complete_config, _merge_form, migrate_configuration)
from custom_components.walldisplay_sync.const import chip_color

ROOT = Path(__file__).resolve().parents[1]
COLORS = {"neutral": "neutral", "alert": "alert", "warn": "warn", "ok": "ok"}
# A room temperature: alert outside 16-28 °C, warning outside 19-24 °C.
ROOM = (28.0, 24.0, 19.0, 16.0)  # alert_above, warn_above, warn_below, alert_below


class InputLoader(yaml.SafeLoader):
    pass


InputLoader.add_constructor("!input", lambda loader, node: ("input", loader.construct_scalar(node)))


def chip_color_templates(slot):
    found = []
    blueprint = yaml.load((ROOT / "config/blueprints/automation/walldisplay/mqtt_sync.yaml").read_text(), Loader=InputLoader)
    pending = [blueprint["actions"]]
    while pending:
        value = pending.pop()
        if isinstance(value, dict):
            data = value.get("data")
            if value.get("action") == "mqtt.publish" and isinstance(data, dict) \
                    and data.get("topic", "").endswith(f"/set/chip{slot}/color"):
                found.append(data["payload"])
            pending.extend(value.values())
        elif isinstance(value, list):
            pending.extend(value)
    # Startup/sync and sensor-change paths each publish the colour.
    assert len(found) == 2, found
    return found


def blueprint_colors(reading, thresholds):
    def to_float(value, default=None):
        try:
            return float(value)
        except (TypeError, ValueError):
            return default

    environment = Environment()
    environment.filters["float"] = to_float
    names = ("alert_above", "warn_above", "warn_below", "alert_below")
    variables = {f"chip1_{name}": value for name, value in zip(names, thresholds, strict=True)}
    return {environment.from_string(template).render(
        states=lambda entity: reading, chip1_sensor="sensor.room", chip_ok_color="ok", chip_warn_color="warn",
        chip_alert_color="alert", chip_neutral_color="neutral", **variables).strip() for template in chip_color_templates(1)}


def minimal(**chips):
    return {"panel_topic": "panel/test", "panel_name": "Test", **chips}


class ChipColorTests(unittest.TestCase):
    CASES = [
        (21.0, ROOM, "ok"), (24.5, ROOM, "warn"), (18.0, ROOM, "warn"), (29.0, ROOM, "alert"), (15.0, ROOM, "alert"),
        (24.0, ROOM, "ok"),  # Limits are exclusive.
        (-3.0, ("", "", 0.0, ""), "warn"),  # Zero is a real limit, e.g. frost.
        (500.0, ("", "", "", ""), "ok"),  # No limits set.
        (900.0, (1000.0, 800.0, "", ""), "warn"),  # Above-only, as before.
        (None, ROOM, "neutral"),
    ]

    def test_integration_and_blueprint_agree(self):
        for reading, thresholds, expected in self.CASES:
            with self.subTest(reading=reading, thresholds=thresholds):
                self.assertEqual(chip_color(reading, thresholds, COLORS), expected)
                self.assertEqual(blueprint_colors("unavailable" if reading is None else str(reading), thresholds), {expected})


class ChipConfigurationTests(unittest.TestCase):
    def test_new_entries_have_no_limits(self):
        data = _complete_config(minimal())
        for name in ("alert_above", "warn_above", "warn_below", "alert_below"):
            self.assertEqual(data[f"chip1_{name}"], "")

    def test_stored_zero_limits_keep_their_meaning(self):
        data = migrate_configuration(minimal(chip1_warn_above=0.0, chip1_alert_above=0.0))
        self.assertEqual((data["chip1_warn_above"], data["chip1_alert_above"]), (0.0, 0.0))

    def test_yaml_accepts_blank_and_numeric_limits(self):
        data = _complete_config(minimal(chip1_warn_below=None, chip1_alert_below="", chip1_warn_above="24.5"))
        self.assertEqual((data["chip1_warn_below"], data["chip1_alert_below"], data["chip1_warn_above"]), ("", "", 24.5))
        with self.assertRaises(vol.Invalid):
            _complete_config(minimal(chip1_warn_above="warm"))

    def test_clearing_a_form_box_disables_the_limit(self):
        data = {"chip1_warn_below": 19.0}
        schema = _chip_schema(data, 1)
        _merge_form(data, {"chip1_sensor": "sensor.room", "chip1_alert_below": 16.0}, schema)
        self.assertEqual(data["chip1_warn_below"], "")
        self.assertEqual(data["chip1_alert_below"], 16.0)


if __name__ == "__main__":
    unittest.main()
