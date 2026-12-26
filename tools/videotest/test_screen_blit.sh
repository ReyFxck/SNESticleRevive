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

# Use the production GS list builder and FIFO against a host-only DMA/cache
# call recorder. No access to PS2 hardware or SDK is required.
stub=$(mktemp -d)
trap 'rm -f "$out"; rm -rf "$stub"' EXIT
cat > "$stub/kernel.h" <<'STUB'
void FlushCache(int op);
void SyncDCache(void *start, void *end);
STUB
"${CC:-cc}" -std=c99 -O2 -Wall -Wextra -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast \
    -I"$stub" -I"$root/tools/videotest" -I"$root/src/common/base" \
    -I"$root/src/platform/ps2/gs" -I"$root/src/platform/ps2/lowlevel" \
    "$root/tools/videotest/gpfifo_cache_test.c" "$root/src/platform/ps2/gs/gslist.c" \
    "$root/src/platform/ps2/gs/gpfifo.c" -o "$out"
"$out"
