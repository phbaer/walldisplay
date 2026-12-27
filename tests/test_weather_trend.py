"""The 24-hour trend's day start and hourly forecast, in the integration and the blueprint."""
from datetime import datetime, timedelta, timezone
import json
from pathlib import Path
import unittest

from homeassistant.core import HomeAssistant  # noqa: F401 - Initialize HA validation before other imports.
from jinja2 import Environment
import yaml

from custom_components.walldisplay_sync import _anchored_forecast, _hourly_means, _rain_history, _trend_day_start, _trend_forecast

ROOT = Path(__file__).resolve().parents[1]
MIDNIGHT = datetime(2026, 12, 23, tzinfo=timezone.utc)
NOW = MIDNIGHT + timedelta(hours=5, minutes=47)


class InputLoader(yaml.SafeLoader):
    pass


InputLoader.add_constructor("!input", lambda loader, node: ("input", loader.construct_scalar(node)))


def hourly(count, missing=()):
    """Hourly statistics ending in the hour before NOW, as recorder.get_statistics returns them."""
    first = NOW.replace(minute=0) - timedelta(hours=count)
    return [{"start": (first + timedelta(hours=i)).isoformat(), "mean": 5.0 + i * 0.1}
            for i in range(count) if i not in missing]


def weather_payload_template():
    blueprint = yaml.load((ROOT / "config/blueprints/automation/walldisplay/mqtt_sync.yaml").read_text(), Loader=InputLoader)
    pending = [blueprint["actions"]]
    while pending:
        value = pending.pop()
        if isinstance(value, dict):
            data = value.get("data")
            if value.get("action") == "mqtt.publish" and isinstance(data, dict) \
                    and data.get("topic", "").endswith("/set/weather"):
                return data["payload"]
            pending.extend(value.values())
        elif isinstance(value, list):
            pending.extend(value)
    raise AssertionError("weather payload template not found")


def render_blueprint(history, **responses):
    def as_timestamp(value, default=None):
        try:
            return (value if isinstance(value, datetime) else datetime.fromisoformat(value)).timestamp()
        except (TypeError, ValueError):
            return default

    environment = Environment()
    def to_float(value, default=None):  # Like Home Assistant's float filter with a default.
        try:
            return float(value)
        except (TypeError, ValueError):
            return default

    environment.filters["float"] = to_float
    environment.globals.update(
        states=lambda entity: {"sensor.outdoor": "9.6", "sensor.pressure": "1009.6"}.get(entity, "sunny"),
        state_attr=lambda entity, attribute: None, as_timestamp=as_timestamp,
        today_at=lambda time: MIDNIGHT, now=lambda: NOW)
    rendered = environment.from_string(weather_payload_template()).render(
        weather_entity="weather.home", temperature_entity="sensor.outdoor", humidity_entity="",
        pressure_entity=responses.pop("pressure_entity", ""), wind_speed_entity="", irradiance_entity="",
        rainfall_entity=responses.pop("rainfall_entity", ""),
        daily_forecast={"weather.home": {"forecast": []}},
        temperature_history={"statistics": {"sensor.outdoor": history}}, **responses)
    return json.loads(rendered)


def integration_day_start(history):
    samples = [item["start"] for item in history] + [NOW.isoformat()]
    return _trend_day_start(samples[-25:], MIDNIGHT)


class TrendDayStartTests(unittest.TestCase):
    def test_marks_first_sample_of_today(self):
        history = hourly(24)  # 05:00 yesterday ... 04:00 today, then now.
        self.assertEqual(integration_day_start(history), 19)
        self.assertEqual(render_blueprint(history)["trend_day_start"], 19)

    def test_missing_hours_keep_the_index_on_midnight(self):
        history = hourly(24, missing={3, 10})
        self.assertEqual(integration_day_start(history), 17)
        self.assertEqual(render_blueprint(history)["trend_day_start"], 17)

    def test_trend_within_today_has_no_day_start(self):
        history = hourly(4)  # 01:00 ... 04:00 today.
        self.assertIsNone(integration_day_start(history))
        self.assertIsNone(render_blueprint(history)["trend_day_start"])
        self.assertIsNone(_trend_day_start(["not a time", NOW.isoformat()], MIDNIGHT))


def hourly_forecast(count, start=None):
    """Hourly forecast entries from the current hour, as weather.get_forecasts returns them."""
    start = start or NOW.replace(minute=0)
    return [{"datetime": (start + timedelta(hours=i)).isoformat(), "temperature": 9.0 - i * 0.5,
             "precipitation": i * 0.1, "pressure": 1010.0 + i} for i in range(count)]


