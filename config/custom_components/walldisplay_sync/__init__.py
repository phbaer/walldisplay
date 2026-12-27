"""Synchronize a Home Assistant media player with a WallDisplay panel."""
from __future__ import annotations

import json
import logging
import math
import time
import asyncio
from collections.abc import Sequence
from datetime import datetime, timedelta
from typing import Any

from homeassistant.components import mqtt
from homeassistant.config_entries import ConfigEntry
from homeassistant.const import Platform
from homeassistant.core import Event, HomeAssistant
from homeassistant.helpers.debounce import Debouncer
from homeassistant.helpers.event import async_track_state_change_event
from homeassistant.helpers.event import async_track_time_interval
from homeassistant.exceptions import HomeAssistantError
from homeassistant.helpers import issue_registry as ir
from homeassistant.util import dt as dt_util

from .const import (
    TREND_FORECAST_HOURS,
    CONF_MEDIA_ENTITY,
    CONF_MEDIA_POWER_SWITCH,
    CONF_PANEL_NAME,
    CONF_PANEL_TOPIC,
    CONF_WEATHER_ENTITY,
    CONF_TEMPERATURE_ENTITY,
    CONF_HUMIDITY_ENTITY, CONF_PRESSURE_ENTITY,
    CONF_WIND_SPEED_ENTITY, CONF_RAINFALL_ENTITY, CONF_IRRADIANCE_ENTITY,
    CONF_DIM_AFTER,
    CONF_SCREEN_OFF_AFTER,
    CONF_TIME_FORMAT,
    CONF_DIM_BRIGHTNESS,
    CONF_UPDATE_API_URL,
    CONF_UPDATE_PREVIEWS,
    DOMAIN,
    CONF_CHIP_OK_COLOR,
    CONF_CHIP_WARN_COLOR,
    CONF_CHIP_ALERT_COLOR,
    CONF_CHIP_NEUTRAL_COLOR,
    CHIP_COUNT, CHIP_THRESHOLD_KEYS, chip_color, chip_icon_key, chip_sensor_key,
    footer_icon_key, footer_label_key, footer_state_key,
    FOOTER_BUTTON_COUNT,
    FAVORITES_BROWSE_ID,
    RETIRED_FAVORITE_COUNT,
)
from .browse_index import letter_index
from .pages import GRID_COUNT, layout_payload, grid_configured, grid_payload
from .symbols import AUTO_SYMBOL, chip_symbol, symbol_name
from .sync_jobs import publish_independently
from .configuration import migrate_configuration
from .runtime import WallDisplayRuntime
from .device import async_setup_device_link
from .artwork import (
    ArtworkCache,
    ThumbnailCache,
    async_register_cache,
    async_register_thumbnails,
    async_unregister_cache,
    async_unregister_thumbnails,
)
from .setup_code import async_remove_setup_code, async_request_setup_code, async_subscribe_setup_code
from .updates import FirmwareRelease, async_latest_release, is_newer

_LOGGER = logging.getLogger(__name__)
_PLATFORMS = [Platform.BUTTON, Platform.EVENT, Platform.SENSOR, Platform.IMAGE]
_UPDATE_ISSUE_PREFIX = "firmware_update_"
_UPDATE_CHECK_INTERVAL = timedelta(hours=6)
_UPDATE_RETRY_INTERVAL = timedelta(minutes=5)
_MEDIA_BROWSE_PAGE_SIZE = 8
_MEDIA_BROWSE_RESPONSE_LIMIT = 1800
_MEDIA_TEXT_LIMIT = 240


def _forecast_day(value: Any) -> str:
    """Return a compact weekday label from a Home Assistant forecast timestamp."""
    if isinstance(value, datetime):
        return dt_util.as_local(value).strftime("%a")
    try:
        return dt_util.as_local(datetime.fromisoformat(str(value).replace("Z", "+00:00"))).strftime("%a")
    except ValueError:
        return str(value)[:3]


def _artwork_url(hass: HomeAssistant, value: Any) -> str:
    """Make Home Assistant's tokenized relative media-proxy URLs panel-readable."""
    if not isinstance(value, str) or not value:
        return ""
    if value.startswith(("http://", "https://")):
        return value
    base_url = hass.config.internal_url or hass.config.external_url
    return f"{base_url.rstrip('/')}{value}" if base_url and value.startswith("/") else ""


def _favorites_folder(root: dict[str, Any]) -> dict[str, Any] | None:
    """Return the root child that holds the player's favourites."""
    for child in root.get("children") or []:
        if isinstance(child, dict) and child.get("media_content_type") == FAVORITES_BROWSE_ID:
            return child
    return None


def _without_favorites(root: dict[str, Any]) -> dict[str, Any]:
    """Leave the favourites folder out of the library root."""
    children = [child for child in root.get("children") or []
                if not (isinstance(child, dict) and child.get("media_content_type") == FAVORITES_BROWSE_ID)]
    return {**root, "children": children}


def _browse_tree(response: Any, entity_id: str) -> dict[str, Any]:
    """Extract and normalize the selected player's BrowseMedia service result."""
    tree = response.get(entity_id, response) if isinstance(response, dict) else response
    if isinstance(tree, dict):
        return tree
    # Entity services return BrowseMedia instances; the media_player service
    # response is keyed by entity_id and these objects expose their wire form
    # through as_dict().
    as_dict = getattr(tree, "as_dict", None)
    if callable(as_dict):
        normalized = as_dict()
        return normalized if isinstance(normalized, dict) else {}
    return {}


