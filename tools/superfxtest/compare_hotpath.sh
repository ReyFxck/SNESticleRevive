#!/usr/bin/env bash
# Pass a directory containing the previous sngsu.cpp and sngsu.h.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
BEFORE=$(CDPATH= cd -- "${1:?usage: compare_hotpath.sh PREVIOUS_CORE_DIRECTORY}" && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for diag in 0 1 2; do
    log=0; deep=0
    if [[ $diag != 0 ]]; then log=1; fi
    if [[ $diag == 2 ]]; then deep=1; fi
    for variant in before after; do
        SRC=$ROOT/src/snes/core
        [[ $variant != before ]] || SRC=$BEFORE
        "${CXX:-g++}" -O2 -std=gnu++17 -fwrapv -fno-strict-aliasing -fsigned-char \
            -DSNDBG_LOG="$log" -DSNDBG_DEEP="$deep" -DSNGSU_REGISTER_SPAN="${SNGSU_REGISTER_SPAN:-0}" -DSNGSU_JIT="${SNGSU_JIT:-0}" -DSNGSU_JIT_TEST="${SNGSU_JIT:-0}" -DSNGSU_JIT_FORCE="${SNGSU_JIT:-0}" \
            -I"$SRC" -I"$ROOT/src/snes/core" -I"$ROOT/src/common/base" \
            "$ROOT/tools/superfxtest/hotpath_diff.cpp" "$SRC/sngsu.cpp" \
            -o "$TMP/$variant"
        "$TMP/$variant" | tee "$TMP/$variant.log"
        # Ignore wall-clock variability, not actual architectural state.
        sed -E 's/[0-9]+\.[0-9]+ s, /TIME, /' "$TMP/$variant.log" > "$TMP/$variant.state"
    done
    diff -u "$TMP/before.state" "$TMP/after.state"
    echo "PASS: equivalent GSU state (diag=$diag)"
done
