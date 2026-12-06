#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out=$(mktemp)
trap 'rm -f "$out"' EXIT
${CXX:-c++} -std=c++11 -O2 -Wall -Wextra -Werror ${DSP4_TEST_FLAGS:-} \
  -Isrc/common/base -Isrc/snes/core tools/dsp4test/dsp4_test.cpp \
  src/snes/core/sndsp4.cpp -o "$out"
"$out" "$@"
python3 tools/dsp4_map_test.py
