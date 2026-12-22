#!/usr/bin/env bash
# Build the synthetic scheduler comparison against native Release objects.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
: "${PS2SDK:?Set PS2SDK to the PS2SDK installation}"
if [[ $# != 2 ]]; then
    echo "Usage: $0 <PS2 Release object directory> <output ELF>" >&2
    exit 2
fi
OBJ=$(realpath "$1")/snes
OUT=$(realpath -m "$2")
CXX=${EE_CXX:-mips64r5900el-ps2-elf-g++}
TEMP=$(mktemp -d)
trap 'rm -rf "$TEMP"' EXIT
"$CXX" -O2 -fno-exceptions -fno-rtti -D_EE -DPS2 -DLSB_FIRST \
    -DCODE_PLATFORM=3 -DCODE_DEBUG=0 -DCODE_PROFILE=0 \
    -I"$PS2SDK/ee/include" -I"$PS2SDK/common/include" \
    -I"$ROOT/src/common/base" -I"$ROOT/src/snes/core" -I"$ROOT/src/snes/cpu" \
    -I"$ROOT/src/common/debug" -I"$ROOT/src" \
    -c "$ROOT/tools/sa1test/ps2_scheduler_test.cpp" -o "$TEMP/scheduler.o"
"$CXX" -o "$OUT" "$TEMP/scheduler.o" "$OBJ/core/snsa1.o" \
    "$OBJ/cpu"/{sncpu,sncpu_c,sn65816,sn65816_plain,sn65816_sa1,sn65816_sa1_norom,sn65816_sa1host,sndisasm}.o \
    -L"$PS2SDK/ee/lib" -Wl,--gc-sections -lkernel
echo "OK -> $OUT"
