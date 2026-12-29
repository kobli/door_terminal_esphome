#!/bin/sh
# Starts a fresh broker and a simulated terminal, runs the protocol test and cleans up.
# Needs door_sim, see docs/development.md.
set -eu
cd "$(dirname "$0")/.."
python="$PWD/build/venv/bin/python"
state=$(mktemp -d "${TMPDIR:-/tmp}/door-terminal-test.XXXXXX")
sim=
cleanup() {
  [ -z "$sim" ] || kill "$sim" 2>/dev/null || true
  dev/test-env.sh stop
  rm -rf "$state"
}
trap cleanup EXIT
dev/test-env.sh stop
dev/test-env.sh broker >/dev/null
sleep 1
"$python" tools/fake_terminal.py --port 18830 --state "$state" "front-door:Front door" >"$state/sim.log" 2>&1 &
sim=$!
sleep 1
"$python" tests/protocol/test_protocol.py --port 18830 --device front-door --sim
