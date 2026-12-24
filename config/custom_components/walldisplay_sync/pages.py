"""Shared page configuration and MQTT payloads, independent of Home Assistant."""
from .symbols import symbol_name

PAGE_NAMES = ("weather", "media", "buttons", "about")
MAX_PAGE_SLOTS = 5
DEFAULT_PAGE_SLOTS = ("weather", "media", "none", "none", "none")
GRID_COUNT = 6


def layout_payload(config):
    pages = [config.get(f"page{slot}", default) for slot, default in enumerate(DEFAULT_PAGE_SLOTS, 1)]
    pages = [page for page in pages if page != "none"]
    default = config.get("default_page", "weather")
    if not pages or any(page not in PAGE_NAMES for page in pages) or len(set(pages)) != len(pages):
        raise ValueError("Choose at least one page, without duplicates")
    if default not in pages:
        raise ValueError("The default page must be enabled")
    titles = {page: config.get(f"{page}_title", page.title()) for page in PAGE_NAMES}
    if any(not isinstance(title, str) or len(title.encode("utf-8")) > 48 for title in titles.values()):
        raise ValueError("Page titles must be at most 48 UTF-8 bytes")
    tab_titles = config.get("tab_titles", False)
    if not isinstance(tab_titles, bool):
        raise ValueError("Tab titles must be true or false")
    return {"pages": pages, "default_page": default, "titles": titles, "tab_titles": tab_titles}


PAGE_LABELS = {"weather": "Weather", "media": "Media", "buttons": "Buttons", "about": "About", "none": "None (slot unused)"}


def grid_configured(config, slot):
    """A buttons-page control shows, and takes presses, with text or a symbol."""
    return bool(config.get(f"grid{slot}_label") or symbol_name(config.get(f"grid{slot}_icon")))


def grid_payload(config, slot, state):
    return {"label": config.get(f"grid{slot}_label", ""), "icon": symbol_name(config.get(f"grid{slot}_icon")),
            "state": state}
