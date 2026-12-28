# Security settings and firmware signing

What to set up so that only you control your panels, and how to sign your own firmware.
The [threat model](../explanation/threat-model.md) explains the reasons, and the
[known limitations](../explanation/known-limitations.md) what remains unprotected.

## Checklist

1. Use `mqtts://` for the broker.
2. Give each panel its own MQTT user with [rights only for its topics](#broker-rights).
3. Keep the [setup code](../../README.md#setup-code) private.
4. Leave screenshots off unless you need them.
5. For a panel at a remote location, also follow the
   [list for remote panels](../explanation/known-limitations.md#a-panel-at-a-remote-location).

## MQTT over TLS

The panel requires `mqtts://` unless you turn that off. The broker's name must match its
certificate. For a private certificate authority, paste the CA certificate (PEM, up to
3072 bytes) into the advanced settings of the setup page; an empty field returns to the
built-in public authorities. The [broker example](../../config/mosquitto.conf.example)
shows a Mosquitto configuration with TLS.

On an isolated network you can untick **Require an encrypted (TLS) connection** and use
`mqtt://`. The password and all messages then travel unencrypted.

If the connection test fails, the panel's serial log says whether the broker rejected
the login, the certificate check failed, or the broker did not answer.

## Broker rights

Start from the [ACL example](../../config/mosquitto-acl.example):

- **The panel's user** reads its `set/#`, `cmd/#`, and `state/#` topics and writes its
  own state, button presses, and discovery entries. It cannot start an update or touch
  another panel.
- **Home Assistant's user** controls the panels. Give no one else write access to
  `cmd/#`: whoever may write there can restart, reset, or update a panel and request its
  setup code.

The panel ignores retained commands, so an old message cannot trigger a reset again.
The integration ignores retained button presses too. The blueprint cannot detect them;
never publish button presses with the retain flag.

## Setup page

- The network's password is new after each start and appears only on the panel's About
  page and serial console. Only devices in the panel's own network reach the page.
- A configured panel answers nothing until the setup code is entered. After five wrong
  codes within a minute it refuses further attempts for the rest of that minute.
- The page never shows saved passwords. The saved MQTT password is used again only while
  the broker, user name, and CA certificate stay the same.
- **Erase and start over** needs no code and removes every setting and password from the
  flash.
- When Home Assistant asks for the setup code, it passes through the broker. The
  integration stores it in a private file under `.storage`, which backups include.

In Home Assistant, **Reboot Panel** keeps all settings. **Factory Reset and Reboot** erases
them, including the setup code, and opens the setup network.

## Firmware signatures

A panel installs an update only when it is signed with the key its current firmware
trusts. The published releases are signed with the project's key. Firmware that you build
without a key [refuses all updates over Wi-Fi](build-and-release.md#build-your-own-firmware).

The signature protects updates over the network. It does not stop someone with the panel
and a USB cable, because Secure Boot and flash encryption are not used.

### Create a signing key

Only needed if you publish your own firmware. Activate ESP-IDF, then create an RSA-3072
key once, outside the repository:

```sh
umask 077
python -m espsecure generate-signing-key --version 2 /secure/walldisplay-signing-key.pem
```

Back up the key and never commit it. Your panels accept updates only from this key; to
change it, you have to flash every panel over USB.

### Build signed firmware

```sh
python tools/build_signed_firmware.py --key /secure/walldisplay-signing-key.pem
python tools/check_signed_firmware.py --image build-signed/walldisplay.bin \
  --key /secure/walldisplay-signing-key.pem
```

The signed image is `build-signed/walldisplay.bin`. Flash it once over USB; from then on
the panel accepts updates signed with your key. Firmware contains the values from your
`config/panel_config.yaml`, so do not publish an image built with real passwords.

### Sign releases on Forgejo

Create a repository **Actions secret** named `OTA_SIGNING_KEY_PEM` and paste the whole PEM
file with its `BEGIN` and `END` lines. Only the signing jobs use it; the jobs that
compile code never receive it. Everyone who can push to the repository can still reach
the secret through a workflow, so limit write access.
