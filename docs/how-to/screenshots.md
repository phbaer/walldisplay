# Screenshots

The panel can take a picture of its screen, and the integration can show it in Home
Assistant. Screenshots are off by default. The panel serves them over plain HTTP, so
use them only on a network you trust.

## Turn them on

1. Set a token of 32 to 64 letters and digits, different for each panel: in the panel's
   **Screenshot Token** entity in Home Assistant, or under the advanced settings of the
   setup page, which can also generate one.
2. Turn on screenshots in the integration (**Configure** > **Screenshots**) or in the
   blueprint.
3. Press **Capture Screenshot** on the panel's device. **Screenshot Status** shows
   `capturing`, `ready`, or `error`. A capture can take several seconds.

The panel keeps up to four pictures until it restarts. **Capture Named Screenshot**
takes one with a name of your choice (letters, digits, `_`, `-`).

## Show them in Home Assistant

Enter the panel's token in the integration under **Configure** > **Screenshots**. The
**Panel Screenshot** image then shows the last capture; a *Picture Entity* card puts it on
a dashboard. Home Assistant must be able to reach the panel on port 8080 at a private
IPv4 address or an IPv6 address from `fc00::/7`. If the panel's token changes, change it
here too.

With the blueprint, install the integration as well and set `screenshot_preview_only: true`
with the same topic and token. It then only shows pictures and leaves everything else
to the blueprint.

## Download them

```sh
curl -H "Authorization: Bearer <token>" -o panel.bmp \
  "http://<panel address>:8080/screenshot.bmp?name=<name>"
```

Without `?name=` you get the picture from **Capture Screenshot**.
[capture_screenshots.sh](../../tools/capture_screenshots.sh) captures every page with sample
data; it needs `SCREENSHOT_TOKEN`, `PANEL_TOPIC`, and `PANEL_HOST`.
