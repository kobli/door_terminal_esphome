# Smart door terminal

A keypad terminal for a door, built on a cheap ESP32 board. Codes are managed on its own web page, or in Home Assistant by a
separate project, `hass_key_manager`.

- **Works on its own.** Codes are stored and checked on the terminal, so the door opens without Wi-Fi or Home Assistant.
- **Web page** for codes, log, settings, firmware updates and the setup, over HTTPS. No configuration file, no cloud.
- **Temporary codes** with a start, an end and a number of uses. One code can work on several doors.
- **Access log** of valid, expired and wrong codes, kept through outages and archived in Home Assistant.
- **Protection against guessing:** configurable lockout, separate limit for short guest codes, alerts.
- **Keypad backlight** at night, with a short inversion as feedback.

> **Status:** the logic, the page and the MQTT protocol are tested with simulated devices. A real board passed the
> [bench test](docs/bench-test.md) with a wire and LEDs; the real keypad and a latch are not tested yet. Do not connect it to
> a real door before going through [docs/security.md](docs/security.md).

## How it fits together

```
keypad ── ESP32 terminal ── web page (setup, codes, log)
             │     │
             │     └─ optional: MQTT broker ── Home Assistant (codes, alerts, permanent log)
      latch relay, backlight          └── later: bridge for BLE door handles, same protocol
```

## Getting started

1. Wire the board: [docs/hardware.md](docs/hardware.md). The first tests need only the board and a piece of wire.
2. Build the firmware with `dev/build-firmware.sh` (needs only Docker) and write it with `dev/flash.sh /dev/ttyUSB0`.
3. Join the hotspot of the terminal and fill in its form, see the [manual](docs/manual.md).
4. Optional: turn on MQTT on the page. The terminal then appears in Home Assistant under *Settings > Devices > MQTT* on its
   own, with its lock, settings and *Access* entity. To manage codes there, install the integration from `hass_key_manager`.

## Documentation

| File | Content |
|---|---|
| [manual](docs/manual.md) | Installation, setup and everyday use |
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
