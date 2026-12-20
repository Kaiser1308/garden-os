#!/usr/bin/env sh
# Virtual Hardware Lab runner (Velxio, self-hosted, QEMU ESP32). SIMULATION result only: not a hardware test.
# Needs: pio, docker, node >= 22. No account, token or Internet at run time once the image and PlatformIO packages are cached.
# Usage: sh simulation/run.sh [scenario.test.yaml ...]
# Exit: 0 = PASS, 1 = FAIL (built/ran and something is wrong), 2 = BLOCKED (could not run; NOTHING was proven). Report: simulation/out/report.{json,txt}
# env: VELXIO_URL (default http://127.0.0.1:3080) VELXIO_IMAGE (default: pinned digest below) VELXIO_CONTAINER (velxio) VELXIO_PORT (3080)
#      VELXIO_RECREATE=1 (replace a container with the wrong image/binding; named volumes keep the caches) SIM_ENV (esp32dev)
set -u
cd "$(dirname "$0")/.."
PORT=${VELXIO_PORT:-3080}
URL=${VELXIO_URL:-http://127.0.0.1:$PORT}
C=${VELXIO_CONTAINER:-velxio}
# Pinned by digest (the tag :master moves). Update deliberately, re-run all scenarios, record the new digest in docs/SIMULATION.md.
IMAGE=${VELXIO_IMAGE:-ghcr.io/davidmonterocrespo24/velxio@sha256:b224e20282c676bf7622c95cc710e6eabe9bc01341c891c87564035bcc060cd8}
blocked() { echo "BLOCKED: $1; simulation NOT run (this is not a pass)."; exit 2; }

command -v node >/dev/null 2>&1 || blocked "node not found (need >= 22)"
node -e 'process.exit(Number(process.versions.node.split(".")[0]) >= 22 ? 0 : 1)' || blocked "node $(node --version) is too old (need >= 22 for the built-in WebSocket)"
command -v pio >/dev/null 2>&1 || blocked "PlatformIO (pio) not found"
command -v docker >/dev/null 2>&1 || blocked "docker not found"
docker info >/dev/null 2>&1 || blocked "docker daemon not reachable"
echo "tools: node $(node --version), $(pio --version), $(docker --version)"

# Build both envs. A build failure is a real FAIL, not BLOCKED.
pio run -e esp32dev || { echo "FAIL: BUILD FAILED"; exit 1; }

# Container: bound to loopback only, named volumes so the multi-GB board-core/compiler caches survive recreation.
want_bind="127.0.0.1:$PORT"
if docker inspect "$C" >/dev/null 2>&1; then
  have_img=$(docker inspect --format '{{.Config.Image}}' "$C")
  have_bind=$(docker inspect --format '{{with (index .HostConfig.PortBindings "80/tcp")}}{{if eq (len .) 1}}{{(index . 0).HostIp}}:{{(index . 0).HostPort}}{{end}}{{end}}' "$C" 2>/dev/null)
  if [ "$have_img" != "$IMAGE" ] || [ "$have_bind" != "$want_bind" ]; then
    if [ "${VELXIO_RECREATE:-0}" = 1 ]; then
      echo "Recreating container $C (image '$have_img' binding '$have_bind' -> pinned image, binding $want_bind)"
      docker rm -f "$C" >/dev/null 2>&1 || blocked "cannot remove container $C"
    else
      blocked "container $C does not match the pinned image/loopback binding (has image '$have_img', binding '$have_bind'; want $want_bind). Re-run with VELXIO_RECREATE=1 (its old anonymous volumes are kept but unused) or choose another VELXIO_CONTAINER/VELXIO_PORT"
    fi
  fi
fi
if ! docker inspect "$C" >/dev/null 2>&1; then
  docker run -d --name "$C" -p "$want_bind:80" \
    -v "${C}-data:/app/data" -v "${C}-arduino15:/root/.arduino15" -v "${C}-arduino:/root/Arduino" \
    -v "${C}-ccache:/var/cache/ccache" -v "${C}-build:/var/lib/velxio-build" "$IMAGE" >/dev/null 2>&1 \
    || blocked "cannot create the Velxio container from $IMAGE (image missing locally and no Internet?)"
fi
if ! curl -fsS -o /dev/null "$URL/health" 2>/dev/null; then
  docker start "$C" >/dev/null 2>&1 || blocked "cannot start container $C"
  i=0
  until curl -fsS -o /dev/null "$URL/health" 2>/dev/null; do
    i=$((i+1)); [ "$i" -gt 90 ] && blocked "Velxio did not become ready at $URL (first start downloads board cores, can take minutes)"
    sleep 5
  done
fi
VELXIO_IMAGE_DIGEST=$(docker inspect --format '{{.Image}}' "$C" 2>/dev/null || echo unknown)
export VELXIO_IMAGE_DIGEST VELXIO_URL="$URL"

# SIM_ENV selects which PlatformIO binary is simulated (default esp32dev: the same 160 MHz artifact that is built for the board, Issue #3).
# SIM_ENV=esp32dev_240_diag is the old 240 MHz profile, a KNOWN FAIL in Velxio QEMU; use it only to reproduce that blocker (pio run -e esp32dev_240_diag first).
SIM_ENV=${SIM_ENV:-esp32dev}
export GARDEN_BUILD_DIR=${GARDEN_BUILD_DIR:-.pio/build/$SIM_ENV}
echo "NOTE: simulating the PlatformIO binary of env $SIM_ENV ($GARDEN_BUILD_DIR), the exact artifact built by 'pio run -e esp32dev' (160 MHz)."
node simulation/velxio/run.mjs "$@"
