#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
case "${1:-}" in
    release) diagnostics=0; target_profile=${CI_TARGET_PROFILE:-0}; filename=SNESticle.elf ;;
    diag1) diagnostics=1; target_profile=0; filename=SNESticle-diag1.elf ;;
    diag2) diagnostics=2; target_profile=0; filename=SNESticle-diag2.elf ;;
    diag1-gsu-ref) diagnostics=1; target_profile=0; filename=SNESticle-diag1-gsu-ref.elf ;;
    diag1-gsu-span-ref) diagnostics=1; target_profile=0; filename=SNESticle-diag1-gsu-span-ref.elf ;;
    diag1-gsu-local-pc) diagnostics=1; target_profile=0; filename=SNESticle-diag1-gsu-local-pc.elf ;;
    diag1-jit-rom-region) diagnostics=1; target_profile=0; filename=SNESticle-diag1-jit-rom-region.elf ;;
    diag1-jit-slice) diagnostics=1; target_profile=0; filename=SNESticle-diag1-jit-slice.elf ;;
    diag1-jit-compact) diagnostics=1; target_profile=0; filename=SNESticle-diag1-jit-compact.elf ;;
    diag1-jit) diagnostics=1; target_profile=0; filename=SNESticle-diag1-jit.elf ;;
    diag1-jit-full) diagnostics=1; target_profile=0; filename=SNESticle-diag1-jit-full.elf ;;
    diag1-gsu-pipeline) diagnostics=1; target_profile=0; filename=SNESticle-diag1-gsu-pipeline.elf ;;
    diag1-jit-trace) diagnostics=1; target_profile=0; filename=SNESticle-diag1-jit-trace.elf ;;
    diag1-gsu-prefix) diagnostics=1; target_profile=0; filename=SNESticle-diag1-gsu-prefix.elf ;;
    diag1-jit-direct) diagnostics=1; target_profile=0; filename=SNESticle-diag1-jit-direct.elf ;;
    diag1-jit-cond) diagnostics=1; target_profile=0; filename=SNESticle-diag1-jit-cond.elf ;;
    diag1-jit-plotmid) diagnostics=1; target_profile=0; filename=SNESticle-diag1-jit-plotmid.elf ;;
    diag1-gsu-size) diagnostics=1; target_profile=0; filename=SNESticle-diag1-gsu-size.elf ;;
    diag1-gsu-o3) diagnostics=1; target_profile=0; filename=SNESticle-diag1-gsu-o3.elf ;;
    diag1-gsu-range) diagnostics=1; target_profile=0; filename=SNESticle-diag1-gsu-range.elf ;;
    diag1-gsu-edge) diagnostics=1; target_profile=0; filename=SNESticle-diag1-gsu-edge.elf ;;
    diag1-gsu-copy) diagnostics=1; target_profile=0; filename=SNESticle-diag1-gsu-copy.elf ;;
    diag1-gsu-texture-ref) diagnostics=1; target_profile=0; filename=SNESticle-diag1-gsu-texture-ref.elf ;;
    diag1-gsu-texture) diagnostics=1; target_profile=0; filename=SNESticle-diag1-gsu-texture.elf ;;
    *) echo 'usage: build-variant.sh release|diag1|diag2|diag1-gsu-ref|diag1-gsu-span-ref|diag1-jit|diag1-jit-full|diag1-gsu-pipeline|diag1-jit-trace|diag1-gsu-prefix|diag1-jit-direct|diag1-jit-cond|diag1-jit-plotmid|diag1-gsu-size|diag1-gsu-o3|diag1-gsu-range|diag1-gsu-texture|diag1-gsu-copy|diag1-gsu-texture-ref|diag1-gsu-edge|diag1-jit-compact|diag1-jit-slice|diag1-jit-rom-region|diag1-gsu-local-pc' >&2; exit 2 ;;
esac
if [[ "$target_profile" != 0 && "$target_profile" != 1 ]]; then
    echo 'CI_TARGET_PROFILE must be 0 or 1' >&2; exit 2
fi
: "${PS2_PACKER_SRC_DIR:?PS2_PACKER_SRC_DIR is required}"
if [[ "$diagnostics" == 0 ]]; then
    : "${CI_PYTHON_ENV:?CI_PYTHON_ENV is required for release verification}"
fi
# Matrix runners have independent workspaces. Local repeated builds keep
# independent objects for each variant; the Makefile tracks source/header/flag changes.
build_dir="$PWD/build/ci-$1"
jobs=${CI_BUILD_JOBS:-$(nproc)}
if [[ ! "$jobs" =~ ^[1-9][0-9]*$ ]]; then
    echo 'CI_BUILD_JOBS must be a positive integer' >&2
    exit 2
