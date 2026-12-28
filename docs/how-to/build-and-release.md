# Builds, updates, and releases

How to install firmware by hand, build your own, and publish releases on Forgejo and
GitHub.

## Install an update by hand

The integration does this for you. Without it, enter the address of the release's
`walldisplay-<version>.json` file in the panel's **Panel Update Manifest URL** entity, or
publish it, not retained:

```sh
mosquitto_pub -t panel/living-room/cmd/update -q 1 \
  -m 'https://git.example.org/owner/repo/releases/download/v1.4.0/walldisplay-v1.4.0.json'
```

**Firmware Update Status** shows the progress and any error.

## Install older firmware

A panel refuses firmware older than its own and reports `Firmware is older than the
installed version; set allow_downgrade to install it`. To go back on purpose, use a JSON
request in the same place (up to 255 characters):

```sh
mosquitto_pub -t panel/living-room/cmd/update -q 1 \
  -m '{"url":"https://git.example.org/owner/repo/releases/download/v1.3.0/walldisplay-v1.3.0.json","allow_downgrade":true}'
```

This applies to that one request, and the signature is still checked. The integration
never installs older firmware. Releases up to `v1.4.0-rc.4` accept only the plain
address, also for older firmware.

## Repair a panel over USB

Flash the `-factory.bin` file as in the [README](../../README.md#install-the-firmware).
This replaces everything, including the settings. To write single parts, unpack
`walldisplay-<version>-factory.tar.gz` and use these offsets: bootloader `0x0000`, partition
table `0x8000`, OTA data `0x14000`, application `0x30000`.

## Build your own firmware

You need ESP-IDF 6.1.1, the version in the `espressif/idf:v6.1.1` container that the
release builds use.

```sh
source "$HOME/.espressif/v6.1.1/esp-idf/export.sh"
cp config/panel_config.example.yaml config/panel_config.yaml
idf.py set-target esp32s3
idf.py build
idf.py -p <PORT> flash monitor
```

`config/panel_config.yaml` can hold Wi-Fi, MQTT, and page settings, which become the
defaults of this firmware. Settings saved on the panel take precedence. Leave the
example values in place to configure the panel on its setup page instead. Firmware
with your own values contains your passwords: do not share it.

This build is unsigned and refuses updates over Wi-Fi. For updates, use
[signed firmware](security-and-signing.md#build-signed-firmware).

If a build fails or the panel crashes after an update of the source, delete the
generated `sdkconfig` file and build again. An old file keeps outdated settings; note
your own changes to it first.

## Publish releases on Forgejo

Forgejo builds and signs the firmware. GitHub, as a mirror, publishes only the
integration.

### Set up the repository

- Actions variable `PUBLIC_URL`: the public address of the Forgejo server without a
  trailing `/`, for example `https://git.example.org`. Panels download updates from it.
- Actions secret `OTA_SIGNING_KEY_PEM`: see
  [Sign releases on Forgejo](security-and-signing.md#sign-releases-on-forgejo). Do not
  store it on GitHub.
- Mirror to GitHub including the `v*` tags, if you want the integration in HACS. Allow
  GitHub Actions to write to the repository.
- Protect `v*` tags, and use separate runners for code you do not trust.

### What the workflows build

| Trigger | Result | Signed |
| --- | --- | --- |
| Push to a branch, pull request, or manual run without a tag | Test files in the workflow run, kept for 14 days | No |
| Pull request with the label `firmware-preview` | Prerelease `v<version>-pr.<PR>.<run>.<attempt>` | Yes |
| Tag such as `v1.0.0-rc.1` | Prerelease | Yes |
| Tag such as `v1.0.0` | Stable release | Yes |

A release contains the update image, the factory image, an archive of the single parts,
the changelog, and the update manifest. GitHub adds a release with
`walldisplay_sync.zip` for the same tag, but not for previews.

### Publish a release

1. Check that the version in `pyproject.toml` is the one you want to publish.
2. Tag the merged commit and push the tag:

   ```sh
   git tag -a v1.0.0-rc.1 -m "First release candidate"
   git push origin v1.0.0-rc.1
   ```

3. Wait for the workflow, then install the release on one panel before the others.

Use a new tag for every attempt that reached the release page; published firmware is
never overwritten. Tags have the form `vMAJOR.MINOR.PATCH` with an optional suffix such as
`-rc.1`, at most 32 characters. The changelog in the wiki changes only with stable
releases.

### Test a pull request on a panel

1. Review the exact commit. Adding the label signs it with the key that all your panels
   trust.
2. Add the label `firmware-preview`. It works only for branches of this repository, not for
   forks. For a later commit, remove the label and add it again.
3. In the integration, turn on **Offer pull request previews** under **Configure** >
   **Firmware updates**, then install the update.

A preview counts as older than the release candidates of the same version, so a panel
that runs a candidate needs a [downgrade request](#install-older-firmware). Previews are
deleted when the pull request is closed.

### Repair a GitHub release

If the integration is missing on GitHub for an existing tag, run the HACS workflow by hand
with the tagged commit as `ref` and the tag as `tag`.
