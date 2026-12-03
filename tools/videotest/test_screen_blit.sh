#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
out=$(mktemp)
trap 'rm -f "$out"' EXIT
"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -O2 \
  -I"$root/tools/videotest" -I"$root/src/platform/ps2/gs" -I"$root/src/common/base" \
  "$root/tools/videotest/screen_blit_test.c" -o "$out"
"$out"
