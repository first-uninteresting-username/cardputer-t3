#!/usr/bin/env bash
# Builds and runs the host tests under the address and undefined-behaviour sanitizers.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p .pio
g++ -std=c++17 -Wall -Wextra -g -fsanitize=address,undefined -Isrc test/test_core.cpp src/core/*.cpp -o .pio/test_core
.pio/test_core
