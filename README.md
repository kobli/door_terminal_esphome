# Smart door terminal

A keypad terminal for a door, built on a cheap ESP32 board. Codes are managed in Home Assistant by a separate project,
`hass_key_manager`.

- **Works on its own.** Codes are stored and checked on the terminal, so the door opens without Wi-Fi or Home Assistant.
- **Temporary codes** with a start, an end and a number of uses. One code can work on several doors.
- **Access log** of valid, expired and wrong codes, kept through outages and archived in Home Assistant.
- **Protection against guessing:** configurable lockout, separate limit for short guest codes, alerts.
- **Keypad backlight** at night, with a short inversion as feedback.

> **Status:** the logic and the MQTT protocol are tested with simulated devices. A real board passed the
> [bench test](docs/bench-test.md) with a wire and LEDs; the real keypad and a latch are not tested yet. Do not connect it to
> a real door before going through [docs/security.md](docs/security.md).

## How it fits together

```
keypad ── ESP32 terminal ── MQTT broker ── Home Assistant (codes, alerts, permanent log)
             │                   │
      latch relay, backlight     └── later: bridge for BLE door handles, same protocol
```

## Getting started

1. Wire the board: [docs/hardware.md](docs/hardware.md). The first tests need only the board and a piece of wire.
2. Copy `esphome/secrets.example.yaml` to `esphome/secrets.yaml` and fill it in.
3. Set the name, timezone and pins at the top of `esphome/door-terminal.yaml`.
4. Flash it over USB with [ESPHome](https://esphome.io) 2026.12 or newer: `esphome run esphome/door-terminal.yaml`
5. The terminal appears in Home Assistant under *Settings > Devices > MQTT* on its own, with its lock, settings and *Access*
   entity. To manage codes and keep the access log, install the integration from `hass_key_manager`.

## Documentation

| File | Content |
|---|---|
| [requirements](docs/requirements.md) | What it should do |
| [decisions](docs/decisions.md) | What was chosen and why |
| [hardware](docs/hardware.md) | Wiring, pins, shopping list |
| [bench-test](docs/bench-test.md) | Breadboard wiring and test checklist |
| [protocol](docs/protocol.md) | What this terminal adds to the MQTT protocol |
| [security](docs/security.md) | Risks and the checklist before real use |
| [development](docs/development.md) | Building and testing |
| [roadmap](docs/roadmap.md) / [todo](docs/todo.md) | What comes next, open questions |

## License

MIT, see [LICENSE](LICENSE). ESPHome's C++ runtime is GPLv3, so compiled firmware you distribute falls under the GPLv3.
