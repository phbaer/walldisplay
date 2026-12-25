"""Convert Home Assistant artwork to compact JPEGs for WallDisplay panels."""
from __future__ import annotations

import asyncio
from collections import OrderedDict
import hmac
import hashlib
import time
from urllib.parse import urlsplit
import logging
import secrets
from io import BytesIO

from aiohttp import ClientError, web
from PIL import Image, UnidentifiedImageError

from homeassistant.components.http import HomeAssistantView
from homeassistant.core import HomeAssistant
from homeassistant.helpers.aiohttp_client import async_get_clientsession

from .const import DOMAIN

_LOGGER = logging.getLogger(__name__)
# What players serve as covers; fewer decoders see downloaded data.
_IMAGE_FORMATS = ("JPEG", "PNG", "WEBP", "GIF", "BMP")
_DATA_CACHES = "artwork_caches"
_DATA_VIEW = "artwork_view"
_DATA_THUMBNAIL_CACHES = "thumbnail_caches"
_DATA_THUMBNAIL_VIEW = "thumbnail_view"


async def _async_download(hass: HomeAssistant, source: str) -> bytes:
    """Fetch one image with the panel's URL policy and size limit."""
    parsed = urlsplit(source)
    if parsed.scheme not in {"http", "https"} or not parsed.hostname or parsed.username or parsed.password:
        raise ValueError("Artwork must use an HTTP(S) URL without credentials")
    async with asyncio.timeout(15):
        async with async_get_clientsession(hass).get(source) as response:
            response.raise_for_status()
            if response.content_length is not None and response.content_length > MAX_ARTWORK_BYTES:
                raise ValueError("Artwork response too large")
            data = bytearray()
            async for chunk in response.content.iter_chunked(65536):
                if len(data) + len(chunk) > MAX_ARTWORK_BYTES:
                    raise ValueError("Artwork response too large")
                data.extend(chunk)
    return bytes(data)


class ArtworkCache:
    """Cache one normalized JPEG for one panel entry."""

    def __init__(self, hass: HomeAssistant, entry_id: str) -> None:
        self.hass = hass
        self.entry_id = entry_id
        self.token = secrets.token_urlsafe(24)
        self.source = ""
        self.jpeg: bytes | None = None
        self._generation = 0
        self._expires = 0.0

    async def async_update(self, source: str) -> bool:
        # Increment before awaiting: older downloads cannot overwrite newer intent.
        self._generation += 1
        generation = self._generation
        if source == self.source and self.jpeg is not None and time.monotonic() < self._expires:
            return True
        if not source:
            self.source, self.jpeg = "", None
            return False
        try:
            data = await _async_download(self.hass, source)
            jpeg = await self.hass.async_add_executor_job(_jpeg, data)
            if generation != self._generation:
                return False
            self.source, self.jpeg = source, jpeg
            self._expires = time.monotonic() + 60
        except (ClientError, OSError, UnidentifiedImageError, ValueError, Image.DecompressionBombError, asyncio.TimeoutError) as err:
            if generation == self._generation:
                self.source, self.jpeg = "", None
            _LOGGER.debug("Unable to convert panel artwork: %s", type(err).__name__)
            return False
        return True

    def url(self, base_url: str) -> str:
        revision = hashlib.sha256(self.jpeg or b"").hexdigest()[:16]
        return f"{base_url.rstrip('/')}/api/walldisplay_sync/artwork/{self.entry_id}/{self.token}?v={revision}"


MAX_ARTWORK_BYTES = 1024 * 1024
MAX_ARTWORK_PIXELS = 4096 * 4096
# Matches the firmware's largest browser thumbnail (MEDIA_THUMBNAIL_MAX_SIZE).
THUMBNAIL_SIZE = 104
_THUMBNAIL_FOLDERS = 4
_THUMBNAIL_IMAGES = 96


def _jpeg(data: bytes) -> bytes:
    with Image.open(BytesIO(data), formats=_IMAGE_FORMATS) as image:
        if image.width * image.height > MAX_ARTWORK_PIXELS:
            raise ValueError("Artwork dimensions too large")
        # Decode in full first. thumbnail() on a JPEG that is still undecoded asks
        # for scaled decoding, which overflows a buffer in Pillow before 13.0
        # (CVE-2026-112403) when a crafted file ignores the request.
        image = image.convert("RGB")
        image.thumbnail((480, 480))
        output = BytesIO()
        image.save(output, "JPEG", quality=85, optimize=True)
        return output.getvalue()


def _thumbnail(data: bytes) -> bytes:
    """Centre-crop to a square and encode a small baseline JPEG."""
    with Image.open(BytesIO(data), formats=_IMAGE_FORMATS) as image:
        if image.width * image.height > MAX_ARTWORK_PIXELS:
            raise ValueError("Artwork dimensions too large")
        side = min(image.width, image.height)
        left, top = (image.width - side) // 2, (image.height - side) // 2
        square = image.convert("RGB").crop((left, top, left + side, top + side))
        square = square.resize((THUMBNAIL_SIZE, THUMBNAIL_SIZE), Image.Resampling.LANCZOS)
        output = BytesIO()
        square.save(output, "JPEG", quality=80, optimize=True)
        return output.getvalue()


