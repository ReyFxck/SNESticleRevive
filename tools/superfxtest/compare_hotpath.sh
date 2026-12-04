#!/usr/bin/env bash
# Pass a directory containing the previous sngsu.cpp and sngsu.h.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
BEFORE=$(CDPATH= cd -- "${1:?usage: compare_hotpath.sh PREVIOUS_CORE_DIRECTORY}" && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for deep in 0 1; do
    for variant in before after; do
        SRC=$ROOT/src/snes/core
        [[ $variant != before ]] || SRC=$BEFORE
        "${CXX:-g++}" -O2 -std=gnu++17 -fwrapv -fno-strict-aliasing -fsigned-char \
            -DSNDBG_LOG="$deep" -DSNDBG_DEEP="$deep" \
            -I"$SRC" -I"$ROOT/src/snes/core" -I"$ROOT/src/common/base" \
            "$ROOT/tools/superfxtest/hotpath_diff.cpp" "$SRC/sngsu.cpp" \
            -o "$TMP/$variant"
        "$TMP/$variant" | tee "$TMP/$variant.log"
        # Ignore wall-clock variability, not actual architectural state.
        sed -E 's/[0-9]+\.[0-9]+ s, /TIME, /' "$TMP/$variant.log" > "$TMP/$variant.state"
    done
    diff -u "$TMP/before.state" "$TMP/after.state"
    echo "PASS: equivalent GSU state (deep=$deep)"
done
