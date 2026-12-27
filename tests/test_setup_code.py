"""The integration keeps the panel's setup code for when the panel is offline."""
import asyncio
import stat
from types import SimpleNamespace
from unittest.mock import AsyncMock, patch

from homeassistant.core import HomeAssistant

from custom_components.walldisplay_sync import setup_code
from custom_components.walldisplay_sync.config_flow import WallDisplayOptionsFlow


def test_setup_code_is_stored_privately_and_shown(tmp_path):
    async def run():
        hass = HomeAssistant(str(tmp_path))
        entry = SimpleNamespace(entry_id="abc", async_on_unload=lambda _unsubscribe: None)
        with patch.object(setup_code.mqtt, "async_subscribe", AsyncMock()) as subscribe:
            await setup_code.async_subscribe_setup_code(hass, entry, "wd/x")
        assert subscribe.await_args.args[1] == "wd/x/state/config/setup_code"
        received = subscribe.await_args.args[2]
        flow = WallDisplayOptionsFlow()
        flow.hass = hass
        with patch.object(WallDisplayOptionsFlow, "config_entry", entry):
            assert (await flow.async_step_setup_code())["step_id"] == "setup_code_missing"
            for payload in ("", "[click](http://x)", b"abcd-efgh-jkmn"):
                await received(SimpleNamespace(payload=payload))
            assert await setup_code.async_load_setup_code(hass, "abc") is None
            await received(SimpleNamespace(payload="abcd-efgh-jk23"))
            result = await flow.async_step_setup_code()
            assert result["step_id"] == "setup_code"
            assert result["description_placeholders"] == {"code": "abcd-efgh-jk23"}
        file = tmp_path / ".storage" / "walldisplay_sync.abc.setup_code"
        assert stat.S_IMODE(file.stat().st_mode) == 0o600
        await setup_code.async_remove_setup_code(hass, "abc")
        assert not file.exists()
    asyncio.run(run())
