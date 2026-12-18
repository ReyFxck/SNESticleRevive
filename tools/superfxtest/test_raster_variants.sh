#!/usr/bin/env bash
# A/B guest-state equality for each optional fetch/raster backend and their combination.
# No proprietary ROMs or BIOS required.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for diag in 0 1 2; do
    log=$((diag>0)); deep=$((diag>1))
    for variant in base range texture both copy raster edge all local-pc; do
        range=0; texture=0; copy=0; edge=0; local_pc=0
        if [[ $variant == local-pc ]]; then local_pc=1; texture=1; fi
        if [[ $variant == range || $variant == both ]]; then range=1; fi
        if [[ $variant == texture || $variant == both || $variant == raster || $variant == all ]]; then texture=1; fi
        if [[ $variant == copy || $variant == raster || $variant == all ]]; then copy=1; fi
        if [[ $variant == edge || $variant == all ]]; then edge=1; fi
        "${CXX:-g++}" -O2 -std=gnu++17 -fwrapv -fno-strict-aliasing -fsigned-char \
            -DSNDBG_LOG="$log" -DSNDBG_DEEP="$deep" -DSNGSU_LOCAL_PC="$local_pc" -DSNGSU_FETCH_RANGE="$range" -DSNGSU_TEXTURE_KERNEL="$texture" -DSNGSU_ROM_COPY_KERNEL="$copy" -DSNGSU_EDGE_KERNEL="$edge" \
            -I"$ROOT/src/snes/core" -I"$ROOT/src/common/base" \
            "$ROOT/tools/superfxtest/hotpath_diff.cpp" "$ROOT/src/snes/core/sngsu.cpp" \
            -o "$TMP/$variant-$diag"
        "$TMP/$variant-$diag" > "$TMP/$variant-$diag.log"
        sed -E 's/[0-9]+\.[0-9]+ s, /TIME, /' "$TMP/$variant-$diag.log" > "$TMP/$variant-$diag.state"
        if [[ $variant != base ]]; then diff -u "$TMP/base-$diag.state" "$TMP/$variant-$diag.state"; fi
        echo "PASS: $variant, diag=$diag"
    done
done