def _truncate_utf8(value: str, limit: int) -> str:
    """Truncate on a UTF-8 code-point boundary for fixed-size firmware fields."""
    return value.encode("utf-8")[:limit].decode("utf-8", errors="ignore")


def _number(value: Any) -> float | None:
    """Return a reading as a number, or None for text such as "unavailable"."""
    try:
        return float(value)
    except (TypeError, ValueError):
        return None


def _response_items(response: Any, group: str, key: str) -> list[Any]:
    """Return one list of a service response; raises where the service answered otherwise."""
    return response.get(group, {}).get(key, [])


def _rounded(values: Sequence[float | None]) -> list[float | None]:
    """Drop digits the graph cannot show.

    Recorder means carry about 15 digits, and three such series exceed the
    panel's 2048-byte receive buffer, which drops the whole weather message.
    """
    return [round(value, 2) if value is not None else None for value in values]


def _trend_day_start(starts: list[Any], midnight: datetime) -> int | None:
    """Return the index of the first trend sample of today, if the trend spans midnight."""
    times = [dt_util.parse_datetime(start) if isinstance(start, str) else None for start in starts]
    for index in range(1, len(times)):
        before, current = times[index - 1], times[index]
        if before is not None and current is not None and before < midnight <= current:
            return index
    return None


def _trend_forecast(
    items: list[Any], now: datetime, hours: int = TREND_FORECAST_HOURS
) -> tuple[list[float], list[float], list[float | None]]:
    """Return the hourly forecast temperatures after now, and the rain and pressure of those hours.

    Hours without a temperature are skipped; hours without precipitation count
    as dry, and hours without pressure have None.
    """
    values: list[float] = []
    rain: list[float] = []
    pressure: list[float | None] = []
    for item in items:
        if not isinstance(item, dict):
            continue
        when = item.get("datetime")
        when = dt_util.parse_datetime(when) if isinstance(when, str) else when
        if not isinstance(when, datetime) or when <= now:
            continue
        if (temperature := _number(item.get("temperature"))) is None:
            continue
        values.append(temperature)
        rain.append(max(0.0, _number(item.get("precipitation")) or 0.0))
        pressure.append(_number(item.get("pressure")))
        if len(values) == hours:
            break
    return values, rain, pressure


def _statistic_time(value: Any) -> float | None:
    """Return a Recorder statistics start time as a timestamp."""
    if isinstance(value, (int, float)):
        return float(value)
    when = dt_util.parse_datetime(value) if isinstance(value, str) else value
    return when.timestamp() if isinstance(when, datetime) else None


def _rain_history(statistics: list[Any], starts: list[Any]) -> list[float]:
    """Return the rain of each trend hour, aligned with the trend samples.

    A total sensor (such as a rain counter) reports its hourly ``change``; a
    rate sensor in mm/h reports its hourly ``mean``. Hours without statistics,
    including the current one, count as dry; without any statistics the
    result is empty.
    """
    rain: dict[float, float] = {}
    for item in statistics:
        if not isinstance(item, dict) or (when := _statistic_time(item.get("start"))) is None:
            continue
        value = _number(item.get("change") if item.get("change") is not None else item.get("mean"))
        if value is not None:
            rain[when] = max(0.0, value)
    if not rain:
        return []
    return [rain.get(when, 0.0) if (when := _statistic_time(start)) is not None else 0.0 for start in starts]


def _anchored_forecast(forecast: list[float | None], current: float | None) -> list[float | None]:
    """Shift a forecast so that it continues from the current measured value.

    A station sensor reports the pressure at its altitude, while forecasts
    report it at sea level; the tendency is what the graph needs.
    """
    first = next((value for value in forecast if value is not None), None)
    if current is None or first is None:
        return forecast
    offset = current - first
    return [round(value + offset, 2) if value is not None else None for value in forecast]


def _hourly_means(statistics: list[Any], starts: list[Any]) -> list[float | None]:
    """Return a sensor's hourly Recorder mean for each trend sample, None where it has none."""
    means: dict[float, float] = {}
    for item in statistics:
        if not isinstance(item, dict) or (when := _statistic_time(item.get("start"))) is None:
            continue
        if (mean := _number(item.get("mean"))) is not None:
            means[when] = mean
    return [means.get(when) if (when := _statistic_time(start)) is not None else None for start in starts]


def _media_text(value: Any) -> str:
    """Return text the panel can receive: its whole message is limited to 2047 bytes."""
    return _truncate_utf8(str(value), _MEDIA_TEXT_LIMIT) if value else ""


def _media_class(value: Any) -> str:
    """Return a short Home Assistant media class, or an empty string."""
    return value if isinstance(value, str) and 0 < len(value) <= 23 and value.isascii() else ""


