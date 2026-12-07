#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
flags=(-std=c++17 -O2 -Wall -Wextra -Werror -Isrc/common/base -Isrc/snes/core)
# Allow caller-provided sanitizer flags.
${CXX:-c++} "${flags[@]}" ${DSP4_TEST_FLAGS:-} tools/dsp4test/dsp4_test.cpp src/snes/core/sndsp4.cpp src/snes/core/dsp4/Dsp4.cpp -o "$out/adapter"
"$out/adapter"
${CXX:-c++} "${flags[@]}" ${DSP4_TEST_FLAGS:-} tools/dsp4test/upstream_state_test.cpp src/snes/core/dsp4/Dsp4.cpp -o "$out/upstream"
"$out/upstream"
python3 tools/dsp4_map_test.py
