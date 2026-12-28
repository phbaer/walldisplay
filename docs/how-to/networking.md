# Networks and WireGuard

For most panels the [initial setup](../../README.md#initial-setup) is enough. This page
is for networks with IPv6, a firewall, or several locations.

## What the panel needs to reach

| Destination | Purpose |
| --- | --- |
| The MQTT broker | Everything the panel shows and controls. |
| Home Assistant over HTTP(S) | Covers in the media page and library. |
| The release server over HTTPS | Firmware updates. |
| NTP, UDP port 123 | The time for the WireGuard tunnel; only needed for that. |

Home Assistant connects to the panel on port 8080 only for [screenshots](screenshots.md).

## IPv4 and IPv6

The panel works with IPv4, IPv6, or both. With both it prefers IPv4 and tries IPv6 when
that fails.

- **IPv6 only:** the router must announce a prefix (SLAAC) and a DNS server (RDNSS).
  DHCPv6 is not supported.
- An IPv6 address in the broker address needs brackets:
  `mqtts://[fd12:3456:789a::10]:8883`. With TLS, prefer a name that matches the
  certificate.
- The setup network of the panel always uses IPv4.
- The panel does not announce its hostname over mDNS. Add it to your DNS server if you
  want to reach the panel by name.

## DNS

The panel asks the DNS servers that the router announces, up to two, and keeps the
first IPv4 server from DHCP as a backup. If connections take about seven seconds
longer than usual, check whether an announced DNS server does not answer.

## Time

The panel sets its clock over NTP every hour. It asks the server that DHCP announces
(option 42) first, then `2.pool.ntp.org`. The About page shows the time in UTC, the server
that answered, and when. Only the WireGuard tunnel needs this clock; the time in the top
bar comes from Home Assistant.

## WireGuard tunnel

A panel at a remote location can reach Home Assistant through your WireGuard server.
Whoever holds such a panel can read its keys and passwords, so read the
[known limitations](../explanation/known-limitations.md#a-panel-at-a-remote-location)
first.

1. Create a client for the panel on the WireGuard server and export its file. Give
   every panel its own client, and let it reach only Home Assistant and the broker.
2. Open the panel's [setup page](../../README.md#open-the-setup-page-again) and its
   **WireGuard tunnel** section. Paste the file or choose it.
3. Choose **Save and restart**, then look at the **WireGuard** section of the About
   page. It shows the state of the tunnel, the panel's address in it, the server, and
   the last handshake.

Each Wi-Fi network has its own choice whether to use the tunnel, for example at the
remote location but not at home. On a network that uses it, the setup page tests only
the Wi-Fi network, because the broker may be out of reach until the restart. To change
other settings, leave the tunnel field blank; the saved tunnel stays. Tick
**Remove the saved tunnel** to go without one.

What to know:

- **Networks in the tunnel:** those in `AllowedIPs`, up to four. `0.0.0.0/0` means
  everything. The panel's own Wi-Fi network is always reached directly.
- **While the tunnel is down** the panel tries the direct route. Use `mqtts://`, so that
  it never sends the MQTT password unencrypted.
- **DNS:** the server in the file's `DNS` line is asked first while the tunnel is up.
- **Recovery:** the panel rebuilds a silent tunnel by itself, after 20 seconds at the
  earliest and then at growing intervals up to about five minutes.
- **Screenshots:** Home Assistant must be able to reach the panel's address in the
  tunnel.
- **Not supported:** IPv6, more than one `[Peer]`, and the options `MTU` and
  `PersistentKeepalive`, which are ignored.

If the tunnel does not come up, check that the panel has the time (About page), that UDP
to the server is open, and that no other device uses the same client.
