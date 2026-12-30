#!/bin/sh
# Runs the pinned ESPHome on esphome/door-terminal.yaml, without installing it. For logs and for other boards or pins.
#   dev/esphome.sh compile
#   dev/esphome.sh upload /dev/ttyUSB0     erases nothing but the firmware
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
