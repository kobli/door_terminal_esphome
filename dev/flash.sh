#!/bin/sh
# Writes the firmware from dev/build-firmware.sh to a board over USB. Settings, codes and the log on the board stay.
#   dev/flash.sh /dev/ttyUSB0 [file]
set -eu
cd "$(dirname "$0")/.."
port="${1:?serial port, e.g. /dev/ttyUSB0}"
file="$(realpath "${2:-build/door-terminal.factory.bin}")"
docker run --rm --user "$(id -u):$(id -g)" --device "$port" --group-add "$(stat -c %g "$port")" -v "$file:/firmware.bin:ro" \
  --entrypoint esptool ghcr.io/esphome/esphome:2026.12.2 --chip esp32 --port "$port" --baud 460800 write-flash 0x0 /firmware.bin