class ThumbnailCache:
    """Serve media-browser thumbnails for the folders a panel recently opened.

    Browse responses carry one base URL per folder revision; the panel appends
    an item's absolute index. Source URLs stay in Home Assistant and are only
    fetched for registered indices, so the view cannot be used to fetch
    arbitrary URLs.
    """

    def __init__(self, hass: HomeAssistant, entry_id: str) -> None:
        self.hass = hass
        self.entry_id = entry_id
        self.token = secrets.token_urlsafe(16)
        self._revisions: dict[str, str] = {}
        self._folders: OrderedDict[str, list[str]] = OrderedDict()
        self._images: OrderedDict[tuple[str, int], bytes] = OrderedDict()

    def register(self, folder: str, sources: list[str]) -> str:
        """Remember a folder's thumbnail sources and return its revision."""
        revision = self._revisions.get(folder)
        if revision is None:
            revision = secrets.token_hex(4)
            self._revisions[folder] = revision
        if self._folders.get(revision) != sources:
            self._images = OrderedDict((key, value) for key, value in self._images.items() if key[0] != revision)
        self._folders[revision] = list(sources)
        self._folders.move_to_end(revision)
        while len(self._folders) > _THUMBNAIL_FOLDERS:
            expired, _ = self._folders.popitem(last=False)
            self._revisions = {key: value for key, value in self._revisions.items() if value != expired}
            self._images = OrderedDict((key, value) for key, value in self._images.items() if key[0] != expired)
        return revision

    def base_url(self, base_url: str, revision: str) -> str:
        return f"{base_url.rstrip('/')}/api/walldisplay_sync/thumbnail/{self.entry_id}/{self.token}/{revision}/"

    async def async_get(self, revision: str, index: int) -> bytes | None:
        sources = self._folders.get(revision)
        if sources is None or not 0 <= index < len(sources) or not sources[index]:
            return None
        key = (revision, index)
        if key in self._images:
            self._images.move_to_end(key)
            return self._images[key]
        try:
            data = await _async_download(self.hass, sources[index])
            jpeg = await self.hass.async_add_executor_job(_thumbnail, data)
        except (ClientError, OSError, UnidentifiedImageError, ValueError, Image.DecompressionBombError, asyncio.TimeoutError) as err:
            _LOGGER.debug("Unable to convert browser thumbnail: %s", type(err).__name__)
            return None
        if self._folders.get(revision) is sources:
            self._images[key] = jpeg
            while len(self._images) > _THUMBNAIL_IMAGES:
                self._images.popitem(last=False)
        return jpeg


class ThumbnailView(HomeAssistantView):
    url = "/api/walldisplay_sync/thumbnail/{entry_id}/{token}/{revision}/{index}"
    name = "api:walldisplay_sync:thumbnail"
    requires_auth = False

    def __init__(self, caches: dict[str, ThumbnailCache]) -> None:
        self._caches = caches

    async def get(self, request: web.Request, entry_id: str, token: str, revision: str, index: str) -> web.Response:
        cache = self._caches.get(entry_id)
        if cache is None or not hmac.compare_digest(cache.token, token) or not index.isdigit() or len(index) > 6:
            raise web.HTTPNotFound()
        jpeg = await cache.async_get(revision, int(index))
        if jpeg is None:
            raise web.HTTPNotFound()
        return web.Response(body=jpeg, content_type="image/jpeg", headers={"Cache-Control": "no-store"})


class ArtworkView(HomeAssistantView):
    url = "/api/walldisplay_sync/artwork/{entry_id}/{token}"
    name = "api:walldisplay_sync:artwork"
    requires_auth = False

    def __init__(self, caches: dict[str, ArtworkCache]) -> None:
        self._caches = caches

    async def get(self, request: web.Request, entry_id: str, token: str) -> web.Response:
        cache = self._caches.get(entry_id)
        if cache is None or not hmac.compare_digest(cache.token, token) or cache.jpeg is None:
            raise web.HTTPNotFound()
        return web.Response(body=cache.jpeg, content_type="image/jpeg", headers={"Cache-Control": "no-store"})


def async_register_cache(hass: HomeAssistant, cache: ArtworkCache) -> None:
    data = hass.data.setdefault(DOMAIN, {})
    caches = data.setdefault(_DATA_CACHES, {})
    caches[cache.entry_id] = cache
    if _DATA_VIEW not in data:
        data[_DATA_VIEW] = ArtworkView(caches)
        hass.http.register_view(data[_DATA_VIEW])


def async_unregister_cache(hass: HomeAssistant, entry_id: str) -> None:
    hass.data.get(DOMAIN, {}).get(_DATA_CACHES, {}).pop(entry_id, None)


def async_register_thumbnails(hass: HomeAssistant, cache: ThumbnailCache) -> None:
    data = hass.data.setdefault(DOMAIN, {})
    caches = data.setdefault(_DATA_THUMBNAIL_CACHES, {})
    caches[cache.entry_id] = cache
    if _DATA_THUMBNAIL_VIEW not in data:
        data[_DATA_THUMBNAIL_VIEW] = ThumbnailView(caches)
        hass.http.register_view(data[_DATA_THUMBNAIL_VIEW])


def async_unregister_thumbnails(hass: HomeAssistant, entry_id: str) -> None:
    hass.data.get(DOMAIN, {}).get(_DATA_THUMBNAIL_CACHES, {}).pop(entry_id, None)
