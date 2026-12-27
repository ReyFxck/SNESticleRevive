#!/usr/bin/env bash
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for trace in ${SNGSU_JIT_TEST_VARIANTS:-0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15}; do
    local_pipeline=0; direct=0; conditional=0; local_prefix=0; local_alu=0; local_pc=0; compact=0; slice_only=0; rom_region=0; plot_mid=0; jit_link=0; jit_fallthrough=0; jit_layout=0; jit_small=0; jit_full=0; arena_words=196608; chain_words=32768
    # Combined Step locals (prefix+ALU+PC, no pipeline): exact combo
    # promoted for the interpreter; differential must cover it as built.
    if [[ $trace == 15 ]]; then compact=1; rom_region=1; jit_small=1; arena_words=32768; fi
    if [[ $trace == 14 ]]; then compact=1; rom_region=1; plot_mid=1; direct=1; conditional=1; jit_full=1; fi
    if [[ $trace == 13 ]]; then local_prefix=1; local_alu=1; local_pc=1; fi
    if [[ $trace == 5 ]]; then compact=1; rom_region=1; fi
    if [[ $trace == 6 ]]; then compact=1; rom_region=1; plot_mid=1; direct=1; conditional=1; fi
    if [[ $trace == 7 ]]; then compact=1; direct=1; fi
    if [[ $trace == 8 ]]; then compact=1; rom_region=1; plot_mid=1; direct=1; conditional=1; arena_words=32768; chain_words=8192; fi
    if [[ $trace == 9 ]]; then compact=1; rom_region=1; direct=1; conditional=1; jit_link=1; jit_fallthrough=1; fi
    if [[ $trace == 10 ]]; then compact=1; jit_link=1; fi
    if [[ $trace == 11 ]]; then compact=1; rom_region=1; direct=1; conditional=1; jit_link=1; jit_fallthrough=1; jit_layout=1; jit_small=1; arena_words=32768; chain_words=32768; fi
    if [[ $trace == 12 ]]; then compact=1; rom_region=1; direct=1; conditional=1; jit_link=1; jit_fallthrough=1; jit_layout=1; jit_full=1; fi
    if [[ $trace == 4 ]]; then compact=1; slice_only=1; fi
    if [[ $trace == 3 ]]; then compact=1; fi
    if [[ $trace == 1 ]]; then local_pipeline=1; conditional=1; local_prefix=1; local_alu=1; fi
    if [[ $trace == 2 ]]; then direct=1; conditional=1; fi
    for force in 1 0; do
        "${CXX:-g++}" -O2 -std=gnu++17 -fwrapv -fno-strict-aliasing -fsigned-char \
            -DSNDBG_LOG=1 -DSNDBG_DEEP=0 -DSNGSU_JIT=1 -DSNGSU_JIT_TEST=1 -DSNGSU_JIT_FORCE="$force" -DSNGSU_LOCAL_PIPELINE="$local_pipeline" -DSNGSU_JIT_CONDITIONAL_CHAIN="$conditional" -DSNGSU_LOCAL_PREFIX="$local_prefix" -DSNGSU_LOCAL_ALU="$local_alu" -DSNGSU_LOCAL_PC="$local_pc" -DSNGSU_JIT_DIRECT_TRACE="$direct" -DSNGSU_JIT_ROM_REGION="$rom_region" -DSNGSU_JIT_SLICE_ONLY="$slice_only" -DSNGSU_JIT_COMPACT_DISPATCH="$compact" -DSNGSU_JIT_PLOT_MID="$plot_mid" -DSNGSU_JIT_LINK="$jit_link" -DSNGSU_JIT_FALLTHROUGH="$jit_fallthrough" -DSNGSU_JIT_LAYOUT="$jit_layout" -DSNGSU_JIT_SMALL_TABLES="$jit_small" -DSNGSU_JIT_FULL="$jit_full" -DSNGSU_JIT_ARENA_WORDS="$arena_words" -DSNGSU_JIT_CHAIN_WORDS="$chain_words" \
            -I"$ROOT/src/snes/core" -I"$ROOT/src/common/base" \
            "$ROOT/tools/superfxtest/jit_test.cpp" "$ROOT/src/snes/core/sngsu.cpp" -o "$TMP/test"
        "$TMP/test"
    done
done
