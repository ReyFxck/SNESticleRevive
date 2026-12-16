#!/usr/bin/env bash
# Diagnostic instrumentation must not change the emulated GSU.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for diag in 0 1 2; do
    log=0; deep=0
    if [[ $diag != 0 ]]; then log=1; fi
    if [[ $diag == 2 ]]; then deep=1; fi
    "${CXX:-g++}" -O2 -std=gnu++17 -fwrapv -fno-strict-aliasing -fsigned-char \
        -DSNDBG_LOG="$log" -DSNDBG_DEEP="$deep" -DSNGSU_JIT=0 -DSNGSU_REGISTER_SPAN=0 \
        -I"$ROOT/src/snes/core" -I"$ROOT/src/common/base" \
        "$ROOT/tools/superfxtest/hotpath_diff.cpp" "$ROOT/src/snes/core/sngsu.cpp" \
        -o "$TMP/gsu-$diag"
    "$TMP/gsu-$diag" --guest-state > "$TMP/diag-$diag.log"
    # Benchmark state is deterministic; only the elapsed seconds may vary.
    sed -E 's/[0-9]+\.[0-9]+ s, /TIME, /' "$TMP/diag-$diag.log" > "$TMP/diag-$diag.state"
    if [[ $diag == 0 ]]; then
        cat "$TMP/diag-0.state"
    else
        diff -u "$TMP/diag-0.state" "$TMP/diag-$diag.state"
        echo "PASS: equivalent GSU guest state (release vs diag$diag)"
    fi
done
