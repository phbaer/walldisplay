"""Media browser wire format, blueprint parity and thumbnail cache checks."""
import asyncio
from io import BytesIO
import json
from pathlib import Path
from types import SimpleNamespace
import unittest
from unittest.mock import AsyncMock, patch

from homeassistant.core import HomeAssistant  # noqa: F401 - Initialize HA validation before other imports.
from jinja2 import Environment
from PIL import Image
import yaml

from custom_components.walldisplay_sync import _browse_items, _favorites_folder, _without_favorites
from custom_components.walldisplay_sync.artwork import THUMBNAIL_SIZE, ThumbnailCache, _thumbnail

ROOT = Path(__file__).resolve().parents[1]

TREE = {
    "title": "Albums",
    "children_media_class": "album",
    "children": [
        {"title": "Automatic for the People", "media_content_type": "album", "media_content_id": "1",
         "media_class": "album", "can_expand": True, "can_play": True, "thumbnail": "/api/media_player_proxy/a"},
        {"title": "Losing My Religion", "media_content_type": "track", "media_content_id": "2",
         "media_class": "track", "can_expand": False, "can_play": True},
        {"title": "Odd", "media_content_type": "music", "media_content_id": "3",
         "media_class": "x" * 30, "can_expand": True, "can_play": False},
    ],
}


class InputLoader(yaml.SafeLoader):
    pass


InputLoader.add_constructor("!input", lambda loader, node: ("input", loader.construct_scalar(node)))


def browse_payload_template():
    blueprint = yaml.load((ROOT / "config/blueprints/automation/walldisplay/mqtt_sync.yaml").read_text(), Loader=InputLoader)
    pending = [blueprint["actions"]]
    while pending:
        value = pending.pop()
        if isinstance(value, dict):
            data = value.get("data")
            if value.get("action") == "mqtt.publish" and isinstance(data, dict) \
                    and data.get("topic", "").endswith("/set/media/browse") and "media_browse_response" in data.get("payload", ""):
                return data["payload"]
            pending.extend(value.values())
        elif isinstance(value, list):
            pending.extend(value)
    raise AssertionError("browse payload template not found")


class BrowseFormatTests(unittest.TestCase):
    def test_media_classes_and_thumbnail_sources(self):
        payload, sources = _browse_items(TREE, 0)
        self.assertEqual(payload["children_media_class"], "album")
        self.assertEqual([item.get("media_class") for item in payload["items"]], ["album", "track", None])
        self.assertEqual(sources, ["/api/media_player_proxy/a", "", ""])
        self.assertNotIn("thumbnail", payload["items"][0])

    def test_blueprint_matches_integration_without_thumbnails(self):
        environment = Environment()
        environment.filters["bool"] = bool
        environment.filters["int"] = lambda value, default=0: int(value) if str(value).lstrip("-").isdigit() else default
        rendered = environment.from_string(browse_payload_template()).render(
            media_browse_response={"media_player.lms": TREE}, media_entity="media_player.lms",
            browse_request={"offset": 0})
        expected, _ = _browse_items(TREE, 0)
        self.assertEqual(json.loads(rendered), expected)


ROOT_TREE = {
    "title": "Music Library",
    "children": [
        {"title": "Favorites", "media_content_type": "favorites", "media_content_id": "favorites",
         "can_expand": True, "can_play": False},
        {"title": "Artists", "media_content_type": "artists", "media_content_id": "artists",
         "can_expand": True, "can_play": True},
    ],
}


def favorites_folder_template():
    blueprint = yaml.load((ROOT / "config/blueprints/automation/walldisplay/mqtt_sync.yaml").read_text(), Loader=InputLoader)
    pending = [blueprint["actions"]]
    while pending:
        value = pending.pop()
        if isinstance(value, dict):
            if isinstance(value.get("variables"), dict) and "favorites_folder" in value["variables"]:
                return value["variables"]["favorites_folder"]
            pending.extend(value.values())
        elif isinstance(value, list):
            pending.extend(value)
    raise AssertionError("favourites folder template not found")


