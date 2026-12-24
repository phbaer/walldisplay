"""Button symbols the panel can draw, independent of Home Assistant.

The names must match the canonical firmware table in src/ui_symbols.c and
docs/reference/button-symbols.md; tests/test_button_symbols.py checks this.
"""

# The configuration value for "no symbol"; the panel receives an empty name.
NO_SYMBOL = "none"

BUTTON_SYMBOLS = (
    ("light", "Light"),
    ("power", "Power"),
    ("socket", "Socket"),
    ("fan", "Fan"),
    ("heating", "Heating"),
    ("cooling", "Cooling"),
    ("thermometer", "Thermometer"),
    ("water", "Water"),
    ("shower", "Shower"),
    ("bath", "Bath"),
    ("up", "Up / open"),
    ("down", "Down / close"),
    ("stop", "Stop"),
    ("lock", "Lock"),
    ("unlock", "Unlock"),
    ("door", "Door"),
    ("garage", "Garage"),
    ("home", "Home"),
    ("leave", "Leave home"),
    ("alarm", "Alarm"),
    ("bell", "Doorbell"),
    ("camera", "Camera"),
    ("tv", "TV"),
    ("music", "Music"),
    ("speaker", "Speaker"),
    ("play", "Play"),
    ("pause", "Pause"),
    ("movie", "Movie"),
    ("game", "Game"),
    ("scene", "Scene"),
    ("day", "Day"),
    ("night", "Night"),
    ("bed", "Bed"),
    ("sofa", "Sofa"),
    ("kitchen", "Kitchen"),
    ("coffee", "Coffee"),
    ("laundry", "Laundry"),
    ("cleaning", "Cleaning"),
    ("vacuum", "Robot vacuum"),
    ("plant", "Plant"),
    ("garden", "Garden"),
    ("car", "Car"),
    ("charging", "Charging"),
    ("energy", "Energy"),
    ("wifi", "Wi-Fi"),
    ("clock", "Clock"),
    ("star", "Star"),
    ("heart", "Heart"),
    ("baby", "Baby"),
    ("pet", "Pet"),
    ("gauge", "Gauge / pressure"),
    ("battery", "Battery"),
    ("rain", "Rain"),
    ("air", "Air quality"),
    ("weight", "Weight"),
)

SYMBOL_NAMES = frozenset(name for name, _ in BUTTON_SYMBOLS)

# Header chips can take their symbol from the sensor's device class.
AUTO_SYMBOL = "auto"

# Sensor device classes (homeassistant.components.sensor.SensorDeviceClass
# values) and the symbol a chip shows for them with AUTO_SYMBOL. A device class
# that is missing here shows no symbol.
DEVICE_CLASS_SYMBOLS = {
    "temperature": "thermometer",
    "humidity": "water", "moisture": "water", "water": "water", "volume_flow_rate": "water",
    "power": "energy", "apparent_power": "energy", "reactive_power": "energy", "power_factor": "energy",
    "energy": "energy", "energy_storage": "energy", "voltage": "energy", "current": "energy", "frequency": "energy",
    "battery": "battery",
    "pressure": "gauge", "atmospheric_pressure": "gauge", "speed": "gauge",
    "illuminance": "day", "irradiance": "day",
    "aqi": "air", "carbon_dioxide": "air", "carbon_monoxide": "air", "nitrogen_dioxide": "air",
    "nitrogen_monoxide": "air", "nitrous_oxide": "air", "ozone": "air", "pm1": "air", "pm10": "air",
    "pm25": "air", "sulphur_dioxide": "air", "volatile_organic_compounds": "air",
    "volatile_organic_compounds_parts": "air",
    "precipitation": "rain", "precipitation_intensity": "rain",
    "wind_speed": "fan",
    "gas": "heating",
    "weight": "weight",
    "signal_strength": "wifi", "data_rate": "wifi",
    "duration": "clock",
    "sound_pressure": "speaker",
}


def symbol_options():
    """Dropdown options for forms: no symbol first, then every symbol by label."""
    return [{"value": NO_SYMBOL, "label": "No symbol"},
            *({"value": name, "label": label} for name, label in BUTTON_SYMBOLS)]


def chip_symbol_options():
    """Chip dropdown options: the sensor-type default first, then as for buttons."""
    return [{"value": AUTO_SYMBOL, "label": "From sensor type"}, *symbol_options()]


def valid_chip_symbol(value) -> str:
    """Normalize a configured chip symbol; a missing value follows the sensor type."""
    if value is None or value == AUTO_SYMBOL:
        return AUTO_SYMBOL
    return valid_symbol(value)


def chip_symbol(value, device_class) -> str:
    """The name a chip shows: the configured symbol, or one for the device class."""
    if value is None or value == AUTO_SYMBOL:
        return DEVICE_CLASS_SYMBOLS.get(device_class, "") if isinstance(device_class, str) else ""
    return symbol_name(value)


def symbol_name(value) -> str:
    """The name to send to the panel: empty for no symbol or an unknown value."""
    return value if isinstance(value, str) and value in SYMBOL_NAMES else ""


def valid_symbol(value) -> str:
    """Normalize a configured symbol; empty means no symbol."""
    if value in ("", None, NO_SYMBOL):
        return NO_SYMBOL
    if value not in SYMBOL_NAMES:
        raise ValueError(f"Unknown button symbol: {value}")
    return value
