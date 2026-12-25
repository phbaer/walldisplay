"""Runtime state shared by WallDisplay Sync platforms."""
from __future__ import annotations

import asyncio
import time
from dataclasses import dataclass, field
from typing import Any, Awaitable, Callable

from homeassistant.components import mqtt
from homeassistant.core import HomeAssistant

# An accepted request answers within seconds and an install takes a few minutes.
# After this long without a report, the panel was offline, or it restarted into
# its previous firmware, and the next request must not be refused.
UPDATE_REPORT_TIMEOUT_S = 15 * 60

# Resolves the newest signed release newer than the panel, or None when the
# panel is current. Raises HomeAssistantError when the answer is unknown.
FindUpdate = Callable[[], Awaitable[Any]]


async def async_publish_update(hass: HomeAssistant, runtime: Any, topic: str, manifest_url: str, version: str) -> bool:
    """Request an OTA install of manifest_url unless one is already running.

    Shared by the Repairs flow and the Install Firmware Update button, so both
    refuse duplicate requests while the panel reports queued, checking, or
    installing. Returns False when a request is already running.
    """
    async with runtime.update_lock:
        if runtime.update_running and time.monotonic() - runtime.update_seen < UPDATE_REPORT_TIMEOUT_S:
            return False
        runtime.update_running = True
        runtime.update_seen = time.monotonic()
        runtime.update_target = version
    try:
        await mqtt.async_publish(hass, f"{topic}/cmd/update", manifest_url, 1, False)
    except Exception:
        runtime.update_running = False
        runtime.update_target = ""
        raise
    return True


def panel_device_identifiers(topic: str) -> set[tuple[str, str]]:
    """Return the identity the firmware announces for a panel topic."""
    topic_id = ''.join(chr(b) if (65 <= b <= 90 or 97 <= b <= 122 or 48 <= b <= 57) else '_'
                       for b in topic.encode('utf-8'))
    return {("mqtt", f"walldisplay_{topic_id}_device"[:143])}


@dataclass
class WallDisplayRuntime:
    hass: HomeAssistant
    topic: str
    name: str
    identifier: str
    events: dict[int, Any] = field(default_factory=dict)
    update_lock: asyncio.Lock = field(default_factory=asyncio.Lock)
    update_running: bool = False
    update_target: str = ""
    update_seen: float = 0.0  # Monotonic time of the last request or progress report.
    platforms: list[Any] = field(default_factory=list)
    find_update: FindUpdate | None = None

    @property
    def device_identifiers(self) -> set[tuple[str, str]]:
        """Use the firmware MQTT Discovery identity for the physical panel."""
        return panel_device_identifiers(self.topic)

    def fire_footer_button(self, slot: int) -> None:
        event = self.events.get(slot)
        if event is not None:
            event.press()
