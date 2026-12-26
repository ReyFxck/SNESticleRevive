#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
"${CXX:-c++}" -std=c++11 -O2 -Wall -Wextra -Werror ${CX4_TEST_FLAGS:-} \
    -DCODE_PLATFORM=1 -DCODE_DEBUG=0 -DCODE_PROFILE=0 \
    -I src/common/base -I src/snes/core \
    tools/cx4test/cx4_test.cpp src/snes/core/sncx4.cpp -o "$out/test"
"$out/test"