fi
if [[ -z "${CI_BUILD_JOBS:-}" ]] && (( jobs > 4 )); then jobs=4; fi
echo "[ci] variant=$1 diagnostics=$diagnostics target_profile=$target_profile jobs=$jobs CPUs=$(nproc) launcher=${COMPILER_LAUNCHER:-none}"
start=$SECONDS
# Native PCSX2 A/B (Star Fox, frames 240–1560, 1440 matching source
# frames): the JIT increased GSU ticks by 11.33% and core ticks by 5.03%.
# Keep all default variants on the interpreter; JIT remains an opt-in experiment.
jit_default=0
jit_setting="${CI_GSU_JIT:-$jit_default}"
if [[ "$1" == diag1-jit || "$1" == diag1-jit-full || "$1" == diag1-jit-trace || "$1" == diag1-jit-direct || "$1" == diag1-jit-cond ]]; then jit_setting=1; fi
local_pipeline=${CI_GSU_LOCAL_PIPELINE:-0}; local_prefix=${CI_GSU_LOCAL_PREFIX:-0}; local_alu=${CI_GSU_LOCAL_ALU:-0}; conditional_chain=0; direct_trace=0; compact_dispatch=0; slice_only=0; rom_region=0; local_pc=${CI_GSU_LOCAL_PC:-0}; plot_mid=0; jit_link=${CI_GSU_JIT_LINK:-0}; jit_fallthrough=${CI_GSU_JIT_FALLTHROUGH:-0}; jit_layout=${CI_GSU_JIT_LAYOUT:-1}; jit_small=${CI_GSU_JIT_SMALL_TABLES:-0}; jit_full=${CI_GSU_JIT_FULL:-0}
if [[ "$1" == diag1-gsu-local-pc ]]; then local_pc=1; jit_setting=0; fi
if [[ "$1" == diag1-jit-rom-region ]]; then compact_dispatch=1; rom_region=1; jit_setting=1; fi
if [[ "$1" == diag1-jit-slice ]]; then compact_dispatch=1; slice_only=1; jit_setting=1; fi
if [[ "$1" == diag1-jit-compact ]]; then compact_dispatch=1; jit_setting=1; fi
if [[ "$1" == diag1-jit || "$1" == diag1-jit-full || "$1" == diag1-jit-trace || "$1" == diag1-jit-direct || "$1" == diag1-jit-cond ]]; then compact_dispatch=1; fi
opt_level=${CI_GSU_OPT_LEVEL:-2}
range_setting=${CI_GSU_FETCH_RANGE:-0}; texture_setting=${CI_GSU_TEXTURE_KERNEL:-1}; copy_setting=${CI_GSU_ROM_COPY_KERNEL:-0}; edge_setting=${CI_GSU_EDGE_KERNEL:-0}
if [[ "$1" == diag1-gsu-edge ]]; then edge_setting=1; jit_setting=0; fi
# Reference variants must not silently acquire the newly promoted kernel.
if [[ "$1" == diag1-gsu-texture-ref || "$1" == diag1-gsu-ref || "$1" == diag1-gsu-span-ref || "$1" == diag1-gsu-range ]]; then texture_setting=0; jit_setting=0; fi
if [[ "$1" == diag1-gsu-copy ]]; then copy_setting=1; jit_setting=0; fi
if [[ "$1" == diag1-gsu-range ]]; then range_setting=1; jit_setting=0; fi
if [[ "$1" == diag1-gsu-texture ]]; then texture_setting=1; jit_setting=0; fi
if [[ "$1" == diag1-gsu-size ]]; then opt_level=s; jit_setting=0; fi
if [[ "$1" == diag1-gsu-o3 ]]; then opt_level=3; jit_setting=0; fi
if [[ "$1" == diag1-gsu-pipeline || "$1" == diag1-jit-trace ]]; then local_pipeline=1; fi
if [[ "$1" == diag1-gsu-pipeline || "$1" == diag1-gsu-prefix ]]; then jit_setting=0; fi
if [[ "$1" == diag1-gsu-prefix ]]; then local_prefix=1; fi
if [[ "$1" == diag1-jit ]]; then direct_trace=1; conditional_chain=1; rom_region=1; jit_link=${CI_GSU_JIT_LINK:-1}; jit_fallthrough=${CI_GSU_JIT_FALLTHROUGH:-1}; fi
if [[ "$1" == diag1-jit-full ]]; then direct_trace=1; conditional_chain=1; rom_region=1; plot_mid=${CI_GSU_JIT_PLOT_MID:-1}; jit_link=${CI_GSU_JIT_LINK:-1}; jit_fallthrough=${CI_GSU_JIT_FALLTHROUGH:-1}; jit_full=1; fi
if [[ "$1" == diag1-jit-plotmid ]]; then direct_trace=1; conditional_chain=1; rom_region=1; compact_dispatch=1; plot_mid=1; jit_setting=1; fi
if [[ "$1" == diag1-jit-direct ]]; then direct_trace=1; fi
if [[ "$1" == diag1-jit-cond ]]; then conditional_chain=1; fi
if [[ "$1" == diag1-jit-trace ]]; then conditional_chain=1; fi
structural_setting="${CI_GSU_STRUCTURAL:-1}"
plot_setting="${CI_GSU_PLOT_SPANS:-1}"
mmi_setting="${CI_GSU_MMI_STORE:-1}"
if [[ "$1" == diag1-jit || "$1" == diag1-jit-compact || "$1" == diag1-jit-slice || "$1" == diag1-jit-trace || "$1" == diag1-gsu-pipeline || "$1" == diag1-gsu-prefix || "$1" == diag1-jit-direct || "$1" == diag1-jit-cond || "$1" == diag1-jit-plotmid || "$1" == diag1-gsu-size || "$1" == diag1-gsu-o3 ]]; then
    structural_setting=1; plot_setting=1; mmi_setting=1
