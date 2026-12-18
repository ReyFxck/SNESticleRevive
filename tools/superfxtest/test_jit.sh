#!/usr/bin/env bash
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for trace in 0 1; do
    for force in 1 0; do
        "${CXX:-g++}" -O2 -std=gnu++17 -fwrapv -fno-strict-aliasing -fsigned-char \
            -DSNDBG_LOG=1 -DSNDBG_DEEP=0 -DSNGSU_JIT=1 -DSNGSU_JIT_TEST=1 -DSNGSU_JIT_FORCE="$force" -DSNGSU_LOCAL_PIPELINE="$trace" -DSNGSU_JIT_CONDITIONAL_CHAIN="$trace" \
            -I"$ROOT/src/snes/core" -I"$ROOT/src/common/base" \
            "$ROOT/tools/superfxtest/jit_test.cpp" "$ROOT/src/snes/core/sngsu.cpp" -o "$TMP/test"
        "$TMP/test"
    done
done
