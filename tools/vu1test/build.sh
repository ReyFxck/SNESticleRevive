#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
: "${PS2SDK:?PS2SDK required}"
out="${1:-/tmp/revive-vu1-probe}"
mkdir -p "$out"
out=$(realpath "$out")
dvp-as quad_expand.vsm -o "$out/quad.vu.o"
mips64r5900el-ps2-elf-objcopy -O binary -j .vutext "$out/quad.vu.o" "$out/quad.bin"
python3 - "$out" <<'PY'
from pathlib import Path
import sys
out=Path(sys.argv[1]); b=(out/'quad.bin').read_bytes()
assert 0 < len(b) <= 255*8 and len(b)%8==0
(out/'quad_micro.h').write_text('static const unsigned char quad_micro[] = {'+','.join(map(str,b))+'};\n')
PY
mips64r5900el-ps2-elf-gcc -G0 -O2 -Wall -D_EE -DPS2 -I"$out" -I"$PS2SDK/common/include" -I"$PS2SDK/ee/include" \
    probe.c -L"$PS2SDK/ee/lib" -lpatches -lcglue -ldebug -lkernel -lc -o "$out/SNESticle-vu1-probe.elf"