fi
if [[ "$1" == diag1-gsu-span-ref ]]; then structural_setting=1; jit_setting=0; plot_setting=0; mmi_setting=0; fi
if [[ "$1" == diag1-gsu-ref ]]; then structural_setting=0; jit_setting=0; plot_setting=0; mmi_setting=0; fi
vu0_shadow=0
if [[ "$diagnostics" == 2 ]]; then vu0_shadow=${CI_VU0_SHADOW:-0}; fi
make OBJ_DIR="$build_dir" AUTO_INSTALL=no COLOR=0 build-begin
make -j"$jobs" --output-sync=target OBJ_DIR="$build_dir" AUTO_INSTALL=no COLOR=0 JOBS="$jobs" COMPILER_LAUNCHER="${COMPILER_LAUNCHER:-}" strip \
    BUILD_REVISION="${GITHUB_SHA:-$(git rev-parse HEAD 2>/dev/null || printf unknown)}" BUILD_VARIANT="$1" BUILD_RUN_ID="${GITHUB_RUN_ID:-local}.${GITHUB_RUN_ATTEMPT:-0}" \
    SNES_DIAGNOSTICS="$diagnostics" SNES_VU0_SHADOW="$vu0_shadow" PS2_BOOT_RECOVERY=0 \
    SNES_TARGET_PROFILE="$target_profile" SNGSU_OPT_LEVEL="$opt_level" SNSPC_C_OPT_LEVEL="${CI_SNSPC_C_OPT_LEVEL:-2}" \
    SNGSU_FETCH_RANGE="$range_setting" SNGSU_TEXTURE_KERNEL="$texture_setting" SNGSU_ROM_COPY_KERNEL="$copy_setting" SNGSU_EDGE_KERNEL="$edge_setting" SNGSU_JIT="$jit_setting" SNGSU_STRUCTURAL="$structural_setting" SNGSU_JIT_WIDE="${CI_GSU_JIT_WIDE:-1}" SNGSU_LOCAL_PC="$local_pc" SNGSU_LOCAL_PIPELINE="$local_pipeline" SNGSU_LOCAL_PREFIX="$local_prefix" SNGSU_LOCAL_ALU="$local_alu" SNGSU_SYNC_QUANTUM="${CI_GSU_SYNC_QUANTUM:-1024}" SNGSU_JIT_ROM_REGION="$rom_region" SNGSU_JIT_SLICE_ONLY="$slice_only" SNGSU_JIT_COMPACT_DISPATCH="$compact_dispatch" SNGSU_JIT_DIRECT_TRACE="$direct_trace" SNGSU_JIT_CONDITIONAL_CHAIN="$conditional_chain" SNGSU_JIT_PLOT_MID="$plot_mid" SNGSU_JIT_LINK="$jit_link" SNGSU_JIT_FALLTHROUGH="$jit_fallthrough" SNGSU_JIT_LAYOUT="$jit_layout" SNGSU_JIT_SMALL_TABLES="$jit_small" SNGSU_JIT_FULL="$jit_full" SNGSU_CACHED_BLOCKS="${CI_GSU_CACHED_BLOCKS:-1}" SNGSU_PLOT_SPANS="$plot_setting" SNGSU_MMI_STORE="$mmi_setting" SNGSU_REGISTER_SPAN="${CI_GSU_REGISTER_SPAN:-0}" PROFILE=0 PACK=0

echo "[ci] compile/link/strip: $((SECONDS-start))s"
make OBJ_DIR="$build_dir" COLOR=0 JOBS="$jobs" build-summary
if [[ "$diagnostics" == 0 ]]; then
    # Run symbol-dependent CPU/echo/voice checks on the linked ELF, but do not
    # upload it. The only delivered release is stripped and packed.
    verify_start=$SECONDS
    "$CI_PYTHON_ENV/bin/python" tools/cputest/check_ps2_cpu.py "$build_dir/SNESticle.elf"
    "$CI_PYTHON_ENV/bin/python" tools/cputest/check_ps2_echo.py "$build_dir/SNESticle.elf"
    "$CI_PYTHON_ENV/bin/python" tools/cputest/check_ps2_voice.py "$build_dir/SNESticle.elf"
    echo "[ci] native ELF verification: $((SECONDS-verify_start))s"
fi

mkdir -p artifacts
input="$build_dir/SNESticle.stripped.elf"
output="$PWD/artifacts/$filename"
# Run in the packer's directory, so its cached LZMA module and stub are found.
pack_start=$SECONDS
(cd "$PS2_PACKER_SRC_DIR" && ./ps2-packer "$input" "$output")
echo "[ci] pack: $((SECONDS-pack_start))s"
test -s "$output"
file "$output"
ls -lh "$output"
