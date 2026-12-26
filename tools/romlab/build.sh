#!/usr/bin/env bash
set -euo pipefail

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
OUT="$ROOT/tools/romlab"
CC=${CC:-cc}
CXX=${CXX:-c++}
SANITIZE=${ROMLAB_SANITIZE:-0}
DIAGNOSTICS=${ROMLAB_DIAGNOSTICS:-0}
TARGET_PROFILE=${ROMLAB_TARGET_PROFILE:-0}
GSU_BLOCKS=${ROMLAB_GSU_BLOCKS:-1}
GSU_BIT_POLL=${ROMLAB_GSU_BIT_POLL:-1}
GSU_STOP_FREE_QUANTUM=${ROMLAB_GSU_STOP_FREE_QUANTUM:-1}
GSU_MOVE_PAIR=${ROMLAB_GSU_MOVE_PAIR:-1}
if [[ ! "$GSU_STOP_FREE_QUANTUM" =~ ^[01]$ || ! "$GSU_MOVE_PAIR" =~ ^[01]$ ]]; then
    echo "ROMLAB_GSU_STOP_FREE_QUANTUM / MOVE_PAIR must be 0 or 1" >&2; exit 2
fi
GSU_IRQ_MASKED_QUANTUM=${ROMLAB_GSU_IRQ_MASKED_QUANTUM:-1024}
if [[ ! "$GSU_IRQ_MASKED_QUANTUM" =~ ^[0-9]+$ ]]; then echo "ROMLAB_GSU_IRQ_MASKED_QUANTUM must be numeric" >&2; exit 2; fi
if [[ ! "$GSU_BIT_POLL" =~ ^[01]$ ]]; then echo "ROMLAB_GSU_BIT_POLL must be 0 or 1" >&2; exit 2; fi
GSU_REGISTER_SPAN=${ROMLAB_GSU_REGISTER_SPAN:-0}
GSU_JIT=${ROMLAB_GSU_JIT:-0}
GSU_FETCH_RANGE=${ROMLAB_GSU_FETCH_RANGE:-0}
GSU_TEXTURE_KERNEL=${ROMLAB_GSU_TEXTURE_KERNEL:-1}
GSU_ROM_COPY_KERNEL=${ROMLAB_GSU_ROM_COPY_KERNEL:-0}
GSU_EDGE_KERNEL=${ROMLAB_GSU_EDGE_KERNEL:-0}
GSU_LOCAL_PC=${ROMLAB_GSU_LOCAL_PC:-0}
GSU_LOCAL_PIPELINE=${ROMLAB_GSU_LOCAL_PIPELINE:-0}
GSU_LOCAL_PREFIX=${ROMLAB_GSU_LOCAL_PREFIX:-0}
GSU_LOCAL_ALU=${ROMLAB_GSU_LOCAL_ALU:-0}
GSU_ROM_REGION=${ROMLAB_GSU_ROM_REGION:-0}
GSU_SLICE_ONLY=${ROMLAB_GSU_SLICE_ONLY:-0}
GSU_COMPACT_DISPATCH=${ROMLAB_GSU_COMPACT_DISPATCH:-0}
GSU_DIRECT_TRACE=${ROMLAB_GSU_DIRECT_TRACE:-0}
GSU_CONDITIONAL_CHAIN=${ROMLAB_GSU_CONDITIONAL_CHAIN:-0}
GSU_OPT_LEVEL=${ROMLAB_GSU_OPT_LEVEL:-2}
BG_CACHE=${ROMLAB_BG_CACHE:-1}
BG_CACHE_OPT=${ROMLAB_BG_CACHE_OPT:-1}
BG_CACHE_MODE2_NORMAL=${ROMLAB_BG_CACHE_MODE2_NORMAL:-1}
BG_CHR_CACHE=${ROMLAB_BG_CHR_CACHE:-1}
OBJ_CACHE=${ROMLAB_OBJ_CACHE:-1}
BG_CACHE_WAYS=${ROMLAB_BG_CACHE_WAYS:-2}
BUILD_TAG=${ROMLAB_BUILD_TAG:-}
TRACE_HANDLED_IO=${ROMLAB_TRACE_HANDLED_IO:-0}

if [[ "$BG_CACHE" != 0 && "$BG_CACHE" != 1 ]]; then
    echo "ROMLAB_BG_CACHE must be 0 or 1" >&2
    exit 2
fi
if [[ ! "$BG_CACHE_OPT" =~ ^[01]$ || ! "$BG_CACHE_MODE2_NORMAL" =~ ^[01]$ ]]; then
    echo "Mode 2 cache options must be 0 or 1" >&2; exit 2
