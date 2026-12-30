#!/bin/sh
# Tests the web page in a real browser, on a simulated terminal without a broker.
# Needs door_sim, see docs/development.md. CHROMIUM=<path> uses an installed browser, SCREENSHOTS=<folder> saves pictures.
set -eu
cd "$(dirname "$0")/.."
exec build/venv/bin/python tests/web/test_page.py "$@"
