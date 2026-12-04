#!/usr/bin/env bash
# Compare batched GO waiting against the original individual CPU boundaries.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for deep in 0 1; do
    "${CXX:-g++}" -O2 -std=gnu++17 -fwrapv -fno-strict-aliasing -fsigned-char \
        -DSNDBG_LOG="$deep" -DSNDBG_DEEP="$deep" \
        -I"$ROOT/src/snes/core" -I"$ROOT/src/common/base" \
        "$ROOT/tools/superfxtest/go_batch_test.cpp" "$ROOT/src/snes/core/sngsu.cpp" \
        -o "$TMP/go-batch"
    "$TMP/go-batch"
done
