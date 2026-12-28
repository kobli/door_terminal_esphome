#!/bin/sh
# Compiles the firmware in the pinned ESPHome image, with placeholder secrets. Output: build/firmware
#   dev/build-firmware.sh [config | compile]
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/firmware build/cache
cp -r esphome/door-terminal.yaml build/firmware/
cp esphome/secrets.example.yaml build/firmware/secrets.yaml
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/cache \
  -v "$PWD/build/cache:/cache" -v "$PWD/build/firmware:/work/config" -v "$PWD/components:/work/components:ro" \
  -w /work/config ghcr.io/esphome/esphome:2026.12.2 "${1:-compile}" door-terminal.yaml