class TrendForecastTests(unittest.TestCase):
    def test_takes_twelve_hours_after_now(self):
        items = hourly_forecast(48)  # The first entry is the current hour, before now.
        expected = [9.0 - i * 0.5 for i in range(1, 13)]
        rain = [items[i]["precipitation"] for i in range(1, 13)]
        pressure = [items[i]["pressure"] for i in range(1, 13)]
        self.assertEqual(_trend_forecast(items, NOW), (expected, rain, pressure))
        rendered = render_blueprint(hourly(24), hourly_forecast={"weather.home": {"forecast": items}})
        self.assertEqual(rendered["trend_forecast"], expected)
        self.assertEqual(rendered["rain_forecast"], [round(value, 2) for value in rain])
        self.assertEqual(rendered["rain_forecast_unit"], "mm")

    def test_skips_entries_without_a_temperature(self):
        items = hourly_forecast(4)
        items[2]["temperature"] = None
        items[3]["precipitation"] = None  # Dry when the provider leaves it out.
        del items[1]["pressure"]
        self.assertEqual(_trend_forecast(items + ["bad"], NOW), ([8.5, 7.5], [0.1, 0.0], [None, 1013.0]))
        rendered = render_blueprint(hourly(24), hourly_forecast={"weather.home": {"forecast": items}})
        self.assertEqual(rendered["trend_forecast"], [8.5, 7.5])
        self.assertEqual(rendered["rain_forecast"], [0.1, 0.0])

    def test_no_hourly_forecast_sends_none(self):
        self.assertEqual(render_blueprint(hourly(24))["trend_forecast"], [])
        self.assertEqual(render_blueprint(hourly(24))["rain_forecast"], [])

    def test_current_value_alone_anchors_the_forecast(self):
        items = {"weather.home": {"forecast": hourly_forecast(4)}}
        self.assertEqual(render_blueprint([], hourly_forecast=items)["trend_forecast"], [8.5, 8.0, 7.5])


def rain_statistics(history, key, values):
    """Hourly rain statistics for the trend hours, keyed like Recorder's change or mean."""
    return [{"start": item["start"], key: value} for item, value in zip(history, values, strict=True)]


class RainHistoryTests(unittest.TestCase):
    def setUp(self):
        self.history = hourly(24, missing={5})
        self.starts = [item["start"] for item in self.history] + [NOW.isoformat()]

    def render(self, statistics):
        return render_blueprint(self.history, rainfall_entity="sensor.rain",
                                rain_statistics={"statistics": {"sensor.rain": statistics}})

    def test_counter_change_aligns_with_the_trend(self):
        values = [0.0] * 20 + [0.4, 1.2, 0.0]
        stats = rain_statistics(self.history, "change", values)
        expected = values + [0.0]  # The current value has no finished hour yet.
        self.assertEqual(_rain_history(stats, self.starts), expected)
        self.assertEqual(self.render(stats)["rain_history"], expected)

    def test_rate_sensor_uses_its_mean(self):
        values = [0.5] * 23
        stats = rain_statistics(self.history, "mean", values)
        self.assertEqual(_rain_history(stats, self.starts), values + [0.0])
        self.assertEqual(self.render(stats)["rain_history"], values + [0.0])

    def test_hours_without_statistics_are_dry_and_none_sends_nothing(self):
        stats = rain_statistics(self.history[:2], "change", [0.3, -1.0])
        self.assertEqual(_rain_history(stats, self.starts), [0.3] + [0.0] * 23)
        self.assertEqual(self.render(stats)["rain_history"], [0.3] + [0.0] * 23)
        self.assertEqual(_rain_history([], self.starts), [])
        self.assertEqual(self.render([])["rain_history"], [])
        self.assertEqual(render_blueprint(self.history)["rain_history"], [])


class PressureTrendTests(unittest.TestCase):
    def setUp(self):
        self.history = hourly(24)
        self.starts = [item["start"] for item in self.history] + [NOW.isoformat()]
        self.forecast = {"weather.home": {"forecast": hourly_forecast(3)}}

    def render(self, statistics):
        return render_blueprint(self.history, pressure_entity="sensor.pressure", hourly_forecast=self.forecast,
                                pressure_statistics={"statistics": {"sensor.pressure": statistics}})

    def test_means_align_and_end_with_the_current_value(self):
        stats = [{"start": item["start"], "mean": 1015.0 - i * 0.2} for i, item in enumerate(self.history) if i != 4]
        means = _hourly_means(stats, self.starts)
        self.assertIsNone(means[4])  # A missing hour stays unknown, not zero.
        self.assertIsNone(means[-1])  # The integration fills in the current value.
        self.assertEqual(means[0], 1015.0)
        rendered = self.render(stats)
        self.assertEqual(rendered["pressure_trend"][:5], means[:5])
        self.assertEqual(rendered["pressure_trend"][-1], 1009.6)
        # The forecast (1011, 1012 at sea level) continues from the current 1009.6.
        self.assertEqual(rendered["pressure_forecast"], [1009.6, 1010.6])
        self.assertEqual(_anchored_forecast([1011.0, None, 1012.0], 1009.6), [1009.6, None, 1010.6])
        self.assertEqual(_anchored_forecast([None, 1011.0], None), [None, 1011.0])
        self.assertEqual(rendered["pressure_unit"], "hPa")

    def test_no_statistics_sends_no_pressure(self):
        self.assertEqual(_hourly_means([], self.starts), [None] * 25)
        rendered = self.render([])
        self.assertEqual(rendered["pressure_trend"], [])
        self.assertEqual(rendered["pressure_forecast"], [])


if __name__ == "__main__":
    unittest.main()
