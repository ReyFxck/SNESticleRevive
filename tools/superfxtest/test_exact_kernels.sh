#!/usr/bin/env bash
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for kernels in 0 1; do
    "${CXX:-g++}" -O2 -std=gnu++17 -fwrapv -fno-strict-aliasing -fsigned-char \
        -DSNDBG_LOG=1 -DSNDBG_DEEP=0 -DSNGSU_JIT=0 \
        -DSNGSU_ISLAND_KERNEL="$kernels" -DSNGSU_LDW_KERNEL="$kernels" \
        -DSNGSU_FILL_EDGE_KERNEL="$kernels" -DSNGSU_DOOM_PLOT_KERNEL="$kernels" \
        -DSNGSU_PLOT_SPAN_KERNEL="$kernels" \
        -I"$ROOT/src/snes/core" -I"$ROOT/src/common/base" \
        "$ROOT/tools/superfxtest/exact_kernels_test.cpp" "$ROOT/src/snes/core/sngsu.cpp" \
        -o "$TMP/test"
    "$TMP/test" > "$TMP/$kernels.log"
done
diff -u "$TMP/0.log" "$TMP/1.log"
cat "$TMP/1.log"
echo "PASS: new exact kernels preserve guest state"
