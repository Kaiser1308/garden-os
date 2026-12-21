#!/usr/bin/env sh
# Web UI on this computer with the firmware's own code and simulated valves. Needs c++ and libssl-dev.
# Usage: sh simulation/web/run.sh [port]   then open the printed address. Ctrl+C stops it.
set -eu
cd "$(dirname "$0")/../.."
mkdir -p simulation/out
c++ -std=c++11 -O1 -pthread -Wall -Wextra -Werror -Iinclude $(ls src/*.cpp | grep -v 'src/main.cpp') simulation/web/server.cpp -lcrypto -o simulation/out/web-server
if [ "${1:-}" = "--test-stop" ]; then exec node --test simulation/web/stop.test.mjs; fi
if [ "${1:-}" = "--build-only" ]; then exit 0; fi
if [ -n "${GARDEN_HOST_JOURNAL:-}" ]; then
  exec python3 simulation/web/journal.py serve "$GARDEN_HOST_JOURNAL" --port "${1:-8090}"
fi
exec simulation/out/web-server "${1:-8090}"
