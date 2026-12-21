#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
bin=$(mktemp)
trap 'rm -f "$bin"' EXIT
c++ -std=c++11 -pthread -Wall -Wextra -Werror -DREPLAY_TEST -DSOCKET_TEST -Iinclude \
    $(ls src/*.cpp | grep -v src/main.cpp) simulation/web/server.cpp -lcrypto -o "$bin"
python3 tests/socket_api.py "$bin"
