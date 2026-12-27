#!/usr/bin/env bash
# Keep native EE evidence separate from the downloadable packed ELF.
set -euo pipefail
cd "$(dirname "$0")/../.."
variant=${1:?usage: report_superfx_ee.sh release|diag1|diag1-hires|diag2|diag1-jit-cache|diag1-gsu-ref|diag1-gsu-span-ref|diag1-jit|diag1-gsu-pipeline|diag1-jit-trace|diag1-gsu-prefix|diag1-jit-direct|diag1-gsu-size|diag1-gsu-o3|diag1-gsu-range|diag1-gsu-texture|diag1-gsu-copy|diag1-gsu-texture-ref|diag1-gsu-edge|diag1-jit-compact|diag1-jit-slice|diag1-jit-rom-region|diag1-gsu-local-pc}
case "$variant" in release|diag1|diag1-hires|diag2|diag1-jit-cache|diag1-gsu-ref|diag1-gsu-span-ref|diag1-jit|diag1-gsu-pipeline|diag1-jit-trace|diag1-gsu-prefix|diag1-jit-direct|diag1-gsu-size|diag1-gsu-o3|diag1-gsu-range|diag1-gsu-texture|diag1-gsu-copy|diag1-gsu-texture-ref|diag1-gsu-edge|diag1-jit-compact|diag1-jit-slice|diag1-jit-rom-region|diag1-gsu-local-pc) ;; *) exit 2;; esac
build="$PWD/build/ci-$variant"
out="$PWD/ee-report/$variant"
mkdir -p "$out"
pick() {
    for name in "mips64r5900el-ps2-elf-$1" "ee-$1"; do
        if command -v "$name" >/dev/null 2>&1; then command -v "$name"; return; fi
        if [[ -x "${PS2DEV:-/nonexistent}/ee/bin/$name" ]]; then
            echo "$PS2DEV/ee/bin/$name"; return
        fi
    done
    echo "EE $1 not found" >&2
    return 1
}
cxx=$(pick g++)
objdump=$(pick objdump)
nm=$(pick nm)
size=$(pick size)
obj="$build/snes/core/sngsu.o"
test -s "$obj"
{
    git rev-parse HEAD
    "$cxx" --version
    "$objdump" --version
    "$size" -A "$obj"
} > "$out/toolchain.txt"
cp "$build/.meta/compile-mode.txt" "$out/compile-mode.txt"
"$objdump" -drC "$obj" > "$out/sngsu-disassembly.txt"
"$nm" -S --size-sort -C "$obj" > "$out/sngsu-symbols.txt"
# Include scheduler and compositor assembly without enlarging the release ELF.
for part in snes/core/snes snes/ppu/snppurender8 snes/ppu/snppublend_gs snes/apu/snspctimer snes/cpu/sncpu snes/core/sndma; do
    "$objdump" -drC "$build/$part.o" > "$out/${part##*/}-disassembly.txt"
done
test -s "$out/sngsu-disassembly.txt"

# Compact summary for comparing the actual code footprint, not runtime cost.
python3 tools/ci/summarize_ee_hotpaths.py "$out"/*-disassembly.txt > "$out/ee-hotpaths.txt"

# Always compile the tiny optional MMI fixture, even in a scalar default
# ELF. This checks actual EE assembler syntax without adding another ELF.
# Preserve the main report if the experimental probe fails.
probe=$(mktemp -d)
if "$cxx" -O2 -G0 -DCODE_PLATFORM=3 -DSNGSU_MMI_STORE=1 \
    -Isrc/common/base -Isrc/snes/core -c tools/superfxtest/mmi_store_fixture.cpp \
    -o "$probe/mmi-store.o" > "$out/mmi-probe.txt" 2>&1 &&
    "$objdump" -drC "$probe/mmi-store.o" > "$out/mmi-store-assembly.txt" &&
    grep -Eq '[[:space:]]pcpyld[[:space:]]' "$out/mmi-store-assembly.txt" &&
    grep -Eq '[[:space:]]sq[[:space:]]' "$out/mmi-store-assembly.txt" &&
    grep -Eq '[[:space:]]lq[[:space:]]' "$out/mmi-store-assembly.txt"; then
    echo "PASS: native MMI fixture assembled; runtime equivalence still unverified" >> "$out/mmi-probe.txt"
else
    echo "FAIL: optional MMI fixture did not assemble or expected opcodes were absent" >> "$out/mmi-probe.txt"
fi
rm -rf "$probe"
