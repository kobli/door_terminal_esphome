# Development

Needs CMake, Ninja, a C++20 compiler, Python 3 and Docker.

```sh
python3 -m venv build/venv && build/venv/bin/pip install -r dev/requirements.txt
```

| Test | Command | Time |
|---|---|---|
| Core logic | `cmake -S tests/core -B build/core -G Ninja && cmake --build build/core && build/core/test_core` | 1 s after building |
| Home Assistant helper | `python3 -m unittest discover -s tests/homeassistant -p test_store.py` | 1 s |
| Everything together, with Home Assistant | `dev/end-to-end.sh` (needs `door_sim` from the first step) | 1 min |
| Protocol, simulated or real device | see below | 10 s |
| Firmware compiles | `dev/build-firmware.sh` | long the first time, it downloads the toolchain |

## Simulated devices

```sh
dev/test-env.sh broker
build/venv/bin/python tools/fake_terminal.py --port 18830 front-door:"Front door" room-1:"Room 1":1234
build/venv/bin/python tests/protocol/test_protocol.py --port 18830 --device front-door --sim
```

They run the same C++ code as the terminal. Press keys by publishing to `sim/front-door/keys`; the other controls are described
in `tools/fake_terminal.py`. `KEEP=1 dev/end-to-end.sh` leaves a complete environment running.

## Real board

`dev/esphome.sh compile`, then `dev/esphome.sh upload /dev/ttyUSB0` and `dev/esphome.sh logs /dev/ttyUSB0` use your own
`esphome/secrets.yaml` and the pinned ESPHome in Docker. Later updates also work over Wi-Fi:
`dev/esphome.sh upload <address of the board>`.

```sh
MQTT_USERNAME=… MQTT_PASSWORD=… build/venv/bin/python tests/protocol/test_protocol.py --host <broker> --device front-door
```

It uses the code numbers 900001-900003 and removes them again. It does not open the latch.
