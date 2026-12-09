#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
"${CXX:-c++}" -std=c++11 -O2 -Wall -Wextra -Werror -I src/snes/core ${ST010_TEST_FLAGS:-} tools/st010test/st010_test.cpp -o "$out/test"
"$out/test"
