#!/bin/sh
# Runs the pinned ESPHome on your own configuration (esphome/secrets.yaml), without installing it.
#   dev/esphome.sh compile
#   dev/esphome.sh upload /dev/ttyUSB0     first time over USB, erases nothing but the firmware
#   dev/esphome.sh upload 192.0.2.20      later updates over Wi-Fi, with the address of the board
#   dev/esphome.sh logs /dev/ttyUSB0
set -eu
cd "$(dirname "$0")/.."
command="${1:?compile, upload or logs}"
port="${2:-}"
mkdir -p build/cache
set -- --rm --user "$(id -u):$(id -g)" -e HOME=/cache -v "$PWD/build/cache:/cache" \
  -v "$PWD/esphome:/work/esphome" -v "$PWD/components:/work/components:ro" -w /work/esphome
[ -t 0 ] && set -- "$@" -it
case "$port" in
  /dev/*)
    # Access to this one serial port, without adding you to a system group
    set -- "$@" --device "$port" --group-add "$(stat -c %g "$port")"
    ;;
esac
docker run "$@" ghcr.io/esphome/esphome:2026.12.2 "$command" door-terminal.yaml ${port:+--device "$port"}
