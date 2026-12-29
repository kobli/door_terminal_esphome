#!/bin/sh
# Throwaway broker for testing on 127.0.0.1:18830, reachable only from this computer.
#   dev/test-env.sh broker | stop
set -eu
cd "$(dirname "$0")/.."

case "${1:-}" in
  broker)
    docker run -d --rm --name smartlock-mqtt -p 127.0.0.1:18830:1883 \
      -v "$PWD/dev/mosquitto.conf:/mosquitto/config/mosquitto.conf:ro" eclipse-mosquitto:2
    ;;
  stop) docker stop smartlock-mqtt >/dev/null 2>&1 || true ;;
  *) echo "usage: $0 broker | stop" >&2; exit 2 ;;
esac
