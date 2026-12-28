#!/bin/sh
# Throwaway broker and Home Assistant for testing, reachable only from this computer.
#   dev/test-env.sh broker | homeassistant | stop
# Broker: 127.0.0.1:18830    Home Assistant: http://127.0.0.1:18123
set -eu
cd "$(dirname "$0")/.."
data="${DATA_DIR:-$PWD/dev/data}"

network() { docker network inspect smartlock-test >/dev/null 2>&1 || docker network create smartlock-test >/dev/null; }

case "${1:-}" in
  broker)
    network
    docker run -d --rm --name smartlock-mqtt --network smartlock-test -p 127.0.0.1:18830:1883 \
      -v "$PWD/dev/mosquitto.conf:/mosquitto/config/mosquitto.conf:ro" eclipse-mosquitto:2
    ;;
  homeassistant)
    network
    mkdir -p "$data/homeassistant/smartlock"
    cp homeassistant/smartlock/smartlock.py "$data/homeassistant/smartlock/"
    [ -f "$data/homeassistant/configuration.yaml" ] ||
      printf 'default_config:\nhomeassistant:\n  packages: !include_dir_named packages\n' >"$data/homeassistant/configuration.yaml"
    docker run -d --rm --name smartlock-ha --network smartlock-test -p 127.0.0.1:18123:8123 -e TZ=Europe/Prague \
      -v "$data/homeassistant:/config" -v "$PWD/homeassistant/packages:/config/packages:ro" \
      ghcr.io/home-assistant/home-assistant:2026.12.3
    ;;
  stop)
    docker stop smartlock-ha smartlock-mqtt 2>/dev/null || true
    docker network rm smartlock-test >/dev/null 2>&1 || true
    ;;
  *) echo "usage: $0 broker | homeassistant | stop" >&2; exit 2 ;;
esac
