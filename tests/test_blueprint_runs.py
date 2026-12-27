"""Validate and run the blueprint with Home Assistant's own code.

Plain Jinja and dictionaries accept things that Home Assistant does not, so
these checks load the automation through its validator, run the actions through
its script engine, and answer media browsing with real BrowseMedia objects.
"""
import asyncio
import copy
import inspect
from datetime import timedelta
import json
import math
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import AsyncMock, MagicMock, patch

from homeassistant.core import Context, HomeAssistant, SupportsResponse
from homeassistant import loader
from homeassistant.components.automation import config as automation_config
from homeassistant.components.media_player.browse_media import BrowseMedia
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers import condition, config_validation as cv, trigger as trigger_helper
from homeassistant.helpers.script import Script, async_validate_actions_config
from homeassistant.util import dt as dt_util, yaml as yaml_util
import homeassistant.requirements as requirements
import pytest
import voluptuous as vol

import custom_components.walldisplay_sync as integration

ROOT = Path(__file__).resolve().parents[1]
BLUEPRINT = ROOT / "config/blueprints/automation/walldisplay/mqtt_sync.yaml"
WEATHER, PLAYER = "weather.home", "media_player.kitchen"
RECEIVE_LIMIT = 2047  # MQTT_RX_PAYLOAD_SIZE - 1 in include/walldisplay/mqtt_receive.h
SENSORS = {"temperature_entity": "sensor.temperature", "pressure_entity": "sensor.pressure",
           "rainfall_entity": "sensor.rain", "humidity_entity": "sensor.humidity",
           "wind_speed_entity": "sensor.wind", "irradiance_entity": "sensor.sun"}


class Panel:
    """A Home Assistant core whose services are stubs that record calls."""

    def __init__(self, path, **inputs):
        self.inputs = {"panel_topic": "wd/x", **inputs}
        self.published, self.calls = [], []
        self.hass = HomeAssistant(str(path))
        self.blueprint = yaml_util.load_yaml(str(BLUEPRINT))

    async def __aenter__(self):
        await self.hass.config.async_set_time_zone("Europe/Berlin")
        loader.async_setup(self.hass)

        async def publish(call):
            self.published.append((call.data["topic"], call.data["payload"]))

        self.hass.services.async_register("mqtt", "publish", publish, vol.Schema({
            vol.Required("topic"): cv.string, vol.Required("payload"): cv.string,
            vol.Optional("qos"): vol.Coerce(int), vol.Optional("retain"): cv.boolean}))
        return self

    async def __aexit__(self, *_):
        await self.hass.async_stop(force=True)

    def service(self, domain, name, answer=lambda call: None, schema=None):
        async def handler(call):
            self.calls.append((f"{domain}.{name}", dict(call.data)))
            return answer(call)
        self.hass.services.async_register(domain, name, handler, schema=schema,
                                          supports_response=SupportsResponse.OPTIONAL)

    async def run(self, trigger_id, payload=None):
        self.published.clear()
        self.calls.clear()
        defaults = {key: value["default"] for section in self.blueprint["blueprint"]["input"].values()
                    for key, value in section["input"].items() if "default" in value}
        config = yaml_util.substitute({key: copy.deepcopy(self.blueprint[key]) for key in ("actions", "variables")},
                                      {**defaults, **self.inputs})
        actions = await async_validate_actions_config(self.hass, cv.SCRIPT_SCHEMA(config["actions"]))
        variables = cv.SCRIPT_VARIABLES_SCHEMA(config["variables"]).async_render(
            self.hass, {"trigger": {"id": trigger_id, "platform": "mqtt", "payload": payload}})
        await Script(self.hass, actions, "blueprint", "automation").async_run(variables, Context())
        await self.hass.async_block_till_done()

    def sent(self, suffix):
        return [payload for topic, payload in self.published if topic == f"wd/x/{suffix}"]


