# Guition Wall Panel Firmware

Firmware that turns the Guition ESP32-4848S040 (a 4-inch, 480×480 touch panel) into a
wall display for Home Assistant. It connects over MQTT and offers:

- pages for weather, media, buttons, and panel information, chosen from tabs or by swiping;
- a music library with the favourites, albums, and playlists of your media player;
- up to four sensor values in the top bar and five buttons in the footer;
- a screen that dims and turns off by itself;
- signed updates from Home Assistant, with a return to the old version if an update fails;
- an optional WireGuard tunnel for a panel at a remote location.

| Weather | Media | About |
| --- | --- | --- |
| ![Weather page](docs/screenshots/weather-redacted.png) | ![Media playback page](docs/screenshots/media-redacted.png) | ![About page with identifying details redacted](docs/screenshots/about-redacted.png) |

## What you need

- A Guition ESP32-4848S040 with 16 MB flash, and a USB cable that carries data.
- A 2.4 GHz Wi-Fi network. The panel has no 5 GHz radio.
- An MQTT broker that Home Assistant uses, preferably with TLS (`mqtts://`).
- Home Assistant 2025.6 or later.

## Install the firmware

You need the USB cable only once; later updates arrive over Wi-Fi.

1. Download `walldisplay-<version>-factory.bin` from the
   [releases page](https://git.baer.one/phbaer/walldisplay/releases).
2. Install Espressif's `esptool`. On Linux or macOS:

   ```sh
   python3 -m venv esptool-env
   esptool-env/bin/pip install esptool
   ```

3. Connect the panel and write the firmware. Replace `<PORT>` with the panel's serial
   port, for example `/dev/ttyUSB0`, `/dev/ttyACM0`, or `COM3`:

   ```sh
   esptool-env/bin/esptool --chip esp32s3 --port <PORT> write-flash \
     --flash-mode dio --flash-size keep --flash-freq 80m \
     0x0000 walldisplay-<version>-factory.bin
   ```

This also erases any settings the panel had. It restarts and opens its setup network. To build the firmware yourself, see
[Builds, updates, and releases](docs/how-to/build-and-release.md).

## Initial setup

1. Join the panel's own Wi-Fi network with a phone or computer. The panel shows the
   network's name, its password, and a QR code.
2. The setup page opens by itself; if not, open `http://192.168.4.1/`.
3. Write down the **setup code** that the page shows. You need it to change the
   settings later.
4. Choose your Wi-Fi network and enter its password.
5. Give the panel a name, for example "Kitchen". The page shows the **MQTT topic** it
   derives from the name; you need it in Home Assistant.
6. Enter the address of your MQTT broker, for example `mqtts://broker.example:8883`,
   with its user name and password. You can also add this later. A broker with a
   private certificate needs its CA certificate under the advanced settings.
7. Choose **Test connections**, then **Save and restart**.

### Setup code

A configured panel asks for its setup code before it shows or changes any setting.

- The integration keeps the code under **Configure** > **Setup code**, so you can look it
  up while the panel is offline.
- With the blueprint, enable the panel's **Setup Code** and **Show Setup Code** entities
  and press the button while the panel is connected. Home Assistant's history then
  keeps the code.
- Without the code you can only choose **Erase and start over** on the setup page.

### Open the setup page again

The setup network opens:

- on a panel that knows no Wi-Fi network, until it is configured;
- once after a loss of power, if the panel has not reached the MQTT broker within two
  minutes. A restart, a crash, or an update does not open it. It closes when the
  panel reaches the broker, or after 15 minutes without use;
- while the **Setup Access Point** switch in Home Assistant is on, for up to 15
  minutes without use.

### Several Wi-Fi networks

A panel remembers up to five networks and joins the strongest one in range. When it
loses the network, it tries the same one first and then the others, except while
someone uses the setup page. To add a network that is not in range, tick **Save
without testing**.

## Home Assistant

The panel appears as a device of the MQTT integration by itself. To send it the time,
weather, media, and buttons, choose **one** of two ways. Never use both for the same
panel, or everything is sent and carried out twice.

| | Integration `walldisplay_sync` | Blueprint MQTT Sync |
| --- | --- | --- |
| Settings | Forms or YAML, under **Configure** | Automation editor or YAML |
| Buttons without an entity | Send an event; you write the automation | Run the action you choose in the blueprint |
| Wake the display | Press **Wake Panel** from your own automation | Choose triggers in the blueprint |
| Firmware updates | Checks for them and offers them | You enter the update address |
| Music library | With covers | With symbols |
| Setup code | Kept in Home Assistant | On request |

**Integration:** add `https://github.com/phbaer/walldisplay` to HACS as a custom
repository of the type *Integration* and install **WallDisplay Sync**. Without HACS,
unpack `walldisplay_sync.zip` from the
[GitHub releases](https://github.com/phbaer/walldisplay/releases) into Home Assistant's
configuration folder. Restart Home Assistant, then add the integration under
**Settings** > **Devices & services** and enter the panel's MQTT topic.

The integration provides standard entities and events. Buttons without an entity and
wake-up triggers therefore need automations that you create yourself.

**Blueprint:** import [mqtt_sync.yaml](config/blueprints/automation/walldisplay/mqtt_sync.yaml),
create an automation from it, and enter the panel's MQTT topic. If your player serves
its covers through Home Assistant, also set **Home Assistant URL for cover art**.

[Pages, buttons, and display settings](docs/how-to/configure-panel.md) explains what you can
configure, with a complete YAML example for each way.

## Updates

With the integration, Home Assistant checks for new firmware every six hours and shows
an available update under **Settings** > **Repairs**. Confirm it there, or press **Install
Firmware Update** on the panel's device. The panel installs only firmware that the
project signed.

Update the integration or the blueprint together with the firmware, so that both know
the same functions. More about this:

- [What happens during an update](docs/explanation/hardware-and-updates.md#firmware-updates)
- [Install an update without the integration](docs/how-to/build-and-release.md#install-an-update-by-hand)
- [Go back to older firmware](docs/how-to/build-and-release.md#install-older-firmware)

## Security

Use `mqtts://`, give each panel its own MQTT user, and keep the setup code private. The
panel's settings are not encrypted: whoever holds a panel can read its passwords.

- [Security settings](docs/how-to/security-and-signing.md): what to set up.
- [Known limitations](docs/explanation/known-limitations.md): what the panel does not
  protect. Read this before you put a panel at a remote location.

## Documentation

| Document | Contents |
| --- | --- |
| [Pages, buttons, and display settings](docs/how-to/configure-panel.md) | Everything you can configure in Home Assistant. |
| [Networks and WireGuard](docs/how-to/networking.md) | IPv6, DNS, time, and the tunnel for remote panels. |
| [Screenshots](docs/how-to/screenshots.md) | See the panel's screen in Home Assistant. |
| [Security settings and signing](docs/how-to/security-and-signing.md) | MQTT TLS, broker rights, setup page, signing key. |
| [Builds, updates, and releases](docs/how-to/build-and-release.md) | Your own firmware, updates by hand, publishing releases. |
| [MQTT contract](docs/reference/mqtt-contract.md) | All topics, payloads, and entities. |
| [Button and chip symbols](docs/reference/button-symbols.md) | The symbols and their names. |
| [Hardware and updates](docs/explanation/hardware-and-updates.md) | How the panel behaves, and what to check when it does not. |
| [Known limitations](docs/explanation/known-limitations.md) and [threat model](docs/explanation/threat-model.md) | What the panel does not do or protect, and why. |

The [documentation index](docs/README.md) lists every page. To work on the code, start with
[Development](docs/development.md).

## License

[MIT](LICENSE). Weather condition icons derive from
[NSPanel-Easy](https://github.com/edwardtfn/NSPanel-Easy/tree/main/hmi/dev/pics/weather/dark)
(MIT). Other symbols are from Font Awesome Free (icons CC BY 4.0, font SIL OFL 1.1). The
Noto Sans font uses the SIL Open Font License 1.1.
