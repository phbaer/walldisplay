# Panel screenshots

Original 480×480 panel captures with opaque masks over only the device name, its hostname, and IP/MAC values where they are visible. Page names, layout, timestamps, media content, weather values, and other diagnostics are unchanged. Every pixel outside these small masks is identical to the original BMP. File metadata is removed. Only the sanitized PNGs belong in version control; raw captures remain local.

**Status (2026-12-24):** captured from a 1.4.0 panel with live Home Assistant data: the top bar with the clock, the tinted header chips with symbols from their sensor types, and the Wi-Fi and home status column; the footer bar, right-edge tabs, the weather graph with forecast, rain and pressure, and the media page with its Favourites and Library buttons. The About page was captured again on 2026-12-25 from `v1.4.0-rc.5`, which shows the short commit hash. The masks cover the panel name, hostname, and IPv4 and IPv6 values on the About page; the MAC and SSID rows lie below the visible part of the page.

## Weather

![Weather page with current conditions, history and forecast](weather-redacted.png)

## Media

![Media page with album artwork, track information and playback controls](media-redacted.png)

## About

![About page with system diagnostics and network identifiers redacted](about-redacted.png)

To capture another enabled page, choose **Current Panel Page**, wait for rendering, and press **Capture Screenshot**. Download the default `/screenshot.bmp` with bearer authentication, or use the integration's **Panel Screenshot** preview. See the [main README](../../README.md) for capture and preview configuration. Review and redact any identifying text and remove file metadata before publishing a replacement. The named documentation PNGs are allowlisted in `.gitignore`; root-level BMP captures and other generated captures in this directory stay ignored.
