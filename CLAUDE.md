# Smart door terminal

ESP32 keypad terminal (ESPHome external component), a standalone unit managed on its own web page and, optionally, over
MQTT. With MQTT, codes are also managed by the separate project `hass_key_manager` (usually in `../hass_key_manager`), which
also owns the MQTT protocol. Read `docs/decisions.md` before changing behaviour. Before changing messages, read
`docs/protocol.md` and the definition in the key manager; protocol changes start there.

## Working on this project

- Question decisions and suggest improvements; the owner asked for that explicitly.
- Keep `docs/todo.md` current: add open questions, tick off what is settled.
- Record new decisions with their reason in `docs/decisions.md`.
- The owner decides about commits, their author address and publishing. Do not push or create repositories unasked.

## Layout

- `components/door_terminal/core_*`: all logic, plain C++ without ESPHome. ESPHome does not compile subfolders of external
  components, so these files stay next to the adapter.
- `components/door_terminal/door_terminal.*`, `__init__.py`: ESPHome adapter, no logic.
- `components/door_terminal/door_web.*`: HTTPS server, login, firmware upload. What a request may do is decided in `core_web`.
- `components/door_terminal/web/`: the page, one file without a build step. Every text exists in English and Czech.
- `tools/door_sim.cpp` + `tools/fake_terminal.py`: the same core as a simulated device on a real broker.

## Tests

See `docs/development.md`. After changing the core, run the unit tests; after changing the page or `core_web`,
`dev/web-test.sh`; after changing messages, also `dev/protocol-test.sh` and the protocol check of the key manager. The tests
here need no other project.

## Rules that must hold

- Entered digits never go to logs, events or retained topics. The keypad scanner in `door_terminal.cpp` never
  logs keys. Do not use ESPHome's `matrix_keypad`: it logs them and misreads long cables.
- The latch is never on without its hardware timer, and its pin is never driven before the relay type is chosen.
- Without a page password only the setup is available. Answers never contain passwords.
- The page sets texts from people and devices as text, never as HTML.
- Commands that arrive as retained messages must not open the door.
- Values stored in flash (`Event`, `SettingId`, `LogRecord`, `Code`) are only appended to, never renumbered or resized.
