# Smart door terminal

ESP32 keypad terminal (ESPHome external component) plus a Home Assistant package, connected over MQTT.
Read `docs/decisions.md` before changing behaviour and `docs/protocol.md` before changing messages.

## Working on this project

- Question decisions and suggest improvements; the owner asked for that explicitly.
- Keep `docs/todo.md` current: add open questions, tick off what is settled.
- Record new decisions with their reason in `docs/decisions.md`.
- The owner decides about commits, their author address and publishing. Do not push or create repositories unasked.

## Layout

- `components/door_terminal/core_*`: all logic, plain C++ without ESPHome. ESPHome does not compile subfolders of external
  components, so these files stay next to the adapter.
- `components/door_terminal/door_terminal.*`, `__init__.py`: ESPHome adapter, no logic.
- `tools/door_sim.cpp` + `tools/fake_terminal.py`: the same core as a simulated device on a real broker.
- `homeassistant/smartlock/smartlock.py`: wanted codes and permanent log (SQLite, standard library only).
- `homeassistant/packages/smartlock.yaml`: connects it to Home Assistant.

## Tests

See `docs/development.md`. After changing the core, run the unit tests; after changing messages or the package, also
`dev/end-to-end.sh`.

## Rules that must hold

- Entered digits never go to logs, events or retained topics. ESPHome's `matrix_keypad` logs keys at DEBUG level.
- The latch is never on without its hardware timer.
- Commands that arrive as retained messages must not open the door.
- Values stored in flash (`Event`, `SettingId`, `LogRecord`, `Code`) are only appended to, never renumbered or resized.