fi
if [[ ! "$GSU_OPT_LEVEL" =~ ^[23s]$ ]]; then
    echo "ROMLAB_GSU_OPT_LEVEL must be 2, 3, or s" >&2; exit 2
fi
if [[ ! "$GSU_FETCH_RANGE" =~ ^[01]$ || ! "$GSU_TEXTURE_KERNEL" =~ ^[01]$ || ! "$GSU_ROM_COPY_KERNEL" =~ ^[01]$ || ! "$GSU_EDGE_KERNEL" =~ ^[01]$ ]]; then
    echo "ROMLAB_GSU_FETCH_RANGE / TEXTURE_KERNEL / ROM_COPY_KERNEL / EDGE_KERNEL must be 0 or 1" >&2; exit 2
fi
if [[ ! "$GSU_ROM_REGION" =~ ^[01]$ ]]; then
    echo "ROMLAB_GSU_ROM_REGION must be 0 or 1" >&2; exit 2
fi
if [[ ! "$GSU_SLICE_ONLY" =~ ^[01]$ ]]; then
    echo "ROMLAB_GSU_SLICE_ONLY must be 0 or 1" >&2; exit 2
fi
if [[ ! "$GSU_COMPACT_DISPATCH" =~ ^[01]$ ]]; then
    echo "ROMLAB_GSU_COMPACT_DISPATCH must be 0 or 1" >&2; exit 2
fi
if [[ ! "$GSU_LOCAL_PC" =~ ^[01]$ ]]; then
    echo "ROMLAB_GSU_LOCAL_PC must be 0 or 1" >&2; exit 2
fi
if [[ ! "$GSU_LOCAL_PIPELINE" =~ ^[01]$ || ! "$GSU_CONDITIONAL_CHAIN" =~ ^[01]$ || ! "$GSU_LOCAL_PREFIX" =~ ^[01]$ || ! "$GSU_LOCAL_ALU" =~ ^[01]$ || ! "$GSU_DIRECT_TRACE" =~ ^[01]$ ]]; then
    echo "ROMLAB_GSU_LOCAL_PIPELINE / LOCAL_PREFIX / LOCAL_ALU / DIRECT_TRACE / CONDITIONAL_CHAIN must be 0 or 1" >&2; exit 2
fi
if [[ ! "$GSU_JIT" =~ ^[01]$ ]]; then
    echo "ROMLAB_GSU_JIT must be 0 or 1" >&2; exit 2
fi
if [[ ! "$GSU_REGISTER_SPAN" =~ ^[01]$ ]]; then
    echo "ROMLAB_GSU_REGISTER_SPAN must be 0 or 1" >&2; exit 2
fi
if [[ "$GSU_BLOCKS" != 0 && "$GSU_BLOCKS" != 1 ]]; then
    echo "ROMLAB_GSU_BLOCKS must be 0 or 1" >&2
    exit 1
fi
if [[ "$DIAGNOSTICS" != 0 && "$DIAGNOSTICS" != 1 && "$DIAGNOSTICS" != 2 ]]; then
    echo "ROMLAB_DIAGNOSTICS must be 0, 1 or 2" >&2
    exit 2
fi
if [[ ! "$TARGET_PROFILE" =~ ^[01]$ ]] || [[ "$TARGET_PROFILE" == 1 && "$DIAGNOSTICS" != 0 ]]; then
    echo "ROMLAB_TARGET_PROFILE must be 0 or 1 (1 requires diagnostics=0)" >&2
    exit 2
fi
if [[ "$BG_CHR_CACHE" != 0 && "$BG_CHR_CACHE" != 1 ]]; then
    echo "ROMLAB_BG_CHR_CACHE must be 0 or 1" >&2
    exit 2
fi
if [[ "$OBJ_CACHE" != 0 && "$OBJ_CACHE" != 1 ]]; then
    echo "ROMLAB_OBJ_CACHE must be 0 or 1" >&2
    exit 2
fi
if [[ "$BG_CACHE_WAYS" != 1 && "$BG_CACHE_WAYS" != 2 ]]; then
    echo "ROMLAB_BG_CACHE_WAYS must be 1 or 2" >&2
    exit 2
fi
if [[ "$TRACE_HANDLED_IO" != 0 && "$TRACE_HANDLED_IO" != 1 ]]; then
    echo "ROMLAB_TRACE_HANDLED_IO must be 0 or 1" >&2
    exit 2
fi
if [[ -n "$BUILD_TAG" && ! "$BUILD_TAG" =~ ^[A-Za-z0-9._-]+$ ]]; then
    echo "ROMLAB_BUILD_TAG contains unsupported characters" >&2
    exit 2
fi

