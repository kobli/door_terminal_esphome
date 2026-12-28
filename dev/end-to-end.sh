#!/bin/sh
# Starts a fresh broker, simulated devices and Home Assistant, runs the end-to-end test and cleans up.
# KEEP=1 leaves everything running for a look around.
set -eu
cd "$(dirname "$0")/.."
python="$PWD/build/venv/bin/python"
DATA_DIR=$(mktemp -d "${TMPDIR:-/tmp}/smartlock-test.XXXXXX")
export DATA_DIR
dev/test-env.sh stop
dev/test-env.sh broker >/dev/null
sleep 1
"$python" tools/fake_terminal.py --port 18830 --state "$DATA_DIR/sim" \
  "front-door:Front door" "room-1:Room 1:1234" >"$DATA_DIR/sim.log" 2>&1 &
sim=$!
cleanup() {
  if [ "${KEEP:-0}" = 1 ]; then
    echo "left running: simulator $sim, data in $DATA_DIR"
    return
  fi
  kill "$sim" 2>/dev/null || true
  dev/test-env.sh stop
  # The files belong to root inside the container, so the container deletes them.
  docker run --rm -v "$DATA_DIR:/data" eclipse-mosquitto:2 sh -c 'rm -rf /data/*' || true
  rm -rf "$DATA_DIR" 2>/dev/null || true
}
trap cleanup EXIT
dev/test-env.sh homeassistant >/dev/null
status=0
"$python" tests/homeassistant/test_end_to_end.py || status=$?
[ "$status" = 0 ] || docker logs smartlock-ha 2>&1 | grep ERROR | grep -v mqtt_not_setup | cut -c1-600 | tail -8 || true
exit "$status"
