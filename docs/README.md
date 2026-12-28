# Documentation index

The [README](../README.md) covers installation, initial setup, and the connection to Home
Assistant. Everything else has one page here.

## Guides

- [Pages, buttons, and display settings](how-to/configure-panel.md)
- [Networks and WireGuard](how-to/networking.md)
- [Screenshots](how-to/screenshots.md)
- [Security settings and firmware signing](how-to/security-and-signing.md)
- [Builds, updates, and releases](how-to/build-and-release.md)

## Reference

- [MQTT contract](reference/mqtt-contract.md): topics, payloads, and entities.
- [Button and chip symbols](reference/button-symbols.md)
- Examples: [integration](../config/examples/panel_integration.yaml),
  [blueprint](../config/examples/panel_blueprint.yaml),
  [firmware defaults](../config/panel_config.example.yaml),
  [Mosquitto with TLS](../config/mosquitto.conf.example),
  [broker rights](../config/mosquitto-acl.example)

## Background

- [Hardware and updates](explanation/hardware-and-updates.md): behaviour and troubleshooting.
- [Known limitations](explanation/known-limitations.md): what the panel does not do or protect.
- [Threat model](explanation/threat-model.md): why the security decisions are as they are.

## For contributors

- [Development](development.md): structure, constraints, and checks.
- [Pictures in this documentation](screenshots/README.md)
