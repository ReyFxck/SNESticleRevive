#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
flags=(-std=c++17 -O2 -Wall -Wextra -Werror -Isrc/common/base -Isrc/snes/core)
"${CXX:-c++}" "${flags[@]}" ${DSP3_TEST_FLAGS:-} tools/dsp3test/dsp3_test.cpp -o "$out/test"
"$out/test"
if [[ $# -eq 1 ]]; then
    "${CXX:-c++}" "${flags[@]}" ${DSP3_TEST_FLAGS:-} tools/dsp3test/oracle.cpp -o "$out/oracle"
    "$out/oracle" "$1"
fi