def add_weather(panel, *, daily=True, hourly=True):
    """Unrounded Recorder means and rain in every hour: the largest message."""
    now = dt_util.now().replace(minute=0, second=0, microsecond=0)
    attributes = {"temperature": -10.5, "humidity": 88, "pressure": 1013.2, "wind_speed": 11.2, "wind_speed_unit": "km/h",
                  "precipitation_unit": "mm", "pressure_unit": "hPa"}
    panel.hass.states.async_set(WEATHER, "lightning-rainy", attributes)
    for entity, value, unit in (("temperature", "-12.34", "°C"), ("pressure", "1009.81", "hPa"), ("rain", "123.45", "mm"),
                                ("humidity", "88.12", "%"), ("wind", "12.34", "km/h"), ("sun", "123.4", "W/m²")):
        panel.hass.states.async_set(f"sensor.{entity}", value, {"unit_of_measurement": unit})

    def forecasts(call):
        kind = call.data["type"]
        if not (daily if kind == "daily" else hourly):
            raise HomeAssistantError(f"no {kind} forecast")
        step = timedelta(days=1) if kind == "daily" else timedelta(hours=1)
        return {WEATHER: {"forecast": [
            {"datetime": (now + step * i).astimezone(dt_util.UTC).isoformat(), "temperature": -10 - i / 7,
             "templow": -12.5, "precipitation": 12 + i / 7, "pressure": 1013 + i / 7, "condition": "lightning-rainy"}
            for i in range(48 if kind == "hourly" else 6)]}}

    def statistics(call):
        entity = call.data["statistic_ids"][0]
        base = {"sensor.temperature": -12.0, "sensor.pressure": 1013.0}.get(entity, 0.1)
        rows = []
        for hours in range(24, 0, -1):
            row = {"start": dt_util.as_utc(now - timedelta(hours=hours)).isoformat(), "mean": base + math.sin(hours) / 3}
            if entity == "sensor.rain":
                row["change"] = 0.4 + math.sin(hours) / 3
            rows.append(row)
        return {"statistics": {entity: rows}}

    panel.service("weather", "get_forecasts", forecasts)
    panel.service("recorder", "get_statistics", statistics)


async def run_integration(panel, handlers=None, **config):
    sent, handlers = {}, {} if handlers is None else handlers

    async def publish(_hass, topic, payload, *_):
        sent.setdefault(topic, []).append(payload)

    async def subscribe(_hass, topic, handler, *_):
        handlers[topic] = handler
        return lambda: None

    entry = MagicMock(data={"panel_topic": "wd/x", "panel_name": "Panel", **config}, options={}, entry_id="e",
                      title="Panel", unique_id="u", version=2)
    panel.hass.config_entries = SimpleNamespace(async_forward_entry_setups=AsyncMock())
    with patch.multiple(integration, async_register_cache=MagicMock(), async_register_thumbnails=MagicMock(),
                        async_setup_device_link=MagicMock(), async_track_time_interval=MagicMock()) as _, \
            patch.object(integration.mqtt, "async_publish", publish), \
            patch.object(integration.mqtt, "async_subscribe", subscribe):
        await integration.async_setup_entry(panel.hass, entry)
        await panel.hass.async_block_till_done()
        scheduled = [call.args[1] for call in integration.async_track_time_interval.call_args_list]
    return sent, scheduled


@pytest.mark.parametrize("inputs", [{}, {"weather_entity": WEATHER}, {"media_entity": PLAYER}])
def test_home_assistant_loads_the_automation(tmp_path, inputs):
    (tmp_path / "blueprints").symlink_to(ROOT / "config/blueprints")

    async def check():
        async with Panel(tmp_path) as panel:
            await trigger_helper.async_setup(panel.hass)
            await condition.async_setup(panel.hass)
            with patch.object(requirements, "async_process_requirements", AsyncMock()):
                result = await automation_config._async_validate_config_item(panel.hass, {
                    "id": "1", "alias": "Panel",
                    "use_blueprint": {"path": "walldisplay/mqtt_sync.yaml", "input": {"panel_topic": "wd/x", **inputs}},
                }, True, False)
            assert result.validation_status == "ok", result.validation_error
    asyncio.run(check())


def test_weather_fits_the_panel_receive_buffer_on_both_paths(tmp_path):
    async def check():
        async with Panel(tmp_path, weather_entity=WEATHER, **SENSORS) as panel:
            add_weather(panel)
            await panel.run("weather")
            [from_blueprint] = panel.sent("set/weather")
            from_integration = (await run_integration(panel, weather_entity=WEATHER, **SENSORS))[0]["wd/x/set/weather"][0]
            for payload in (from_blueprint, from_integration):
                assert len(payload.encode()) <= RECEIVE_LIMIT, len(payload.encode())
                data = json.loads(payload)
                assert len(data["trend"]) == len(data["pressure_trend"]) == len(data["rain_history"]) == 25
                assert len(data["trend_forecast"]) == 12 and len(data["forecast"]) == 3
            blueprint, component = json.loads(from_blueprint), json.loads(from_integration)
            for key in ("trend", "rain_history", "pressure_trend", "trend_forecast", "rain_forecast", "forecast"):
                assert blueprint[key] == component[key], key
    asyncio.run(check())


