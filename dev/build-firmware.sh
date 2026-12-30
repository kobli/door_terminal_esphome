#!/bin/sh
# Compiles the firmware in the pinned ESPHome image. Output: build/door-terminal.factory.bin and .ota.bin
#   dev/build-firmware.sh [config | compile]
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/firmware build/cache
cp -r esphome/door-terminal.yaml build/firmware/
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/cache \
  -v "$PWD/build/cache:/cache" -v "$PWD/build/firmware:/work/config" -v "$PWD/components:/work/components:ro" \
  -w /work/config ghcr.io/esphome/esphome:2026.12.2 "${1:-compile}" door-terminal.yaml
if [ "${1:-compile}" = compile ]; then
  out=build/firmware/.esphome/build/door-terminal/build
  cp "$out/firmware.factory.bin" build/door-terminal.factory.bin  # for dev/flash.sh
  cp "$out/firmware.ota.bin" build/door-terminal.ota.bin          # for the update on the web page
  echo "build/door-terminal.factory.bin, build/door-terminal.ota.bin"
fi
