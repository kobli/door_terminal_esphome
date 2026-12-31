# Development

Needs CMake, Ninja, a C++20 compiler, Python 3 and Docker.

```sh
python3 -m venv build/venv && build/venv/bin/pip install -r dev/requirements.txt
build/venv/bin/playwright install chromium     # or set CHROMIUM=/usr/bin/chromium
```

| Test | Command | Time |
|---|---|---|
| Core logic | `cmake -S tests/core -B build/core -G Ninja && cmake --build build/core && build/core/test_core` | 1 s after building |
| Protocol, on a simulated terminal | `dev/protocol-test.sh` (needs `door_sim` from the first step) | 10 s |
| Web page in a real browser | `dev/web-test.sh` (needs `door_sim` and Chromium) | 15 s |
| Firmware compiles | `dev/build-firmware.sh` | long the first time, it downloads the toolchain |

## Simulated devices

```sh
dev/test-env.sh broker
build/venv/bin/python tools/fake_terminal.py --port 18830 front-door:"Front door" room-1:"Room 1":1234
build/venv/bin/python tests/protocol/test_protocol.py --port 18830 --device front-door --sim
```

They run the same C++ code as the terminal. Press keys by publishing to `sim/front-door/keys`; the other controls are described
in `tools/fake_terminal.py`. `dev/test-env.sh stop` ends the broker.

The web page without a board: `build/venv/bin/python tools/fake_terminal.py --http 18880 test`, then http://127.0.0.1:18880. It
starts like a new terminal. The page is one file, `components/door_terminal/web/index.html`; reload to see changes.
`tools/timezones.py` updates its list of time zones.

After changing messages, also run `tools/check_lock.py` from `hass_key_manager` against the simulator. It is the common check
for all locks.

## Wiring sheet

After changing pins or `docs/wiring.html`, make the PDF again. It must stay at two pages:

```sh
chromium --headless --no-pdf-header-footer --print-to-pdf=docs/wiring.pdf docs/wiring.html
```

## Real board

```sh
dev/build-firmware.sh             # build/door-terminal.factory.bin and .ota.bin
dev/flash.sh /dev/ttyUSB0         # the factory file, over USB; codes and settings stay
dev/esphome.sh logs /dev/ttyUSB0
```

Later updates: upload the `.ota.bin` file on the web page. ESPHome's own updates over Wi-Fi are not included.

```sh
MQTT_USERNAME=… MQTT_PASSWORD=… build/venv/bin/python tests/protocol/test_protocol.py --host <broker> --device front-door
```

It uses the code numbers 900001-900003 and removes them again. It does not open the latch.
