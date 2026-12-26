#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
for diag in 0 1; do
    "${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-function \
        -DCODE_PLATFORM=1 -DCODE_DEBUG=0 -DCODE_PROFILE=0 -DSNDBG_LOG="$diag" \
        -Itools/diagtest -Isrc/modules/audio -Isrc/platform/ps2/system \
        -Isrc/common/base tools/diagtest/capture_test.c -o "$out/test"
    "$out/test"
done