if [[ "$SANITIZE" == 1 ]]; then
    BUILD="$OUT/.build-sanitize${BUILD_TAG:+-$BUILD_TAG}"
    TARGET="$OUT/romlab-sanitize${BUILD_TAG:+-$BUILD_TAG}"
else
    BUILD="$OUT/.build${BUILD_TAG:+-$BUILD_TAG}"
    TARGET="$OUT/romlab${BUILD_TAG:+-$BUILD_TAG}"
fi

mkdir -p "$BUILD"

DEFS=(
    -DCODE_PLATFORM=1
    -DCODE_DEBUG=0
    -DCODE_PROFILE=0
    -DSNGSU_CACHED_BLOCKS="$GSU_BLOCKS"
    -DSNGSU_BIT_POLL="$GSU_BIT_POLL"
    -DSNGSU_STOP_FREE_QUANTUM="$GSU_STOP_FREE_QUANTUM"
    -DSNGSU_MOVE_PAIR="$GSU_MOVE_PAIR"
    -DSNGSU_IRQ_MASKED_QUANTUM="$GSU_IRQ_MASKED_QUANTUM"
    -DSNGSU_REGISTER_SPAN="$GSU_REGISTER_SPAN"
    -DSNGSU_JIT="$GSU_JIT"
    -DSNGSU_JIT_TEST="$GSU_JIT"
    -DSNGSU_FETCH_RANGE="$GSU_FETCH_RANGE"
    -DSNGSU_TEXTURE_KERNEL="$GSU_TEXTURE_KERNEL"
    -DSNGSU_ROM_COPY_KERNEL="$GSU_ROM_COPY_KERNEL"
    -DSNGSU_EDGE_KERNEL="$GSU_EDGE_KERNEL"
    -DSNGSU_LOCAL_PC="$GSU_LOCAL_PC"
    -DSNGSU_LOCAL_PIPELINE="$GSU_LOCAL_PIPELINE"
    -DSNGSU_LOCAL_PREFIX="$GSU_LOCAL_PREFIX"
    -DSNGSU_LOCAL_ALU="$GSU_LOCAL_ALU"
    -DSNGSU_JIT_ROM_REGION="$GSU_ROM_REGION"
    -DSNGSU_JIT_SLICE_ONLY="$GSU_SLICE_ONLY"
    -DSNGSU_JIT_COMPACT_DISPATCH="$GSU_COMPACT_DISPATCH"
    -DSNGSU_JIT_DIRECT_TRACE="$GSU_DIRECT_TRACE"
    -DSNGSU_JIT_CONDITIONAL_CHAIN="$GSU_CONDITIONAL_CHAIN"
    -DSNDBG_LOG="$([[ "$DIAGNOSTICS" == 0 ]] && echo 0 || echo 1)"
    -DSNDBG_DEEP="$([[ "$DIAGNOSTICS" == 2 ]] && echo 1 || echo 0)"
    -DSNES_TARGET_PROFILE="$TARGET_PROFILE"
    -DSNESTICLE_ROMLAB=1
    -DSNPPU_OBJ_CACHE="$OBJ_CACHE"
    -DSNPPU_BG_CHR_CACHE="$BG_CHR_CACHE"
    -DSNPPU_BG_CACHE="$BG_CACHE"
    -DSNPPU_BG_CACHE_OPT="$BG_CACHE_OPT"
    -DSNPPU_BG_CACHE_MODE2_NORMAL="$BG_CACHE_MODE2_NORMAL"
    -DSNPPU_BG_LINE_CACHE_WAYS="$BG_CACHE_WAYS"
    -DROMLAB_TRACE_HANDLED_IO="$TRACE_HANDLED_IO"
)

INCLUDES=(
    -I"$ROOT/src"
    -I"$ROOT/src/app"
    -I"$ROOT/src/common/base"
    -I"$ROOT/src/common/debug"
    -I"$ROOT/src/common/io"
    -I"$ROOT/src/common/render"
    -I"$ROOT/src/snes"
    -I"$ROOT/src/snes/apu"
    -I"$ROOT/src/snes/core"
    -I"$ROOT/src/snes/cpu"
    -I"$ROOT/src/snes/ppu"
    -I"$ROOT/src/snes/rom"
    -I"$ROOT/src/snes/state"
)

CFLAGS=(-O2 -g -ffunction-sections -fdata-sections -fno-strict-aliasing -fwrapv)
CXXFLAGS=(-O2 -g -std=gnu++17 -ffunction-sections -fdata-sections -fno-strict-aliasing -fwrapv)
LDFLAGS=(-Wl,--gc-sections)
WARNINGS=(-Wall -Wextra -Wformat=2 -Wno-unused-parameter
          -Wno-unused-variable -Wno-unused-function -Wno-sign-compare
          -Wno-missing-field-initializers)
