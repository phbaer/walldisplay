DOMAIN = "walldisplay_sync"
CONF_PANEL_TOPIC = "panel_topic"
CONF_PANEL_NAME = "panel_name"
CONF_PANEL_HOSTNAME = "panel_hostname"
CONF_TIME_FORMAT = "time_format"
CONF_MEDIA_ENTITY = "media_entity"
CONF_MEDIA_POWER_SWITCH = "media_power_switch"
CONF_WEATHER_ENTITY = "weather_entity"
CONF_TEMPERATURE_ENTITY = "temperature_entity"
CONF_HUMIDITY_ENTITY = "humidity_entity"
CONF_PRESSURE_ENTITY = "pressure_entity"
CONF_WIND_SPEED_ENTITY = "wind_speed_entity"
CONF_RAINFALL_ENTITY = "rainfall_entity"
CONF_IRRADIANCE_ENTITY = "irradiance_entity"
CONF_DIM_AFTER = "dim_after"
CONF_SCREEN_OFF_AFTER = "screen_off_after"
CONF_DIM_BRIGHTNESS = "dim_brightness"
CONF_UPDATE_API_URL = "update_api_url"
CONF_UPDATE_PREVIEWS = "update_previews"
DEFAULT_UPDATE_API_URL = "https://git.baer.one/api/v1/repos/phbaer/walldisplay/releases?limit=20"
CONF_CHIP_OK_COLOR = "chip_ok_color"
CONF_CHIP_WARN_COLOR = "chip_warn_color"
CONF_CHIP_ALERT_COLOR = "chip_alert_color"
CONF_CHIP_NEUTRAL_COLOR = "chip_neutral_color"
# Panel favourite slots of contract 13, replaced by the player's favourites.
RETIRED_FAVORITE_COUNT = 5
TREND_FORECAST_HOURS = 12  # Hourly forecast values after now on the weather graph.
# Browse requests for this content type and ID open the player's favourites.
FAVORITES_BROWSE_ID = "favorites"
FOOTER_BUTTON_COUNT = 5
CHIP_COUNT = 4
def footer_label_key(slot: int) -> str: return f"footer{slot}_label"
def footer_state_key(slot: int) -> str: return f"footer{slot}_state_entity"
def footer_icon_key(slot: int) -> str: return f"footer{slot}_icon"

def chip_sensor_key(slot: int) -> str: return f"chip{slot}_sensor"
def chip_icon_key(slot: int) -> str: return f"chip{slot}_icon"
def chip_warn_key(slot: int) -> str: return f"chip{slot}_warn_above"
def chip_alert_key(slot: int) -> str: return f"chip{slot}_alert_above"
def chip_warn_below_key(slot: int) -> str: return f"chip{slot}_warn_below"
def chip_alert_below_key(slot: int) -> str: return f"chip{slot}_alert_below"
# Optional limits per chip; an empty value disables that limit.
CHIP_THRESHOLD_KEYS = (chip_alert_key, chip_warn_key, chip_warn_below_key, chip_alert_below_key)


def chip_color(value: float | None, thresholds: tuple[object, object, object, object], colors: dict[str, str]) -> str:
    """Colour a chip reading: alert, then warning, outside its configured limits.

    `thresholds` is (alert_above, warn_above, warn_below, alert_below); a limit
    that is not a number (the empty string) does not apply.
    """
    def crossed(limit: object, above: bool) -> bool:
        if isinstance(limit, bool) or not isinstance(limit, (int, float)): return False
        return reading > limit if above else reading < limit

    alert_above, warn_above, warn_below, alert_below = thresholds
    if value is None: return colors["neutral"]
    reading = value
    if crossed(alert_above, True) or crossed(alert_below, False): return colors["alert"]
    if crossed(warn_above, True) or crossed(warn_below, False): return colors["warn"]
    return colors["ok"]


def retired_favorite_keys(slot: int) -> tuple[str, str, str]:
    """Configuration keys of a contract-13 panel favourite, now ignored."""
    return (f"favorite{slot}_label", f"favorite{slot}_icon", f"favorite{slot}_payload")
