#!/usr/bin/env sh
# Virtual Hardware Lab runner (Velxio, self-hosted, QEMU ESP32). SIMULATION result only: not a hardware test.
# Needs: pio, docker, node >= 22. No account, token or Internet at run time once the image is pulled.
# Usage: sh simulation/run.sh [scenario.test.yaml ...]     env: VELXIO_URL (default http://localhost:3080), VELXIO_IMAGE
set -u
cd "$(dirname "$0")/.."
URL=${VELXIO_URL:-http://localhost:3080}
IMAGE=${VELXIO_IMAGE:-ghcr.io/davidmonterocrespo24/velxio:master}
pio run || { echo "BUILD FAILED"; exit 1; }
# Sim-only env (identical sources/flags; CPU 160 MHz because Velxio QEMU cannot survive the 160->240 MHz switch). Never flash it.
pio run -e esp32dev_sim || { echo "BUILD FAILED (esp32dev_sim)"; exit 1; }
command -v node >/dev/null 2>&1 || { echo "BLOCKED: node >= 22 not found; simulation NOT run."; exit 2; }
command -v docker >/dev/null 2>&1 || { echo "BLOCKED: docker not found; simulation NOT run."; exit 2; }
if ! curl -fsS -o /dev/null "$URL/health" 2>/dev/null; then
  docker start velxio >/dev/null 2>&1 || docker run -d --name velxio -p 3080:80 -v velxio-data:/app/data "$IMAGE" >/dev/null 2>&1 || { echo "BLOCKED: cannot start the Velxio container; simulation NOT run."; exit 2; }
  i=0
  until curl -fsS -o /dev/null "$URL/health" 2>/dev/null; do
    i=$((i+1)); [ "$i" -gt 90 ] && { echo "BLOCKED: Velxio did not become ready (first start downloads board cores, can take minutes); simulation NOT run."; exit 2; }
    sleep 5
  done
fi
# SIM_ENV selects which PlatformIO env binary is simulated (default esp32dev_sim). SIM_ENV=esp32dev runs the exact 240 MHz production binary,
# which is a KNOWN FAIL in Velxio QEMU (Issue #3, docs/SIMULATION.md); use it only to reproduce that blocker.
SIM_ENV=${SIM_ENV:-esp32dev_sim}
export GARDEN_BUILD_DIR=${GARDEN_BUILD_DIR:-.pio/build/$SIM_ENV}
echo "NOTE: simulating the PlatformIO binary of env $SIM_ENV ($GARDEN_BUILD_DIR). The 240 MHz production env esp32dev is built but only esp32dev_sim (160 MHz) passes (see docs/SIMULATION.md)."
node simulation/velxio/run.mjs "$@"
