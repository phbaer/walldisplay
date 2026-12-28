# Hardware and updates

How the panel behaves, and what to check when something does not work.

## Hardware

The firmware supports only the Guition ESP32-4848S040: ESP32-S3, 16 MB flash, 8 MB PSRAM,
a 480×480 display (ST7701), and touch (GT911). Relays on some versions of the board are
not used.

## Wi-Fi reception

The panel uses only 2.4 GHz and already sends with the highest power the chip allows. A
weak connection shows as lost MQTT connections and failed updates. The About page
and the **Wi-Fi Signal** entity give the signal strength: better than -67 dBm is good, below
-75 dBm is weak. A closer access point or a less crowded channel helps.

## Firmware updates

1. The panel downloads the release's manifest over HTTPS and refuses firmware
   [older than its own](../how-to/build-and-release.md#install-older-firmware).
2. It shows **Firmware update** with a progress bar while it downloads. Home Assistant can
   report the panel as offline during this time. If the display cannot run slowly enough
   for the download, it stays dark until the end.
3. It checks the size, the checksum, and the signature, and restarts.
4. The new firmware has two minutes to reach the MQTT broker. If it does not, the panel
   restarts with the previous version. All settings are kept.

### When an update does not work

| What you see | What to do |
| --- | --- |
| No update offered | Check **Configure** > **Firmware updates**: the address must return the release list. Press **Install Firmware Update** to check at once and see the error. |
| `Update request has no complete manifest URL` | The address was incomplete, for example only `https://`. |
| `Unable to download update manifest` | The panel cannot reach the release server. Check DNS, firewall, and reception. |
| `OTA requires a signed-app verification build` | The panel runs unsigned firmware. Flash a release [over USB](../../README.md#install-the-firmware). |
| `Firmware download or verification failed` | Try again; check the reception. Firmware signed with another key also ends here. |
| `An update is already in progress` | Wait for it to finish. |
| The old version is back after the restart | The new version did not reach the broker within two minutes. Check the broker and try again. |
