#!/usr/bin/env bash
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for range in 0 1; do
    for local_pc in 0 1; do
        "${CXX:-g++}" -O2 -std=gnu++17 -fwrapv -fno-strict-aliasing -fsigned-char \
            -DSNDBG_LOG=1 -DSNDBG_DEEP=0 -DSNGSU_MOVE_PAIR=1 \
            -DSNGSU_FETCH_RANGE="$range" -DSNGSU_LOCAL_PC="$local_pc" \
            -I"$ROOT/src/snes/core" -I"$ROOT/src/common/base" \
            "$ROOT/tools/superfxtest/cache_dispatch_test.cpp" "$ROOT/src/snes/core/sngsu.cpp" \
            -o "$TMP/test"
        "$TMP/test"
    done
done