def _browse_items(tree: dict[str, Any], offset: int, index: bool = False) -> tuple[dict[str, Any], list[str]]:
    """Convert Home Assistant BrowseMedia into the bounded panel wire format.

    Also returns the thumbnail source of every available item (an empty string
    when it has none), indexed like the panel's absolute item positions. The
    letter index of an alphabetical folder is added only when `index` is set.
    """
    children = tree.get("children", [])
    if not isinstance(children, list):
        children = []
    available: list[dict[str, Any]] = []
    thumbnails: list[str] = []
    for item in children:
        if not isinstance(item, dict):
            continue
        content_type = item.get("media_content_type")
        content_id = item.get("media_content_id")
        title = item.get("title")
        if not (isinstance(content_type, str) and content_type and isinstance(content_id, str) and content_id
                and isinstance(title, str) and title):
            continue
        # Firmware stores these strings in bounded UTF-8 buffers. Truncate on
        # code-point boundaries and omit IDs that cannot be represented safely.
        title = _truncate_utf8(title, 79)
        if len(content_type.encode("utf-8")) > 64:
            continue
        if len(content_id.encode("utf-8")) > 256:
            continue
        entry: dict[str, Any] = {
            "title": title,
            "media_content_type": content_type,
            "media_content_id": content_id,
            "can_expand": bool(item.get("can_expand", False)),
            "can_play": bool(item.get("can_play", False)),
        }
        if media_class := _media_class(item.get("media_class")):
            entry["media_class"] = media_class
        thumbnail = item.get("thumbnail")
        thumbnails.append(thumbnail if isinstance(thumbnail, str) else "")
        available.append(entry)
    items = available[offset:offset + _MEDIA_BROWSE_PAGE_SIZE]
    payload: dict[str, Any] = {
        "title": _truncate_utf8(str(tree.get("title") or "Media"), 79),
        "offset": offset,
        "total": len(available),
        "items": items,
    }
    if children_class := _media_class(tree.get("children_media_class")):
        payload["children_media_class"] = children_class
    if index and (letters := letter_index([entry["title"] for entry in available])):
        payload["index"] = letters
    return payload, thumbnails


def _bounded_browse_json(payload: dict[str, Any]) -> str:
    """Keep browse responses within the panel's 2048-byte MQTT receive buffer."""
    while payload["items"]:
        encoded = json.dumps(payload, ensure_ascii=False, separators=(",", ":"))
        if len(encoded.encode("utf-8")) <= _MEDIA_BROWSE_RESPONSE_LIMIT:
            return encoded
        payload["items"].pop()
    return json.dumps(payload, ensure_ascii=False, separators=(",", ":"))


