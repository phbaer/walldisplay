"""The diagnostic sensors must not depend on each other."""
import asyncio
from types import SimpleNamespace
from unittest.mock import AsyncMock, patch

from custom_components.walldisplay_sync import sensor


def test_a_disabled_sensor_does_not_stop_the_other(tmp_path):
    """Home Assistant clears hass on a disabled entity and never adds it."""
    async def check():
        entities = []

        def add(new):
            entities.extend(new)
            new[0].hass, new[1].hass = None, SimpleNamespace()

        entry = SimpleNamespace(runtime_data=SimpleNamespace(topic="wd/x", identifier="wd_x"))
        with patch.object(sensor.mqtt, "async_subscribe", AsyncMock(return_value=lambda: None)) as subscribe:
            await sensor.async_setup_entry(None, entry, add)
            subscribe.assert_not_awaited()
            await entities[1].async_added_to_hass()
        assert subscribe.await_args.args[1] == "wd/x/state/config/ap"
    asyncio.run(check())
