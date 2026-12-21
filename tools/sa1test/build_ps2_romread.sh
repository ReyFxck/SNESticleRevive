#!/usr/bin/env bash
# Link the synthetic native SA-1 regression against the real EE objects.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
: "${PS2SDK:?Set PS2SDK to the PS2SDK installation}"
if [[ $# != 2 ]]; then
    echo "Usage: $0 <PS2 object directory> <output ELF>" >&2
    exit 2
fi
OBJ=$(realpath "$1")/snes/cpu
OUT=$(realpath -m "$2")
CC=${EE_CC:-mips64r5900el-ps2-elf-gcc}
TEMP=$(mktemp -d)
trap 'rm -rf "$TEMP"' EXIT
"$CC" -O2 -D_EE -DPS2 -DLSB_FIRST -DCODE_PLATFORM=3 -DCODE_DEBUG=0 -DCODE_PROFILE=0 \
    -I"$PS2SDK/ee/include" -I"$PS2SDK/common/include" \
    -I"$ROOT/src/common/base" -I"$ROOT/src/snes/core" -I"$ROOT/src/snes/cpu" \
    -I"$ROOT/src/common/debug" -I"$ROOT/src" \
    -c "$ROOT/tools/sa1test/ps2_romread_test.c" -o "$TEMP/romread.o"
"$CC" -o "$OUT" "$TEMP/romread.o" "$OBJ"/{sncpu,sncpu_c,sn65816,sn65816_plain,sn65816_sa1,sn65816_sa1_norom,sn65816_sa1host,sndisasm}.o \
    -L"$PS2SDK/ee/lib" -Wl,--gc-sections -lkernel
echo "OK -> $OUT"
