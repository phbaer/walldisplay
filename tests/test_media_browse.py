"""Media browser wire format, blueprint parity and thumbnail cache checks."""
import asyncio
from io import BytesIO
import json
import re
from pathlib import Path
from types import SimpleNamespace
import unittest
from unittest.mock import AsyncMock, patch

from homeassistant.core import HomeAssistant  # noqa: F401 - Initialize HA validation before other imports.
from jinja2 import Environment
from PIL import Image
import yaml

from custom_components.walldisplay_sync import _browse_items, _favorites_folder, _without_favorites
from custom_components.walldisplay_sync.browse_index import letter_index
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
        environment.filters["regex_findall"] = lambda value, find: re.findall(find, value)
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
        environment.filters["regex_findall"] = lambda value, find: re.findall(find, value)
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


ALBUMS = ["101", "12", "The 13th Floor", "Abbey Road", "Ágætis byrjun", "Animals", "Back to Bedlam", "The Bends",
          "Call Off the Search", "Dance With Somebody", "Échame la culpa", "Echoes", "Für Elise", "Gold", "Home",
          "The Joshua Tree", "Ænima", "Öl", "Sacred Arias", "Zombie Influx", "Жар", "大野"]
ALBUMS.insert(6, ALBUMS.pop(16))  # Ænima sorts with A.
# Lyrion lists people under their surname and bands under their first word.
ARTISTS = ["10cc", "2raumwohnung", "Douglas Adams", "Alle Farben", "Johann Sebastian Bach", "The Beatles", "Phil Collins",
           "Coldplay", "Ludovico Einaudi", "Evanescence", "A Fine Frenzy", "Peter Gabriel", "Michael Jackson", "Juli",
           "Kings of Leon", "Amy Macdonald", "Nox Arcana", "Queen", "Robbie Williams", "Amy Winehouse", "Rob Zombie"]
TRACKS = ["Alles Gute", "Popstar", "Samurai", "Coconut Island", "Johnny 1", "Frenzy", "Spiders", "Evil", "Fade to Black",
          "Under Pressure", "Bad", "Zebra", "Creep", "Yesterday", "Angels", "One", "Help", "Wonderwall", "Clocks", "Dreams"]


def folder(titles, kind="album"):
    return {"title": "Folder", "children_media_class": kind, "children": [
        {"title": title, "media_content_type": kind, "media_content_id": str(number), "media_class": kind,
         "can_expand": True, "can_play": True} for number, title in enumerate(titles)]}


class LetterIndexTests(unittest.TestCase):
    def render(self, titles, request):
        environment = Environment()
        environment.filters["int"] = lambda value, default=0: int(value) if str(value).lstrip("-").isdigit() else default
        environment.filters["bool"] = bool
        environment.filters["regex_findall"] = lambda value, find: re.findall(find, value)
        return json.loads(environment.from_string(browse_payload_template()).render(
            media_browse_response={"media_player.lms": folder(titles)}, media_entity="media_player.lms",
            browse_request=request))

    def names(self, titles):
        return {label: titles[position] for label, position in letter_index(titles)}

    def test_albums_ignore_articles_and_accents(self):
        starts = self.names(ALBUMS)
        self.assertEqual(starts["#"], "101")
        self.assertEqual(starts["A"], "Abbey Road")
        self.assertEqual(starts["B"], "Back to Bedlam")
        self.assertEqual(starts["E"], "Échame la culpa")
        self.assertEqual(starts["J"], "The Joshua Tree")
        self.assertEqual(starts["O"], "Öl")
        self.assertEqual(starts["…"], "Жар")
        self.assertNotIn("T", starts)

    def test_artists_sorted_by_surname(self):
        starts = self.names(ARTISTS)
        self.assertEqual(starts["B"], "Johann Sebastian Bach")
        self.assertEqual(starts["G"], "Peter Gabriel")
        self.assertEqual(starts["J"], "Michael Jackson")
        self.assertEqual(starts["W"], "Robbie Williams")
        self.assertEqual(starts["Z"], "Rob Zombie")

    def test_no_index_for_unsorted_short_or_single_letter_folders(self):
        self.assertEqual(letter_index(TRACKS), [])
        self.assertEqual(letter_index(ALBUMS[:19]), [])
        self.assertEqual(letter_index([f"Rivus mix {number}" for number in range(30)]), [])
        self.assertEqual(letter_index([]), [])

    def test_index_is_sent_only_on_request(self):
        for request in ({"offset": 0}, {"offset": 0, "index": False}, {"offset": 0, "index": "yes"}):
            self.assertNotIn("index", self.render(ALBUMS, request))
        self.assertNotIn("index", _browse_items(folder(ALBUMS), 0)[0])

    def test_blueprint_matches_integration(self):
        long_list = [f"{letter}{number:02} title" for letter in "ABCDEFGHIJKLMNOPQRSTUVWXYZ" for number in range(38)]
        for titles in (ALBUMS, ARTISTS, TRACKS, ALBUMS[:19], ["?!"] * 10 + ["Beta"] * 10, long_list):
            rendered = self.render(titles, {"offset": 8, "index": True})
            expected = _browse_items(folder(titles), 8, True)[0]
            self.assertEqual(rendered, expected)
            self.assertLess(len(json.dumps(expected, ensure_ascii=False).encode()), 1800)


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
