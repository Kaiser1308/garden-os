#!/usr/bin/env sh
set -eu
cd "$(dirname "$0")/.."
bin=$(mktemp)
trap 'rm -f "$bin"' EXIT
for t in engine config tasks budget safety storage persist api http crypto gateway stop clock; do
  flags=""
  if [ "$t" = api ]; then flags=-DREPLAY_TEST; fi
  c++ $flags -std=c++11 -pthread -Wall -Wextra -Werror -fsanitize=address,undefined -Iinclude src/IrrigationEngine.cpp src/Config.cpp src/TaskQueue.cpp src/Scheduler.cpp src/Budget.cpp src/Safety.cpp src/Storage.cpp src/Json.cpp src/Api.cpp src/Http.cpp src/Crypto.cpp src/Gateway.cpp src/Provision.cpp src/RtcClock.cpp tests/test_$t.cpp -lcrypto -o "$bin"
  "$bin"
done
c++ -std=c++11 -Wall -Wextra -Werror -fsanitize=address,undefined -DARDUINO -Itests/stubs src/NvsInit.cpp tests/test_nvs.cpp -Wl,--wrap=nvs_flash_init -o "$bin"
"$bin"

sh simulation/web/run.sh --build-only
python3 -B tests/journal_host.py
c++ -std=c++11 -Wall -Wextra -Werror -Itests/watchdog -Iinclude tests/test_watchdog.cpp -o "$bin"
"$bin"
