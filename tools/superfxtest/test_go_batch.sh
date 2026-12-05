#!/usr/bin/env bash
# Compare batched GO waiting against the original individual CPU boundaries.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for diag in 0 1 2; do
    log=0; deep=0
    if [[ $diag != 0 ]]; then log=1; fi
    if [[ $diag == 2 ]]; then deep=1; fi
    "${CXX:-g++}" -O2 -std=gnu++17 -fwrapv -fno-strict-aliasing -fsigned-char \
        -DSNDBG_LOG="$log" -DSNDBG_DEEP="$deep" \
        -I"$ROOT/src/snes/core" -I"$ROOT/src/common/base" \
        "$ROOT/tools/superfxtest/go_batch_test.cpp" "$ROOT/src/snes/core/sngsu.cpp" \
        -o "$TMP/go-batch"
    "$TMP/go-batch"
done
