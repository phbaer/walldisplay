"""Keep the panel's setup code in Home Assistant, for when the panel is offline.

The code is in its own private storage file, not in the entry's options, which
the YAML export shows, and not in an entity, whose history would keep it.
"""
from __future__ import annotations

import re

from homeassistant.components import mqtt
from homeassistant.helpers.storage import Store

_CODE = re.compile(r"[a-z2-9]{4}-[a-z2-9]{4}-[a-z2-9]{4}")


def _store(hass, entry_id: str) -> Store:
    return Store(hass, 1, f"walldisplay_sync.{entry_id}.setup_code", private=True)


async def async_load_setup_code(hass, entry_id: str) -> str | None:
    """Return the last code the panel sent, or None."""
    return ((await _store(hass, entry_id).async_load()) or {}).get("code")


async def async_remove_setup_code(hass, entry_id: str) -> None:
    await _store(hass, entry_id).async_remove()


async def async_request_setup_code(hass, topic: str) -> None:
    """Ask the panel for its code. Firmware without a setup code does not answer."""
    await mqtt.async_publish(hass, f"{topic}/cmd/config/setup_code", "request", 1, False)


async def async_subscribe_setup_code(hass, entry, topic: str) -> None:
    async def received(message: mqtt.ReceiveMessage) -> None:
        if not isinstance(message.payload, str) or not _CODE.fullmatch(message.payload):
            return
        if await async_load_setup_code(hass, entry.entry_id) != message.payload:
            await _store(hass, entry.entry_id).async_save({"code": message.payload})

    entry.async_on_unload(await mqtt.async_subscribe(hass, f"{topic}/state/config/setup_code", received, 1))
