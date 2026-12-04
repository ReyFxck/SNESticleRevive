#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
out=$(mktemp)
trap 'rm -f "$out"' EXIT
for hires in 0 1; do
"${CC:-cc}" -DSNES_CARRIER_NATIVE_HIRES="$hires" -std=c99 -Wall -Wextra -Werror -O2 \
  -I"$root/tools/videotest" -I"$root/src/platform/ps2/gs" \
  "$root/tools/videotest/screen_blit_test.c" -o "$out"
"$out"
done

bash "$root/tools/videotest/test_direct_probe.sh"

"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -O2 \
  -I"$root/src/platform/ps2/gs" "$root/tools/videotest/raster_trace_test.c" -o "$out"
"$out"
