# Optional WireGuard tunnel

Status: **implemented** for 1.4.0, not released. The [README](../../README.md#wireguard-tunnel) describes its use.

## Design

- The user pastes the server's client file on the setup page. The alternative, a
  key made on the panel, never exposes the private key but needs manual work on
  the server, and common servers export complete files.
- The keys are stored in NVS like the Wi-Fi password. They are never shown again,
  logged, or sent over MQTT.
- `AllowedIPs` decides what uses the tunnel. lwIP routes only by the subnets of its
  interfaces, so `tunnel.c` wraps ESP-IDF's route hook, which lwIP asks before it
  takes the default route. The local network and replies from the setup page
  therefore stay direct.
- The tunnel's packets go straight to the Wi-Fi interface and are not routed.
- While the tunnel is down its networks are reached directly. A "tunnel only" mode
  is not offered; TLS protects the MQTT password on the direct route.
- The state is shown on the About page only. Publishing it to Home Assistant needs a
  new MQTT contract version, for both the blueprint and the integration.

## Library

[droscy/esp_wireguard](https://github.com/droscy/esp_wireguard) 0.4.9, commit
`d28ada5` (BSD-3-Clause), which ESPHome uses. It supports the PSA interface of
Mbed TLS 4 and has the December 2026 security fixes. trombik/esp_wireguard was
ruled out: it needs Mbed TLS headers that version 4 removed.

## Trial

[experiments/wireguard](../../experiments/wireguard/run.sh) runs the library with
ESP-IDF 6.1.1 in the ESP32-S3 emulator, against the Linux kernel's WireGuard in
the same container:

```sh
experiments/wireguard/run.sh build
experiments/wireguard/run.sh short & experiments/wireguard/run.sh long & wait
```

| Check | Result |
| --- | --- |
| Builds with ESP-IDF 6.1.1 and Mbed TLS 4 | Yes |
| Panel firmware size | 74 KB more, of which 26 KB for the PPP option below; 12 % of the partition stays free (15 % before) |
| Memory | 0.5 KB fixed and about 1.3 KB internal RAM per tunnel; at least 1.2 KB of lwIP's stack stayed unused |
| Repeated rebuilding | Nine rebuilds in a row lost no memory |
| Clock unset, key known to the server | Refused; accepted once NTP had set the clock |
| Address behind the server, connection bound to the tunnel | Reached; not reached without the tunnel |
| Server restarted | Not recovered after 25 s; with the trial's watchdog, back after 17 s |
| Server away for 200 s | Back 2 to 3 s after its return, with and without the watchdog |

What the firmware must do as a result:

1. Set `CONFIG_LWIP_PPP_SUPPORT=y`. Otherwise ESP-IDF mistakes the tunnel for one
   of its own interfaces and the panel crashes when the tunnel is added.
2. Set `CONFIG_WIREGUARD_MAX_SRC_IPS` above 1. The default leaves no room for any
   address besides the panel's own.
3. Set the clock first ([README](../../README.md#ipv4-and-ipv6-networking)). A
   server that knows the panel's key refuses it while the clock is unset.
4. Add routes for the networks behind the server (see Design). lwIP routes by
   subnet only, so they are not reached otherwise.
5. Watch the tunnel and rebuild it when replies stop. The library does not start
   a new handshake while it holds a session the server has forgotten.
6. Call the library from lwIP's thread (`esp_netif_tcpip_exec()`); it does no
   locking of its own.
7. Use a small MTU (1280). The panel's test network splits packets above about
   1420 bytes and lwIP is built without reassembly, so TLS certificates were lost.

## On a panel

Checked on 2026-12-26 with an ESP32-4848S040 on a guest Wi-Fi network, a UniFi
server and `AllowedIPs = 0.0.0.0/0`, with settings read from the panel's storage:

| Check | Result |
| --- | --- |
| Tunnel after the clock is set | Up in about 0.6 s |
| MQTT over TLS, artwork, screenshots | Work through the tunnel |
| About page | Shows state, address, server, and last handshake |
| Client file pasted on the setup page (2026-12-27) | Accepted; tunnel and MQTT up 18 s after the restart |
| Signed update started over MQTT (2026-12-27) | Installed and restarted in 5.5 minutes, at about 9 KB/s |
| Internal RAM | Lowest about 40 KB free, largest free block 31 KB |

## Not tested yet

- Loss of Wi-Fi while the tunnel is up.
- A server whose address changes. The panel looks its name up at every rebuild.
- A panel inside the home network with the tunnel switched on.
