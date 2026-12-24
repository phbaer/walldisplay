"""Attribute-only entity updates must not republish unchanged panel state."""

import re
import unittest
from pathlib import Path

import jinja2
import yaml

ROOT = Path(__file__).resolve().parents[1]


class InputLoader(yaml.SafeLoader):
    pass


InputLoader.add_constructor("!input", lambda loader, node: loader.construct_scalar(node))


class State:
    def __init__(self, state, attributes):
        self.state = state
        self.attributes = attributes


class BlueprintFilterTest(unittest.TestCase):
    def setUp(self):
        blueprint = yaml.load((ROOT / "config/blueprints/automation/walldisplay/mqtt_sync.yaml").read_text(),
                              Loader=InputLoader)
        self.template = jinja2.Environment().from_string(blueprint["conditions"][0]["value_template"])

    def run_filter(self, trigger_id, old, new):
        trigger = {"id": trigger_id, "event": {"data": {"old_state": old, "new_state": new}}}
        return self.template.render(trigger=trigger).strip().lower() == "true"

    def test_media_position_ticks_are_skipped(self):
        attributes = {"media_title": "Song", "volume_level": 0.2, "media_position": 1}
        self.assertFalse(self.run_filter("media", State("playing", attributes),
                                         State("playing", {**attributes, "media_position": 6})))

    def test_media_changes_pass(self):
        attributes = {"media_title": "Song", "entity_picture": "/a"}
        self.assertTrue(self.run_filter("media", State("playing", attributes),
                                        State("playing", {**attributes, "entity_picture": "/b"})))
        self.assertTrue(self.run_filter("media", State("playing", attributes), State("paused", attributes)))
        self.assertTrue(self.run_filter("media", None, State("playing", attributes)))

    def test_chip_attribute_ticks_are_skipped(self):
        self.assertFalse(self.run_filter("chip2", State("2.5", {"unit_of_measurement": "°C", "rssi": 1}),
                                         State("2.5", {"unit_of_measurement": "°C", "rssi": 2})))
        self.assertTrue(self.run_filter("chip2", State("2.5", {}), State("2.6", {})))

    def test_other_triggers_pass(self):
        self.assertTrue(self.run_filter("panel_sync", None, None))


class IntegrationDeduplicationTest(unittest.TestCase):
    def test_state_topics_use_the_deduplicating_helper(self):
        source = (ROOT / "custom_components/walldisplay_sync/__init__.py").read_text()
        direct = re.findall(r'async_publish\(hass, f"\{topic\}/set/(?:media"|media/power|chip|button|grid/)', source)
        self.assertEqual(direct, [])
        self.assertIn("published.clear()", source)


if __name__ == "__main__":
    unittest.main()