class FavoritesTests(unittest.TestCase):
    def render(self, request, tree):
        environment = Environment()
        environment.filters["bool"] = bool
        environment.filters["int"] = lambda value, default=0: int(value) if str(value).lstrip("-").isdigit() else default
        return json.loads(environment.from_string(browse_payload_template()).render(
            media_browse_response={"media_player.lms": tree}, media_entity="media_player.lms", browse_request=request))

    def test_root_hides_favourites_in_both_paths(self):
        expected, _ = _browse_items(_without_favorites(ROOT_TREE), 0)
        self.assertEqual([item["title"] for item in expected["items"]], ["Artists"])
        self.assertEqual(self.render({"offset": 0}, ROOT_TREE), expected)

    def test_folders_below_the_root_keep_favourites(self):
        rendered = self.render({"offset": 0, "media_content_type": "apps", "media_content_id": "x"}, ROOT_TREE)
        self.assertEqual(rendered["total"], 2)

    def test_favourites_folder_is_found_in_both_paths(self):
        self.assertEqual(_favorites_folder(ROOT_TREE)["media_content_id"], "favorites")
        self.assertIsNone(_favorites_folder({"children": ROOT_TREE["children"][1:]}))
        environment = Environment()
        template = environment.from_string(favorites_folder_template())
        found = template.render(favorites_root={"media_player.lms": ROOT_TREE}, media_entity="media_player.lms").strip()
        self.assertIn("'media_content_id': 'favorites'", found)
        missing = template.render(favorites_root={"media_player.lms": {"children": []}}, media_entity="media_player.lms").strip()
        self.assertEqual(missing, "{}")


def jpeg(width, height):
    output = BytesIO()
    Image.new("RGB", (width, height), (200, 30, 30)).save(output, "JPEG")
    return output.getvalue()


class ThumbnailCacheTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.hass = SimpleNamespace(async_add_executor_job=AsyncMock(side_effect=lambda f, data: f(data)))
        self.cache = ThumbnailCache(self.hass, "panel")

    def test_thumbnail_is_square_baseline_jpeg(self):
        with Image.open(BytesIO(_thumbnail(jpeg(300, 120)))) as image:
            self.assertEqual(image.size, (THUMBNAIL_SIZE, THUMBNAIL_SIZE))
            self.assertEqual(image.format, "JPEG")
            self.assertFalse(image.info.get("progressive", False))

    def test_revisions_are_stable_and_bounded(self):
        first = self.cache.register("a", ["http://ha/1"])
        self.assertEqual(self.cache.register("a", ["http://ha/1", "http://ha/2"]), first)
        for folder in "bcde":
            self.cache.register(folder, ["http://ha/x"])
        self.assertNotEqual(self.cache.register("a", ["http://ha/1"]), first)
        self.assertTrue(self.cache.base_url("http://ha:8123/", first).startswith("http://ha:8123/api/walldisplay_sync/thumbnail/panel/"))

    async def test_only_registered_indices_are_fetched_and_cached(self):
        revision = self.cache.register("a", ["http://ha/1", ""])
        download = AsyncMock(return_value=jpeg(64, 64))
        with patch("custom_components.walldisplay_sync.artwork._async_download", download):
            self.assertIsNotNone(await self.cache.async_get(revision, 0))
            self.assertIsNotNone(await self.cache.async_get(revision, 0))
            self.assertIsNone(await self.cache.async_get(revision, 1))
            self.assertIsNone(await self.cache.async_get(revision, 5))
            self.assertIsNone(await self.cache.async_get("unknown", 0))
        download.assert_awaited_once_with(self.hass, "http://ha/1")

    async def test_failed_download_is_not_cached(self):
        revision = self.cache.register("a", ["http://ha/1"])
        with patch("custom_components.walldisplay_sync.artwork._async_download",
                   AsyncMock(side_effect=[asyncio.TimeoutError(), jpeg(32, 32)])):
            self.assertIsNone(await self.cache.async_get(revision, 0))
            self.assertIsNotNone(await self.cache.async_get(revision, 0))


if __name__ == "__main__":
    unittest.main()