def test_weather_without_a_daily_forecast_still_arrives(tmp_path):
    async def check():
        async with Panel(tmp_path, weather_entity=WEATHER, media_entity=PLAYER) as panel:
            add_weather(panel, daily=False)
            panel.hass.states.async_set(PLAYER, "idle")
            await panel.run("startup")
            [weather] = panel.sent("set/weather")
            assert json.loads(weather)["forecast"] == [] and json.loads(weather)["temperature"] == -10.5
            assert panel.sent("set/media")
    asyncio.run(check())


def test_media_state_and_cover(tmp_path):
    long = {"media_title": "Ж" * 200, "media_artist": "音" * 200, "media_album_name": "Ж" * 200, "source": "音" * 200}

    async def check():
        async with Panel(tmp_path, media_entity=PLAYER) as panel:
            cover = "/api/media_player_proxy/kitchen?token=abc"
            panel.hass.states.async_set(PLAYER, "playing", {"media_title": 'Tom & "Jerry"', "entity_picture": cover})
            await panel.run("media")
            media = json.loads(panel.sent("set/media")[0])
            assert media["title"] == 'Tom & "Jerry"' and media["artwork_url"] == ""
            panel.inputs["home_assistant_url"] = "http://ha.local:8123/"
            await panel.run("media")
            assert json.loads(panel.sent("set/media")[0])["artwork_url"] == "http://ha.local:8123" + cover
            panel.hass.states.async_set(PLAYER, "playing", {**long, "entity_picture": cover})
            await panel.run("media")
            sent, _ = await run_integration(panel, media_entity=PLAYER)
            for payload in (panel.sent("set/media")[0], sent["wd/x/set/media"][0]):
                assert len(payload.encode()) <= RECEIVE_LIMIT, len(payload.encode())
                assert json.loads(payload)["title"].startswith("Ж" * 80)
    asyncio.run(check())


def test_library_and_favourites_accept_browse_media_objects(tmp_path):
    def folder(title, kind, identifier, children=None):
        return BrowseMedia(media_class="directory", media_content_type=kind, media_content_id=identifier, title=title,
                           can_play=False, can_expand=True, children=children)

    def browse(call):
        if call.data.get("media_content_type") == "favorites":
            return {PLAYER: folder("Favourites", "favorites", "fav", [folder("Radio", "playlist", "1.10")])}
        return {PLAYER: folder("Library", "", "", [folder("Albums", "albums", "a"), folder("Stars", "favorites", "fav")])}

    async def check():
        async with Panel(tmp_path, media_entity=PLAYER) as panel:
            panel.service("media_player", "browse_media", browse)
            await panel.run("media_browse", '{"offset":0}')
            library = json.loads(panel.sent("set/media/browse")[0])
            assert "error" not in library and [item["title"] for item in library["items"]] == ["Albums"]
            await panel.run("media_browse", '{"media_content_type":"favorites","media_content_id":"favorites"}')
            favourites = json.loads(panel.sent("set/media/browse")[0])
            assert [item["media_content_id"] for item in favourites["items"]] == ["1.10"]
    asyncio.run(check())


def test_letter_index_on_request(tmp_path):
    titles = [f"{prefix}{letter}{number}" for letter in "ABCDEFGHIJ" for number, prefix in enumerate(("The ", "", ""))]

    def browse(call):
        children = [BrowseMedia(media_class="album", media_content_type="album", media_content_id=str(number), title=title,
                                can_play=True, can_expand=True) for number, title in enumerate(titles)]
        return {PLAYER: BrowseMedia(media_class="directory", media_content_type="albums", media_content_id="a",
                                    title="Albums", can_play=False, can_expand=True, children=children)}

    async def check():
        async with Panel(tmp_path, media_entity=PLAYER) as panel:
            panel.service("media_player", "browse_media", browse)
            await panel.run("media_browse", '{"media_content_type":"albums","offset":0,"index":true}')
            index = json.loads(panel.sent("set/media/browse")[0])["index"]
            assert index == [[letter, position * 3] for position, letter in enumerate("ABCDEFGHIJ")]
            await panel.run("media_browse", '{"media_content_type":"albums","offset":0}')
            assert "index" not in json.loads(panel.sent("set/media/browse")[-1])
    asyncio.run(check())


