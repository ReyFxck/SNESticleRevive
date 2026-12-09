#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out="$(mktemp -d)"
trap 'rm -rf "$out"' EXIT
"${CXX:-c++}" -std=c++11 -O2 -Wall -Wextra -Werror -I src/snes/core ${SETA_TEST_FLAGS:-} tools/setatest/seta_test.cpp -o "$out/test"
"$out/test" "$@"
