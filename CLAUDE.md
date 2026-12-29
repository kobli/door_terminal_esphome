# Smart door terminal

ESP32 keypad terminal (ESPHome external component), controlled over MQTT. Codes are managed by the separate project
`hass_key_manager` (usually in `../hass_key_manager`), which also owns the MQTT protocol.
Read `docs/decisions.md` before changing behaviour. Before changing messages, read `docs/protocol.md` and the definition in the
key manager; protocol changes start there.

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

## Tests

See `docs/development.md`. After changing the core, run the unit tests; after changing messages, also
`dev/protocol-test.sh` and the protocol check of the key manager. The tests here need no other project.

## Rules that must hold

- Entered digits never go to logs, events or retained topics. ESPHome's `matrix_keypad` logs keys at DEBUG level.
- The latch is never on without its hardware timer.
- Commands that arrive as retained messages must not open the door.
- Values stored in flash (`Event`, `SettingId`, `LogRecord`, `Code`) are only appended to, never renumbered or resized.
