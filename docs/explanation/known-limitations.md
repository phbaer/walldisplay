# Known limitations

Status: checked against the code on 2026-12-27 for release 1.4.0. This page lists
what the panel does not do or protect. The reasons behind the security decisions
are in the [threat model](threat-model.md).

## A panel at a remote location

With the [WireGuard tunnel](../../README.md#wireguard-tunnel) a panel can show and
control Home Assistant from another place, such as a second home or a workshop.
Whoever holds that panel can read its stored settings:

- **The settings are not encrypted.** Someone with the panel, a USB cable, and
  common tools can read the Wi-Fi passwords, the MQTT login, the WireGuard key, and
  the setup code. The setup code protects the setup page only.
- **Hiding the key in the firmware would not help.** The firmware and its source
  are public, so the key could be found there too. Real protection needs a key
  burned into the chip, which cannot be undone; this project does not do that.

So limit what a lost panel gives away:

1. Give each panel its own WireGuard client, and let the server pass that client
   only to Home Assistant and the MQTT broker.
2. Give each panel its own MQTT user, limited to the panel's topics
   ([ACL example](../../config/mosquitto-acl.example)).
3. Connect it to a guest Wi-Fi network rather than your main one, if you can.
4. When a panel is lost, remove its WireGuard client and MQTT user and change the
   password of every Wi-Fi network it knew.

Also expect the following:

- The tunnel carries IPv4 only.
- Home Assistant does not show the state of the tunnel, only whether the panel is
  online. The About page on the panel shows it.
- If the panel cannot join any network it knows, someone has to visit it: cut its
  power, wait two minutes, and enter the setup code on the setup page.

## Security

- Anyone who can cut the power can erase a panel through its setup page. They
  learn no secret by that.
- The setup page uses plain HTTP inside the panel's own Wi-Fi network, and sends no
  headers against embedding in other pages. With a phone that supports only
  WPA2, someone who knows the network's password and records the connection from
  its start can read what is sent.
- The setup code passes through the MQTT broker when Home Assistant asks for it.
  Home Assistant's backups contain it, and with the blueprint its history does too.
- Screenshots, when turned on, are served over plain HTTP. Others on the same
  network could read the picture and the access token.
- Everyone who can push to the project's repository can use the key that signs
  the firmware.

## Operation

- After a crash the panel reports only the reason for the restart. It keeps no
  crash dump.
- A firmware update through the tunnel can take several minutes: 2.8 MB took about
  five on a test panel. The panel is offline in Home Assistant until it is done.
- The recovery after a Wi-Fi loss with the tunnel on, and the choice between two
  known networks in range, have not been tested on a panel.

## Maintenance

- No tool reports new versions or security fixes for the firmware's libraries,
  such as LVGL and the WireGuard library. They have to be checked by hand before a
  release.
- Releases contain no list of the libraries used (SBOM).
- The repository has no `SECURITY.md` that says how to report a vulnerability.
- The blueprint and the integration implement the same behaviour twice, so every
  change is needed in both.
- Two functions have grown too large to change safely: `async_setup_entry` in the
  integration and `app_config_set_portal_config` in the firmware.
- Decisions are recorded in the threat model and the implementation notes, not as
  separate decision records.
