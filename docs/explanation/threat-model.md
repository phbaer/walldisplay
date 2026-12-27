# Threat model

Status: accepted for 1.3.0; the setup access decision was replaced for 1.4.0
(implemented, not released). That decision was checked against the code and tried
on a panel on 2026-12-27; the rest was checked on 2026-11-18. This
document records what the firmware protects, from whom, and which risks are
accepted. The [security configuration guide](../how-to/security-and-signing.md)
gives the settings; this document explains why they are the way they are. The
[known limitations](known-limitations.md) sum up what that means for users.

## Assets

- **Panel control:** commands on `<base>/cmd/...` (page, sync, reboot, OTA,
  screenshots, configuration).
- **Stored credentials:** the passwords of the known Wi-Fi networks, the setup code, MQTT username and password, the
  screenshot token, the custom MQTT CA, and the WireGuard keys in runtime NVS.
- **Firmware trust:** the RSA-3072 signing key (kept outside the repository) and
  the signed-image check that enforces it.
- **Display content:** what the panel shows, including the setup AP password
  while the AP is active.

## Actors considered

| Actor | Capability assumed |
| --- | --- |
| Neighbour or passer-by | Within Wi-Fi range; can see the display and probe the AP. |
| Station-network client | On the same Wi-Fi as the panel, not trusted. |
| MQTT publisher | Any client that can publish to the broker. |
| Physical attacker | Can read or modify flash with the device in hand. |
| Upstream release host | Could serve a wrong manifest or image. |

Physical flash access, hardware Secure Boot, and flash encryption are out of
scope; the firmware does not enable them (see the security guide).

## Setup access point decision

Decided on 2026-12-27 by the maintainer. It replaces the decision for 1.3.0, in
which the password on the display was the only access control: anyone in front of
a panel whose AP was on could then reconfigure it.

- **A configured panel needs its setup code.** The code is random (12 symbols from
  a 31-symbol alphabet, about 59 bits), is created on the first start, and is
  shown on the setup page only until the first Wi-Fi network is saved. Until the
  code is entered, the page shows no setting, not even a network name.
- **The AP opens by itself only after a loss of power,** once, and only when the
  panel does not reach its broker within two minutes. Home Assistant can also
  open it. The setup code is needed in both cases.
- **The AP password on the display limits who can talk to the page.** It is new
  for each boot. The portal answers only AP clients; others receive `403`.
- **Erasing needs no code.** It is the way back for an owner who lost the code,
  and it removes every secret first.
- **Home Assistant keeps a copy of the code,** because it is needed when the
  panel is offline.

### Accepted risks

- Anyone who can cut the power and stand in front of the panel can erase it. They
  gain no secret by that.
- During a Wi-Fi or broker outage, every panel that was without power opens its
  setup network.
- Someone with the panel in hand can read the settings, and the code, from flash.
- The code passes through the MQTT broker, not retained. An MQTT client that may
  publish to `cmd/config/setup_code` and read the answer can get it. The broker
  ACL and `mqtts://` are the controls.
- The page is plain HTTP inside the AP. A phone that joins with WPA3 is protected
  from others who read the password on the display. With WPA2, someone who
  records the connection from its start can decrypt it, including the setup code.
- A panel configured with an earlier release that is not connected to MQTT never shows the
  code it creates. It has to be erased.

### Alternatives considered

- **The password on the display alone** (the earlier decision): no protection
  against anyone in front of the panel.
- **A button on the About page to open the setup network:** it would work without
  cutting the power, but anyone could open it.
- **Encrypting the settings with a key in the chip:** see the accepted
  risks below.

## Other controls

- A stolen panel gives away its WireGuard key, and with it the access its client
  has on the server. Use one client per panel, limit it to Home Assistant and the
  broker, and remove it on the server when a panel is lost.
- MQTT commands from retained messages are rejected (see the security guide).
- The setup page reuses the stored MQTT password only for the same broker URI,
  username, and CA. Whoever has the setup code can still add a network or tunnel
  that leads elsewhere; with `mqtts://`, the broker's certificate then protects
  the password.
- OTA images must carry a valid RSA-3072 signature from the trusted key and
  match the manifest hash and size. An unsigned build rejects update requests.
- A panel refuses signed firmware older than its own. It compares the version
  inside the signed image, so a manipulated manifest cannot hide an old release.
  A request can set `allow_downgrade`. The check therefore stops accidents and a
  compromised release host, but not someone who may publish to `cmd/update`;
  restrict that topic with broker ACLs.
- The integration offers signed pull request previews only where the user turned
  them on.
- Screenshot tokens are compared in constant time and never echoed.

## Accepted risks

- Everyone who can push a branch to the Forgejo repository can use the signing
  key through a workflow, because it is a repository secret. Accepted on
  2026-12-25 because only the maintainer can push, as stated by the maintainer;
  the server's access settings were not checked. Before anyone else gets write
  access, move signing to a separate repository.
- **Stored settings are not encrypted.** Accepted by the maintainer on 2026-12-27.
  ESP-IDF can derive the key from the ESP32-S3's HMAC unit, whose key software can
  use but not read. That stops someone who only copies the flash. Someone who can
  flash their own firmware over USB could still have the chip decrypt it, unless
  Secure Boot is enabled too. Both burn keys into the chip, and the maintainer ruled
  out steps that cannot be undone. A key hidden in the firmware was rejected as
  well: the firmware and its source are public. The controls are a separate
  WireGuard client and MQTT user for each panel, with narrow rights.

## Open items

- Hardware evidence for the setup AP rows is pending; see
  [IPv6 implementation and acceptance notes](../plans/ipv6.md) and
  [SoftAP provisioning acceptance](../acceptance/softap-provisioning.md).
- Tried on a panel on 2026-12-27: the setup network opened about two minutes after
  the power returned and stayed closed after a restart; the setup code, a second
  network, and the tunnel worked. Still to be tried: the choice between two known
  networks in range, the closing of the setup network when MQTT returns, and which
  phones join with WPA3.