def test_browse_failures_echo_the_requested_offset(tmp_path):
    """The panel drops failures of superseded requests by their offset."""
    def fail(_):
        raise HomeAssistantError("Player is offline")

    async def check():
        async with Panel(tmp_path, media_entity=PLAYER) as panel:
            panel.service("media_player", "browse_media", fail)
            handlers = {}
            await run_integration(panel, handlers=handlers, media_entity=PLAYER)
            for request, offset in (
                ({"media_content_type": "albums", "offset": 16}, 16),
                ({"media_content_type": "favorites", "media_content_id": "favorites", "offset": 8}, 8),
                ({"media_content_type": "x" * 65, "offset": 24}, 24),
                ({"offset": 20000}, 0),
                ({"offset": -1}, 0),
            ):
                await panel.run("media_browse", json.dumps(request))
                blueprint = json.loads(panel.sent("set/media/browse")[-1])
                assert blueprint["error"] and blueprint["offset"] == offset, (request, blueprint)
                with patch.object(integration.mqtt, "async_publish", AsyncMock()) as publish:
                    await handlers["wd/x/cmd/media/#"](SimpleNamespace(
                        topic="wd/x/cmd/media/browse", payload=json.dumps(request), retain=False))
                answer = json.loads(publish.await_args.args[2])
                assert answer["error"] and answer["offset"] == offset, (request, answer)
    asyncio.run(check())


def test_media_commands(tmp_path):
    play_schema = vol.Schema({vol.Required("media_content_type"): cv.string, vol.Required("media_content_id"): cv.string},
                             extra=vol.ALLOW_EXTRA)

    async def check():
        async with Panel(tmp_path, media_entity=PLAYER, media_power_switch="switch.amplifier") as panel:
            panel.service("media_player", "play_media", schema=play_schema)
            panel.service("media_player", "volume_set")
            for identifier in ("1.10", "0042", "None", "[1, 2]"):
                await panel.run("media_play", json.dumps({"media_content_type": "track", "media_content_id": identifier}))
                assert panel.calls[0][1]["media_content_id"] == identifier
            for payload in ("abc", "", "nan"):
                await panel.run("media_volume", payload)
                assert panel.calls == [], payload
            await panel.run("media_volume", "50")
            assert panel.calls[0][1]["volume_level"] == 0.5
            # Neither the amplifier nor the panel's own commands may light the display.
            for trigger_id in ("media_power_state", "media_volume"):
                await panel.run(trigger_id, "50")
                assert panel.sent("cmd/wake") == []
            await panel.run("user_motion_trigger")
            assert panel.sent("cmd/wake") == ["wake"]
    asyncio.run(check())


def test_integration_schedules_a_check_home_assistant_awaits(tmp_path):
    async def check():
        async with Panel(tmp_path) as panel:
            _, scheduled = await run_integration(panel, update_api_url="https://git.example/releases")
            assert scheduled and all(inspect.iscoroutinefunction(job) for job in scheduled)
    asyncio.run(check())


def test_requested_version_is_not_taken_for_the_installed_one(tmp_path):
    """A refused downgrade reports the older version it refused."""
    async def check():
        async with Panel(tmp_path) as panel:
            handlers = {}
            latest = AsyncMock(return_value=integration.FirmwareRelease("1.5.0", "https://git.example/m.json"))
            with patch.object(integration, "async_latest_release", latest), patch.object(integration, "ir") as issues:
                await run_integration(panel, handlers=handlers, update_api_url="https://git.example/releases",
                                      update_previews=True)
                report = handlers["wd/x/state/update"]

                async def send(state, version):
                    await report(SimpleNamespace(topic="wd/x/state/update",
                                                 payload=json.dumps({"state": state, "version": version})))

                await send("idle", "1.5.0")
                assert latest.await_args.args[1:] == ("https://git.example/releases", True)
                await send("installing", "1.3.0")
                await send("error", "1.3.0")
                issues.async_create_issue.assert_not_called()
                await send("idle", "1.4.0")
                issues.async_create_issue.assert_called_once()
    asyncio.run(check())


def test_forecast_days_are_local():
    berlin = dt_util.get_time_zone("Europe/Berlin")
    with patch.object(dt_util, "DEFAULT_TIME_ZONE", berlin):
        assert integration._forecast_day("2026-12-25T23:00:00+00:00") == "Sat"