CFLAGS+=("${WARNINGS[@]}")
CXXFLAGS+=("${WARNINGS[@]}")

if [[ "$SANITIZE" == 1 ]]; then
    CFLAGS+=(-O1 -fsanitize=address,undefined -fno-omit-frame-pointer)
    CXXFLAGS+=(-O1 -fsanitize=address,undefined -fno-omit-frame-pointer)
    LDFLAGS+=(-fsanitize=address,undefined)
fi

C_SOURCES=(
    src/snes/cpu/sncpu.c
    src/snes/cpu/sncpu_c.c
    src/snes/cpu/sndisasm.c
    src/snes/apu/snspcbrr.c
    src/snes/apu/snspc.c
    src/snes/apu/snspc_c.c
    src/snes/apu/snspcdisasm.c
    src/snes/apu/snspcrom.c
)

CPP_SOURCES=(
    src/app/emurom.cpp
    src/app/emusys.cpp
    src/common/base/console.cpp
    src/common/base/dataio.cpp
    src/common/base/pixelformat.cpp
    src/common/render/mixbuffer.cpp
    src/common/render/rendersurface.cpp
    src/common/render/surface.cpp
    src/snes/core/sncx4.cpp
    src/snes/core/sndma.cpp
    src/snes/core/sndsp1.cpp
    src/snes/core/sndsp2.cpp
    src/snes/core/sndsp4.cpp
    src/snes/core/dsp4/Dsp4.cpp
    src/snes/core/snes.cpp
    src/snes/core/snesreg.cpp
    src/snes/core/sngsu.cpp
    src/snes/core/snio.cpp
    src/snes/core/snmask128.cpp
    src/snes/core/snmemmap.cpp
    src/snes/core/snobc1.cpp
    src/snes/core/snsa1.cpp
    src/snes/core/snsdd1.cpp
    src/snes/core/snsrtc.cpp
    src/snes/ppu/snppu.cpp
    src/snes/ppu/snppubg.cpp
    src/snes/ppu/snppublend_c.cpp
    src/snes/ppu/snppucolor.cpp
    src/snes/ppu/snppuobj.cpp
    src/snes/ppu/snppurender.cpp
    src/snes/ppu/snppurender8.cpp
    src/snes/rom/snrom.cpp
    src/snes/apu/snspcdsp.cpp
    src/snes/apu/snspcio.cpp
    src/snes/apu/snspcmix.cpp
    src/snes/apu/snspctimer.cpp
    src/snes/state/snstate.cpp
    tools/romlab/input_movie.cpp
    tools/romlab/romlab_hooks.cpp
    tools/romlab/state_io.cpp
    tools/romlab/trace.cpp
    tools/romlab/romlab.cpp
)

# Independent translation units can compile concurrently; preserve link order
# and wait for every compiler (including failures) before linking.
jobs=${ROMLAB_JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)}
if [[ ! "$jobs" =~ ^[1-9][0-9]*$ ]]; then
    echo "ROMLAB_JOBS must be a positive integer" >&2
    exit 2
fi
if [[ -z "${ROMLAB_JOBS:-}" ]] && (( jobs > 4 )); then jobs=4; fi
echo "[romlab] jobs=$jobs"
OBJECTS=()
pids=()
failed=0
reap_one() {
    if ! wait "${pids[0]}"; then failed=1; fi
    pids=("${pids[@]:1}")
}
launch() {
    "$@" &
    pids+=("$!")
    if (( ${#pids[@]} >= jobs )); then reap_one; fi
}
for source in "${C_SOURCES[@]}"; do
    object="$BUILD/${source//\//_}.o"
    launch "$CC" "${CFLAGS[@]}" "${DEFS[@]}" "${INCLUDES[@]}" \
        -c "$ROOT/$source" -o "$object"
    OBJECTS+=("$object")
done

for source in "${CPP_SOURCES[@]}"; do
    object="$BUILD/${source//\//_}.o"
    extra_flags=()
    if [[ "$source" == src/snes/core/sngsu.cpp && "$SANITIZE" == 0 ]]; then
        extra_flags+=("-O$GSU_OPT_LEVEL")
    fi
    launch "$CXX" "${CXXFLAGS[@]}" "${extra_flags[@]}" "${DEFS[@]}" "${INCLUDES[@]}" \
        -c "$ROOT/$source" -o "$object"
    OBJECTS+=("$object")
done

while (( ${#pids[@]} )); do reap_one; done
if (( failed )); then exit 1; fi

"$CXX" "${LDFLAGS[@]}" "${OBJECTS[@]}" -lz -o "$TARGET"
echo "OK -> $TARGET"