async def async_setup_entry(hass: HomeAssistant, entry: ConfigEntry) -> bool:
    config = migrate_configuration({**entry.data, **entry.options})
    topic = config[CONF_PANEL_TOPIC].rstrip("/")
    panel_name = config.get(CONF_PANEL_NAME, "") or entry.title
    entity_id = config.get(CONF_MEDIA_ENTITY, "")
    power_switch = config.get(CONF_MEDIA_POWER_SWITCH, "")
    weather_entity = config.get(CONF_WEATHER_ENTITY, "")
    temperature_entity = config.get(CONF_TEMPERATURE_ENTITY, "")
    humidity_entity = config.get(CONF_HUMIDITY_ENTITY, "")
    pressure_entity = config.get(CONF_PRESSURE_ENTITY, "")
    wind_speed_entity = config.get(CONF_WIND_SPEED_ENTITY, "")
    rainfall_entity = config.get(CONF_RAINFALL_ENTITY, "")
    irradiance_entity = config.get(CONF_IRRADIANCE_ENTITY, "")
    update_api_url = config.get(CONF_UPDATE_API_URL, "")
    update_previews = config.get(CONF_UPDATE_PREVIEWS, False)
    entry.runtime_data = WallDisplayRuntime(hass, topic, entry.title, entry.unique_id or entry.entry_id)
    entry.runtime_data.platforms = [Platform.IMAGE] if config.get("screenshot_preview_only", False) else _PLATFORMS
    if config.get("screenshot_preview_only", False):
        ir.async_delete_issue(hass, DOMAIN, f"{_UPDATE_ISSUE_PREFIX}{entry.entry_id}")
        async_setup_device_link(hass, entry)
        await hass.config_entries.async_forward_entry_setups(entry, [Platform.IMAGE])
        entry.async_on_unload(entry.add_update_listener(_async_update_listener))
        return True
    artwork = ArtworkCache(hass, entry.entry_id)
    async_register_cache(hass, artwork)
    entry.async_on_unload(lambda: async_unregister_cache(hass, entry.entry_id))
    thumbnails = ThumbnailCache(hass, entry.entry_id)
    async_register_thumbnails(hass, thumbnails)
    entry.async_on_unload(lambda: async_unregister_thumbnails(hass, entry.entry_id))

    current_version = ""
    last_update_check: datetime | None = None
    update_check_failed = False
    update_check_lock = asyncio.Lock()
    update_issue_id = f"{_UPDATE_ISSUE_PREFIX}{entry.entry_id}"
    if not update_api_url:
        ir.async_delete_issue(hass, DOMAIN, update_issue_id)

    async def find_update() -> FirmwareRelease | None:
        """Return the newer signed release, or None when the panel is current.

        Used by the Install Firmware Update button, which must report why an
        update cannot be started instead of silently doing nothing.
        """
        if not current_version:
            raise HomeAssistantError("The panel has not reported its firmware version yet")
        if not update_api_url:
            raise HomeAssistantError("Firmware update checks are disabled in the integration settings")
        release = await async_latest_release(hass, update_api_url, update_previews)
        if release is None:
            raise HomeAssistantError("The firmware release feed is unavailable; try again later")
        return release if is_newer(current_version, release) else None

    entry.runtime_data.find_update = find_update

    async def check_for_update(force: bool = False) -> None:
        nonlocal last_update_check, update_check_failed
        if not current_version or not update_api_url:
            return
        now = dt_util.now()
        # Every panel heartbeat asks; only a failed check is repeated early.
        interval = _UPDATE_RETRY_INTERVAL if update_check_failed else _UPDATE_CHECK_INTERVAL
        if not force and last_update_check is not None and now - last_update_check < interval:
            return
        last_update_check, update_check_failed = now, False
        async with update_check_lock:
            release = await async_latest_release(hass, update_api_url, update_previews)
            update_check_failed = release is None
            # Keep an existing issue when the release API is temporarily
            # unavailable. A later panel heartbeat or scheduled check retries.
            if release is None:
                return
            if not is_newer(current_version, release):
                ir.async_delete_issue(hass, DOMAIN, update_issue_id)
                return
            ir.async_create_issue(
                hass,
                DOMAIN,
                update_issue_id,
                data={
                    "entry_id": entry.entry_id,
                    "topic": topic,
                    "panel_name": panel_name,
                    "current_version": current_version,
                    "latest_version": release.version,
                    "manifest_url": release.manifest_url,
                },
                is_fixable=True,
                is_persistent=True,
                issue_domain=DOMAIN,
                severity=ir.IssueSeverity.WARNING,
                translation_key="firmware_update_available",
                translation_placeholders={
                    "panel_name": panel_name,
                    "current_version": current_version,
                    "latest_version": release.version,
                },
            )

    async def scheduled_update_check(_: datetime) -> None:
        # Home Assistant never awaits what a lambda returns, so this is a function.
        await check_for_update(force=True)

    async def panel_version(message: mqtt.ReceiveMessage) -> None:
        nonlocal current_version
        try:
            payload = json.loads(message.payload)
        except (TypeError, json.JSONDecodeError):
            return
        state = payload.get("state") if isinstance(payload, dict) else None
        version = (payload.get("firmware_version") or payload.get("version")) if isinstance(payload, dict) else None
        runtime = entry.runtime_data
        if state in {"queued", "checking", "installing"}:
            runtime.update_running = True
            runtime.update_seen = time.monotonic()
            if isinstance(version, str) and version:
                runtime.update_target = version
        elif state == "error":
            runtime.update_running = False
            runtime.update_target = ""
        # During an update and after an error this is the requested version.
        if state in {"queued", "checking", "installing", "rebooting", "error"}:
            return
        if isinstance(version, str) and version:
            new_version = version != current_version
            current_version = version
            if (runtime.update_running and runtime.update_target and
                    getattr(message, "topic", "").endswith("/state/device") and version == runtime.update_target):
                runtime.update_running = False
                runtime.update_target = ""
            # The panel publishes retained device information periodically.
            # Retry checks after startup/network failures, with a debounce.
            await check_for_update(force=new_version)

    # Last payload per retained state topic. Entities also report
    # attribute-only updates (LMS every few seconds); unchanged payloads are
    # not sent again. A panel sync clears this and resends everything.
    published: dict[str, str] = {}

    async def publish_state(subtopic: str, payload: str) -> None:
        if published.get(subtopic) == payload:
            return
        published[subtopic] = payload
        try:
            await mqtt.async_publish(hass, f"{topic}/{subtopic}", payload, 1, True)
        except Exception:
            # Not sent: the same payload must go out next time.
            if published.get(subtopic) == payload:
                del published[subtopic]
            raise

    media_generation = 0
    async def publish_media(_: Event[Any] | None = None) -> None:
        nonlocal media_generation
        media_generation += 1
        generation = media_generation
        state = hass.states.get(entity_id) if entity_id else None
        if state is None:
            return
        attrs = state.attributes
        payload: dict[str, Any] = {
            "state": state.state,
            "title": _media_text(attrs.get("media_title")) or ("Media idle" if state.state in {"idle", "off", "standby"} else state.state.title()),
            "artist": _media_text(attrs.get("media_artist")),
            "album": _media_text(attrs.get("media_album_name")),
            "source": _media_text(attrs.get("source")),
            "volume_level": attrs.get("volume_level"),
            "artwork_url": "",
        }
        source = _artwork_url(hass, attrs.get("entity_picture") or attrs.get("media_image_url"))
        base_url = hass.config.internal_url or hass.config.external_url
        if base_url and await artwork.async_update(source):
            payload["artwork_url"] = artwork.url(base_url)
        if generation == media_generation:
            await publish_state("set/media", json.dumps(payload, ensure_ascii=False))

    async def publish_media_power(_: Event[Any] | None = None) -> None:
        state = hass.states.get(power_switch) if power_switch else None
        payload = {"configured": bool(power_switch), "state": state.state if state else "off"}
        await publish_state("set/media/power", json.dumps(payload))

    async def clear_retired_favorites() -> None:
        """Remove the retained panel favourites of contract 13 from the broker."""
        for slot in range(1, RETIRED_FAVORITE_COUNT + 1):
            for field in ("label", "icon"):
                await publish_state(f"set/media/favorite{slot}/{field}", "")

    async def publish_panel_configuration() -> None:
        await mqtt.async_publish(hass, f"{topic}/set/screenshots_enabled", "ON" if config["screenshots_enabled"] else "OFF", 1, True)
        await mqtt.async_publish(hass, f"{topic}/set/pages", json.dumps(layout_payload(config), ensure_ascii=False), 1, True)
        # Keep the compatibility payload aligned with the generated manifest.
        await mqtt.async_publish(hass, f"{topic}/set/blueprint_info", json.dumps({"version": "1.4.0", "contract": "14"}), 1, True)
        await mqtt.async_publish(hass, f"{topic}/set/name", panel_name, 1, True)
        await mqtt.async_publish(
            hass,
            f"{topic}/set/display_power",
            json.dumps({
                "dim_after": config.get(CONF_DIM_AFTER, 300),
                "off_after": config.get(CONF_SCREEN_OFF_AFTER, 600),
                "dim_percent": config.get(CONF_DIM_BRIGHTNESS, 20),
            }),
            1,
            True,
        )

    async def publish_clock(_: datetime | None = None) -> None:
        now = dt_util.now()
        time_format = "%-I:%M %p" if config.get(CONF_TIME_FORMAT, "24h") == "12h" else "%H:%M"
        await mqtt.async_publish(hass, f"{topic}/set/clock", now.strftime(time_format), 1, True)
        await mqtt.async_publish(hass, f"{topic}/set/date", now.strftime("%a, %d %b"), 1, True)

    async def publish_weather(_: Event[Any] | None = None) -> None:
        if not weather_entity or (state := hass.states.get(weather_entity)) is None:
            return
        attrs = state.attributes
        forecast: list[Any] = []
        try:
            response = await hass.services.async_call("weather", "get_forecasts", {"type": "daily"}, target={"entity_id": weather_entity}, blocking=True, return_response=True)
            forecast = _response_items(response, weather_entity, "forecast")[1:4]
        except Exception:  # Weather providers may not support forecasts.
            _LOGGER.debug("Unable to retrieve daily weather forecast", exc_info=True)
        trend_forecast: list[float] = []
        rain_forecast: list[float] = []
        pressure_forecast: list[float | None] = []
        try:
            response = await hass.services.async_call("weather", "get_forecasts", {"type": "hourly"}, target={"entity_id": weather_entity}, blocking=True, return_response=True)
            trend_forecast, rain_forecast, pressure_forecast = _trend_forecast(_response_items(response, weather_entity, "forecast"), dt_util.now())
        except Exception:  # Many providers have no hourly forecast.
            _LOGGER.debug("Unable to retrieve hourly weather forecast", exc_info=True)
        def metric(entity: str, attribute: str) -> Any:
            source = hass.states.get(entity) if entity else None
            return _number(source.state if source else attrs.get(attribute))
        def metric_with_unit(entity: str, attribute: str, unit_attribute: str) -> tuple[float | None, str]:
            source = hass.states.get(entity) if entity else None
            value = source.state if source else attrs.get(attribute)
            unit = source.attributes.get("unit_of_measurement") if source else attrs.get(unit_attribute, "")
            number = _number(value)
            return (number, str(unit or "")) if number is not None else (None, "")
        temperature = metric(temperature_entity, "temperature")
        trend_entity = temperature_entity or weather_entity
        history: list[Any] = []
        try:
            response = await hass.services.async_call("recorder", "get_statistics", {
                "statistic_ids": [trend_entity],
                "start_time": (dt_util.now() - timedelta(hours=24)).isoformat(),
                "end_time": dt_util.now().isoformat(),
                "period": "hour",
                "types": ["mean"],
            }, blocking=True, return_response=True)
            history = _response_items(response, "statistics", trend_entity)
        except Exception:  # Recorder statistics may be unavailable for the source entity.
            _LOGGER.debug("Unable to retrieve temperature history", exc_info=True)
        samples = [(value, item.get("start")) for item in history if (value := _number(item.get("mean"))) is not None]
        if temperature is not None and (not samples or samples[-1][0] != temperature): samples.append((temperature, dt_util.now().isoformat()))
        samples = samples[-25:]
        trend = [value for value, _ in samples]
        # Pressure history needs a pressure sensor; the weather entity's
        # pressure attribute has no statistics. The current value ends it.
        pressure = metric(pressure_entity, "pressure")
        pressure_trend: list[float | None] = []
        if pressure_entity and trend:
            try:
                response = await hass.services.async_call("recorder", "get_statistics", {
                    "statistic_ids": [pressure_entity],
                    "start_time": (dt_util.now() - timedelta(hours=25)).isoformat(),
                    "end_time": dt_util.now().isoformat(),
                    "period": "hour",
                    "types": ["mean"],
                }, blocking=True, return_response=True)
                pressure_trend = _hourly_means(_response_items(response, "statistics", pressure_entity), [start for _, start in samples])
            except Exception:  # Recorder statistics may be unavailable for the pressure sensor.
                _LOGGER.debug("Unable to retrieve pressure history", exc_info=True)
            if any(value is not None for value in pressure_trend):
                if pressure_trend[-1] is None:  # The current hour has no statistics yet.
                    pressure_trend[-1] = pressure
            else:
                pressure_trend = []
        pressure_source = hass.states.get(pressure_entity) if pressure_entity else None
        pressure_unit = str((pressure_source.attributes.get("unit_of_measurement") if pressure_source else attrs.get("pressure_unit")) or "hPa")
        rain_history: list[float] = []
        if rainfall_entity and trend:
            try:
                response = await hass.services.async_call("recorder", "get_statistics", {
                    "statistic_ids": [rainfall_entity],
                    "start_time": (dt_util.now() - timedelta(hours=25)).isoformat(),
                    "end_time": dt_util.now().isoformat(),
                    "period": "hour",
                    "types": ["change", "mean"],
                }, blocking=True, return_response=True)
                rain_history = _rain_history(_response_items(response, "statistics", rainfall_entity), [start for _, start in samples])
            except Exception:  # Recorder statistics may be unavailable for the rain sensor.
                _LOGGER.debug("Unable to retrieve rain history", exc_info=True)
        trend_day_start = _trend_day_start([start for _, start in samples], dt_util.start_of_local_day())
        wind_speed, wind_unit = metric_with_unit(wind_speed_entity, "wind_speed", "wind_speed_unit")
        rainfall, rainfall_unit = metric_with_unit(rainfall_entity, "precipitation", "precipitation_unit")
        irradiance, irradiance_unit = metric_with_unit(irradiance_entity, "irradiance", "irradiance_unit")
        payload = {"condition": state.state, "temperature": temperature, "humidity": metric(humidity_entity, "humidity"), "pressure": pressure, "wind_speed": wind_speed, "wind_unit": wind_unit, "rainfall": rainfall, "rainfall_unit": rainfall_unit, "irradiance": irradiance, "irradiance_unit": irradiance_unit, "trend": _rounded(trend), "trend_day_start": trend_day_start, "trend_forecast": _rounded(trend_forecast) if trend else [], "rain_forecast": _rounded(rain_forecast) if trend else [], "rain_history": _rounded(rain_history), "rain_forecast_unit": str(attrs.get("precipitation_unit") or "mm"), "pressure_trend": _rounded(pressure_trend), "pressure_forecast": _rounded(_anchored_forecast(pressure_forecast, pressure_trend[-1])) if pressure_trend else [], "pressure_unit": pressure_unit, "forecast": [
            {"day": _forecast_day(item.get("datetime", "")), "condition": item.get("condition", "unknown"), "high": item.get("temperature"), "low": item.get("templow", item.get("temperature"))} for item in forecast]}
        await publish_state("set/weather", json.dumps(payload))

    # Sensors that report together (a weather station's temperature, humidity
    # and pressure) would otherwise each rebuild and resend the weather.
    weather_debouncer = Debouncer(hass, _LOGGER, cooldown=5, immediate=False, function=publish_weather)
    entry.async_on_unload(weather_debouncer.async_cancel)

    async def schedule_weather(_: Event[Any] | None = None) -> None:
        await weather_debouncer.async_call()

    async def publish_chip(slot: int) -> None:
        sensor = config.get(chip_sensor_key(slot), "")
        state = hass.states.get(sensor) if sensor else None
        value = state.state if state else ""
        unit = state.attributes.get("unit_of_measurement", "") if state else ""
        try: numeric = float(value)
        except (TypeError, ValueError): numeric = None
        color = chip_color(numeric, tuple(config.get(key(slot), "") for key in CHIP_THRESHOLD_KEYS), {
            "neutral": config.get(CONF_CHIP_NEUTRAL_COLOR, "neutral"), "alert": config.get(CONF_CHIP_ALERT_COLOR, "alert"),
            "warn": config.get(CONF_CHIP_WARN_COLOR, "warn"), "ok": config.get(CONF_CHIP_OK_COLOR, "ok")})
        await publish_state(f"set/chip{slot}", f"{value}{' ' + unit if unit else ''}")
        await publish_state(f"set/chip{slot}/color", color)
        await publish_state(f"set/chip{slot}/icon", chip_symbol(
            config.get(chip_icon_key(slot), AUTO_SYMBOL), state.attributes.get("device_class") if state else None)
            if sensor else "")

    async def publish_chips(_: Event[Any] | None = None) -> None:
        for slot in range(1, CHIP_COUNT + 1): await publish_chip(slot)

    async def publish_footers(_: Event[Any] | None = None) -> None:
        for slot in range(1, FOOTER_BUTTON_COUNT + 1):
            state_entity = config.get(footer_state_key(slot), "")
            state = hass.states.get(state_entity) if state_entity else None
            await publish_state(f"set/button{slot}/label", config.get(footer_label_key(slot), ""))
            await publish_state(f"set/button{slot}/icon", symbol_name(config.get(footer_icon_key(slot))))
            await publish_state(f"set/button{slot}/state", state.state if state else "stateless")

    async def browse_media(payload_text: str | bytes | bytearray) -> None:
        """Browse one page from the configured player and return compact MQTT data."""
        if not entity_id:
            await mqtt.async_publish(
                hass, f"{topic}/set/media/browse",
                '{"title":"No media player configured","offset":0,"total":0,"items":[],"error":"Select a media player in the synchronization settings"}',
                1, False,
            )
            return
        # Failures echo it: the panel ignores answers to superseded requests.
        requested_offset = 0
        try:
            request = json.loads(payload_text)
            if not isinstance(request, dict):
                raise ValueError("Browse request must be an object")
            content_type = request.get("media_content_type")
            content_id = request.get("media_content_id")
            offset = request.get("offset", 0)
            if isinstance(offset, bool) or not isinstance(offset, int) or not 0 <= offset <= 10000:
                raise ValueError("Invalid browse offset")
            requested_offset = offset
            if content_type is not None and (not isinstance(content_type, str) or len(content_type.encode("utf-8")) > 64):
                raise ValueError("Invalid media content type")
            if content_id is not None and (not isinstance(content_id, str) or len(content_id.encode("utf-8")) > 256):
                raise ValueError("Invalid media content ID")
            async def browse(kind: str | None, identifier: str | None) -> dict[str, Any]:
                service_data: dict[str, Any] = {"entity_id": entity_id}
                if kind:
                    service_data["media_content_type"] = kind
                if identifier:
                    service_data["media_content_id"] = identifier
                result = await hass.services.async_call(
                    "media_player", "browse_media", service_data,
                    blocking=True, return_response=True,
                )
                tree = _browse_tree(result, entity_id)
                if not tree:
                    raise HomeAssistantError("Media browser returned no results")
                return tree

            if content_type == FAVORITES_BROWSE_ID and content_id == FAVORITES_BROWSE_ID:
                # The panel's Favourites button: open the player's own folder.
                folder = _favorites_folder(await browse(None, None))
                if folder is None:
                    raise HomeAssistantError("This player has no favourites")
                tree = await browse(folder.get("media_content_type"), folder.get("media_content_id"))
            else:
                tree = await browse(content_type, content_id)
                if not content_type and not content_id:
                    # Favourites have their own button on the panel.
                    tree = _without_favorites(tree)
            response, sources = _browse_items(tree, offset, request.get("index") is True)
            _add_thumbnails(response, sources, f"{content_type or ''}\0{content_id or ''}")
            await mqtt.async_publish(
                hass, f"{topic}/set/media/browse", _bounded_browse_json(response), 1, False,
            )
        except (ValueError, HomeAssistantError) as err:
            response = {"title": "Media unavailable", "offset": requested_offset, "total": 0,
                        "items": [], "error": str(err)[:96]}
            await mqtt.async_publish(
                hass, f"{topic}/set/media/browse", json.dumps(response, separators=(",", ":")), 1, False,
            )
        except Exception as err:  # noqa: BLE001 - report service failures to the panel.
            _LOGGER.debug("WallDisplay media browse failed: %s", type(err).__name__)
            response = {"title": "Media unavailable", "offset": requested_offset, "total": 0,
                        "items": [], "error": "Unable to browse this media player"}
            await mqtt.async_publish(
                hass, f"{topic}/set/media/browse", json.dumps(response, separators=(",", ":")), 1, False,
            )

    def _add_thumbnails(response: dict[str, Any], sources: list[str], folder: str) -> None:
        """Mark items with thumbnails and add the folder's thumbnail URL base."""
        base_url = hass.config.internal_url or hass.config.external_url
        resolved = [_artwork_url(hass, source) for source in sources]
        offset = response["offset"]
        flagged = False
        for position, item in enumerate(response["items"]):
            if offset + position < len(resolved) and resolved[offset + position]:
                item["thumbnail"] = True
                flagged = True
        if base_url and flagged:
            response["thumbnail_base"] = thumbnails.base_url(base_url, thumbnails.register(folder, resolved))
        else:
            for item in response["items"]:
                item.pop("thumbnail", None)

    async def play_browse_item(payload_text: str | bytes | bytearray) -> None:
        """Play a selected BrowseMedia item through Home Assistant."""
        if not entity_id:
            return
        try:
            request = json.loads(payload_text)
            if not isinstance(request, dict):
                return
            content_type = request.get("media_content_type")
            content_id = request.get("media_content_id")
            if not isinstance(content_type, str) or not content_type or len(content_type.encode("utf-8")) > 64:
                return
            if not isinstance(content_id, str) or not content_id or len(content_id.encode("utf-8")) > 256:
                return
            await hass.services.async_call(
                "media_player", "play_media",
                {"entity_id": entity_id, "media_content_type": content_type,
                 "media_content_id": content_id}, blocking=False,
            )
        except (ValueError, HomeAssistantError):
            _LOGGER.debug("Ignoring invalid WallDisplay media selection")

    async def handle_command(message: mqtt.ReceiveMessage) -> None:
        if getattr(message, "retain", False):
            return
        command = message.topic.rsplit("/", 1)[-1]
        if message.topic.endswith("/cmd/media/browse"):
            await browse_media(message.payload)
            return
        if message.topic.endswith("/cmd/media/play"):
            await play_browse_item(message.payload)
            return
        if command == "volume":
            try:
                volume = float(message.payload)
                if not math.isfinite(volume):
                    raise ValueError("Volume must be finite")
                volume_level = min(100, max(0, volume)) / 100
            except (TypeError, ValueError):
                _LOGGER.warning("Ignoring invalid WallDisplay volume payload: %r", message.payload)
                return
            await hass.services.async_call("media_player", "volume_set", {"entity_id": entity_id, "volume_level": volume_level}, blocking=False)
            return
        if command == "power_off":
            if power_switch:
                _LOGGER.debug("Toggling configured media power switch %s", power_switch)
                await hass.services.async_call("homeassistant", "toggle", target={"entity_id": power_switch}, blocking=True)
            return
        service = {
            "previous": "media_previous_track",
            "play_pause": "media_play_pause",
            "next": "media_next_track",
            "volume_down": "volume_down",
            "volume_up": "volume_up",
        }.get(command)
        if service:
            await hass.services.async_call("media_player", service, {"entity_id": entity_id}, blocking=False)
            return
        if command.startswith("button"):
            try:
                slot = int(command.removeprefix("button"))
            except ValueError:
                return
            if 1 <= slot <= FOOTER_BUTTON_COUNT and (config.get(footer_label_key(slot), "")
                                                     or symbol_name(config.get(footer_icon_key(slot)))):
                state_entity = config.get(footer_state_key(slot), "")
                if state_entity:
                    state = hass.states.get(state_entity)
                    if state is None or state.state in {"unknown", "unavailable"}:
                        return
                    await hass.services.async_call(
                        "homeassistant",
                        "toggle",
                        target={"entity_id": state_entity},
                        blocking=False,
                    )
                else:
                    entry.runtime_data.fire_footer_button(slot)

    async def publish_grid(_: Event[Any] | None = None) -> None:
        for slot in range(1, GRID_COUNT + 1):
            entity = config.get(f"grid{slot}_state_entity", "")
            state = hass.states.get(entity) if entity else None
            value = state.state if state else ("unavailable" if entity else "stateless")
            await publish_state(f"set/grid/{slot}", json.dumps(grid_payload(config, slot, value)))

    async def handle_grid(message: mqtt.ReceiveMessage) -> None:
        if getattr(message, "retain", False):
            return
        suffix = message.topic.removeprefix(f"{topic}/cmd/grid")
        if suffix not in {str(i) for i in range(1, GRID_COUNT + 1)} or message.payload != "press":
            return
        slot = int(suffix)
        if not grid_configured(config, slot) or "buttons" not in layout_payload(config)["pages"]:
            return
        entity = config.get(f"grid{slot}_state_entity", "")
        if entity:
            state = hass.states.get(entity)
            if state and state.state not in {"unknown", "unavailable"}:
                await hass.services.async_call("homeassistant", "toggle", target={"entity_id": entity}, blocking=False)
        else:
            entry.runtime_data.fire_footer_button(FOOTER_BUTTON_COUNT + slot)

    async def publish_all() -> None:
        published.clear()
        # Each publisher can fail or wait independently of configuration and controls.
        await publish_independently(
            publish_panel_configuration, publish_clock, clear_retired_favorites,
            publish_chips, publish_footers, publish_grid, publish_media, publish_media_power, publish_weather,
        )

    async def panel_status(message: mqtt.ReceiveMessage) -> None:
        if message.payload == "online":
            await publish_all()
            await async_request_setup_code(hass, topic)

    async def panel_sync(_: mqtt.ReceiveMessage) -> None:
        await publish_all()

    async_setup_device_link(hass, entry)
    await hass.config_entries.async_forward_entry_setups(entry, _PLATFORMS)
    if entity_id:
        entry.async_on_unload(async_track_state_change_event(hass, [entity_id], publish_media))
    if power_switch:
        entry.async_on_unload(async_track_state_change_event(hass, [power_switch], publish_media_power))
    grid_entities = [config.get(f"grid{i}_state_entity", "") for i in range(1, GRID_COUNT + 1)]
    if any(grid_entities):
        entry.async_on_unload(async_track_state_change_event(hass, [entity for entity in grid_entities if entity], publish_grid))
    for slot in range(1, GRID_COUNT + 1):
        entry.async_on_unload(await mqtt.async_subscribe(hass, f"{topic}/cmd/grid{slot}", handle_grid, 1))
    entry.async_on_unload(async_track_time_interval(hass, publish_clock, timedelta(minutes=1)))
    weather_sources = [entity for entity in [weather_entity, temperature_entity, humidity_entity, pressure_entity, wind_speed_entity, rainfall_entity, irradiance_entity] if entity]
    if weather_sources:
        entry.async_on_unload(async_track_state_change_event(hass, weather_sources, schedule_weather))
    chip_entities = [config.get(chip_sensor_key(slot), "") for slot in range(1, CHIP_COUNT + 1)]
    entry.async_on_unload(async_track_state_change_event(hass, [entity for entity in chip_entities if entity], publish_chips))
    footer_entities = [config.get(footer_state_key(slot), "") for slot in range(1, FOOTER_BUTTON_COUNT + 1)]
    entry.async_on_unload(async_track_state_change_event(hass, [entity for entity in footer_entities if entity], publish_footers))
    for slot in range(1, FOOTER_BUTTON_COUNT + 1):
        entry.async_on_unload(await mqtt.async_subscribe(hass, f"{topic}/cmd/button{slot}", handle_command, 1))
    entry.async_on_unload(await mqtt.async_subscribe(hass, f"{topic}/cmd/media/#", handle_command, 1))
    await async_subscribe_setup_code(hass, entry, topic)
    # The retained status arrives at once, so this also asks a panel that is already online.
    entry.async_on_unload(await mqtt.async_subscribe(hass, f"{topic}/status", panel_status, 1))
    entry.async_on_unload(await mqtt.async_subscribe(hass, f"{topic}/cmd/sync", panel_sync, 1))
    entry.async_on_unload(await mqtt.async_subscribe(hass, f"{topic}/state/device", panel_version, 1))
    entry.async_on_unload(await mqtt.async_subscribe(hass, f"{topic}/state/update", panel_version, 1))
    if update_api_url:
        entry.async_on_unload(
            async_track_time_interval(hass, scheduled_update_check, _UPDATE_CHECK_INTERVAL)
        )
    entry.async_on_unload(entry.add_update_listener(_async_update_listener))
    await publish_all()
    return True


async def async_unload_entry(hass: HomeAssistant, entry: ConfigEntry) -> bool:
    return await hass.config_entries.async_unload_platforms(entry, entry.runtime_data.platforms)


async def async_remove_entry(hass: HomeAssistant, entry: ConfigEntry) -> None:
    await async_remove_setup_code(hass, entry.entry_id)


async def _async_update_listener(hass: HomeAssistant, entry: ConfigEntry) -> None:
    await hass.config_entries.async_reload(entry.entry_id)

async def async_migrate_entry(hass: HomeAssistant, entry: ConfigEntry) -> bool:
    if entry.version == 1:
        data = migrate_configuration({**entry.data, **entry.options})
        hass.config_entries.async_update_entry(entry, data=data, options={}, version=2)
        return True
    return entry.version == 2
