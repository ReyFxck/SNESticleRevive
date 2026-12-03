#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out=$(mktemp)
trap 'rm -f "$out"' EXIT
"${CXX:-c++}" -O2 -Wall -Wextra -Werror -DCODE_PLATFORM=1 -DCODE_DEBUG=0 \
  -I src/common/base -I src/snes/ppu tools/videotest/direct_probe_test.cpp -o "$out"
"$out"
