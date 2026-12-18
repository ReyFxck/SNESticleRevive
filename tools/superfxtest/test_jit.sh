#!/usr/bin/env bash
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for trace in 0 1 2 3 4 5; do
    local_pipeline=0; direct=0; conditional=0; local_prefix=0; local_alu=0; compact=0; slice_only=0; rom_region=0
    if [[ $trace == 5 ]]; then compact=1; rom_region=1; fi
    if [[ $trace == 4 ]]; then compact=1; slice_only=1; fi
    if [[ $trace == 3 ]]; then compact=1; fi
    if [[ $trace == 1 ]]; then local_pipeline=1; conditional=1; local_prefix=1; local_alu=1; fi
    if [[ $trace == 2 ]]; then direct=1; conditional=1; fi
    for force in 1 0; do
        "${CXX:-g++}" -O2 -std=gnu++17 -fwrapv -fno-strict-aliasing -fsigned-char \
            -DSNDBG_LOG=1 -DSNDBG_DEEP=0 -DSNGSU_JIT=1 -DSNGSU_JIT_TEST=1 -DSNGSU_JIT_FORCE="$force" -DSNGSU_LOCAL_PIPELINE="$local_pipeline" -DSNGSU_JIT_CONDITIONAL_CHAIN="$conditional" -DSNGSU_LOCAL_PREFIX="$local_prefix" -DSNGSU_LOCAL_ALU="$local_alu" -DSNGSU_JIT_DIRECT_TRACE="$direct" -DSNGSU_JIT_ROM_REGION="$rom_region" -DSNGSU_JIT_SLICE_ONLY="$slice_only" -DSNGSU_JIT_COMPACT_DISPATCH="$compact" \
            -I"$ROOT/src/snes/core" -I"$ROOT/src/common/base" \
            "$ROOT/tools/superfxtest/jit_test.cpp" "$ROOT/src/snes/core/sngsu.cpp" -o "$TMP/test"
        "$TMP/test"
    done
done
