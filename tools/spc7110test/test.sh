#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -Isrc/snes/core ${SPC7110_TEST_FLAGS:-} tools/spc7110test/spc7110_test.cpp -o "$out/test"
"$out/test"
