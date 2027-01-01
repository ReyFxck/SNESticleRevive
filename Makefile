# Copyright (c) 1997-2004-2022 Icer Addis
# Re-Worked By ReyFxck, Claude Aí, ChatGPT
# Builds, packages and validates SNESticleRevive for PlayStation 2.

ISO_TOOL ?= $(firstword $(shell command -v mkisofs 2>/dev/null) $(shell command -v genisoimage 2>/dev/null) $(shell command -v xorriso 2>/dev/null))
PS2_PACKER_SRC_DIR ?= $(PS2DEV_CACHE_DIR)/ps2-packer-src
PS2_PACKER_REPO ?= https://github.com/ps2dev/ps2-packer.git
AUTO_INSTALL ?= ask
BUILD_OUTPUT_FILE ?= $(BUILD_META_DIR)/output.txt
ROMS ?=
BUILD_COPIED_FILE ?= $(BUILD_META_DIR)/copied.txt
BUILD_START_TEXT ?= $(BUILD_META_DIR)/start.txt
BUILD_START_EPOCH ?= $(BUILD_META_DIR)/start.epoch
BUILD_ERROR_FILE ?= $(BUILD_META_DIR)/error.list
BUILD_WARN_FILE ?= $(BUILD_META_DIR)/warn.list
BUILD_OK_FILE ?= $(BUILD_META_DIR)/ok.list
BUILD_TIMINGS_FILE ?= $(BUILD_META_DIR)/timings.tsv
BUILD_META_DIR ?= $(OBJ_DIR)/.meta
BUILD_CONFIG_FILE ?= $(BUILD_META_DIR)/compile-mode.txt
BUILD_TOTAL ?= $(words $(OBJS))
# VERBOSE=1 shows complete warnings/errors and compiler logs.
VERBOSE ?= 0
SHOW_WARN_LOG ?= $(VERBOSE)
# One-line summary width; unrestricted in verbose mode.
MSG_WIDTH ?= $(if $(filter 1,$(VERBOSE)),100000,58)
COLOR ?= 1
PS2DEV_CACHE_DIR ?= $(shell if [ -n "$$XDG_CACHE_HOME" ]; then printf "%s/ps2dev" "$$XDG_CACHE_HOME"; else printf "%s/.cache/ps2dev" "$$HOME"; fi)
PS2DEV_URL_ARM ?= https://github.com/ps2dev/ps2dev/releases/download/latest/ps2dev-ubuntu-22.04-arm.tar.gz
PS2DEV_URL_DEFAULT ?= https://github.com/ps2dev/ps2dev/releases/download/latest/ps2dev-ubuntu-latest.tar.gz
PS2DEV_URL ?= auto
PS2DEV_ARCHIVE ?= $(PS2DEV_ARCHIVE_DIR)/ps2dev-latest.tar.gz
PS2DEV_ARCHIVE_DIR ?= $(PS2DEV_CACHE_DIR)
PS2DEV_LOAD_LIMIT ?= $(PS2DEV_JOBS)
PS2DEV_JOBS ?= 1
PS2DEV_ENV ?= $(PS2DEV)/env.sh
PS2DEV_REF ?= master
PS2DEV_REPO ?= https://github.com/ps2dev/ps2dev.git
PS2DEV_BUILD_DIR ?= $(HOME)/.cache/snesticle-ps2dev
# Default to up to four workers (heavy Mesen C++ files need RAM).
# Inherit GNU make's existing jobserver when invoked with make -jN.
JOBS ?= $(shell n=$$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1); [ "$$n" -le 4 ] || n=4; echo "$$n")
JOBS := $(JOBS)
LOAD_LIMIT ?=
OUTPUT_SYNC ?= --output-sync=target
EFFECTIVE_JOBS = $(if $(filter -j%,$(MAKEFLAGS)),$(patsubst -j%,%,$(filter -j%,$(MAKEFLAGS))),$(JOBS))
PARALLEL_FLAGS = $(if $(filter -j% --jobs%,$(MAKEFLAGS)),,-j$(JOBS)) $(if $(strip $(LOAD_LIMIT)),-l$(LOAD_LIMIT))
# Optional compilation-only launcher, e.g. COMPILER_LAUNCHER=ccache.
COMPILER_LAUNCHER ?=
.DEFAULT_GOAL := fast

PS2DEV ?= $(shell if [ -n "$$PREFIX" ]; then printf "%s/opt/ps2dev" "$$PREFIX"; else printf "%s/.local/ps2dev" "$$HOME"; fi)
PS2SDK ?= $(PS2DEV)/ps2sdk
GSKIT ?= $(PS2DEV)/gsKit

SRC_DIR := $(CURDIR)/src
OBJ_DIR := $(CURDIR)/build
PKG_DIR := $(OBJ_DIR)/pkg
EMBED_DIR := $(OBJ_DIR)/embed
TARGET        := $(OBJ_DIR)/SNESticle.elf
TARGET_STRIPPED := $(OBJ_DIR)/SNESticle.stripped.elf
TARGET_PACKED := $(OBJ_DIR)/SNESticle.packed.elf
BIN2C   ?= $(PS2SDK)/bin/bin2c

EE_CC ?= $(shell if command -v ee-gcc >/dev/null 2>&1; then echo ee-gcc; elif command -v mips64r5900el-ps2-elf-gcc >/dev/null 2>&1; then echo mips64r5900el-ps2-elf-gcc; elif [ -x "$(PS2DEV)/ee/bin/ee-gcc" ]; then echo "$(PS2DEV)/ee/bin/ee-gcc"; elif [ -x "$(PS2DEV)/ee/bin/mips64r5900el-ps2-elf-gcc" ]; then echo "$(PS2DEV)/ee/bin/mips64r5900el-ps2-elf-gcc"; fi)
EE_CC := $(EE_CC)
EE_CXX ?= $(shell if command -v ee-g++ >/dev/null 2>&1; then echo ee-g++; elif command -v mips64r5900el-ps2-elf-g++ >/dev/null 2>&1; then echo mips64r5900el-ps2-elf-g++; elif [ -x "$(PS2DEV)/ee/bin/ee-g++" ]; then echo "$(PS2DEV)/ee/bin/ee-g++"; elif [ -x "$(PS2DEV)/ee/bin/mips64r5900el-ps2-elf-g++" ]; then echo "$(PS2DEV)/ee/bin/mips64r5900el-ps2-elf-g++"; fi)
EE_CXX := $(EE_CXX)
EE_STRIP ?= $(shell if command -v ee-strip >/dev/null 2>&1; then echo ee-strip; elif command -v mips64r5900el-ps2-elf-strip >/dev/null 2>&1; then echo mips64r5900el-ps2-elf-strip; elif [ -x "$(PS2DEV)/ee/bin/ee-strip" ]; then echo "$(PS2DEV)/ee/bin/ee-strip"; elif [ -x "$(PS2DEV)/ee/bin/mips64r5900el-ps2-elf-strip" ]; then echo "$(PS2DEV)/ee/bin/mips64r5900el-ps2-elf-strip"; fi)
EE_STRIP := $(EE_STRIP)
# Pixel's LZMA ELF packer: https://github.com/ps2dev/ps2-packer
# Override PS2_PACKER or set PACK=0 to skip packing.
PS2_PACKER ?= $(shell if [ -x "$(PS2DEV)/bin/ps2-packer" ]; then printf "%s" "$(PS2DEV)/bin/ps2-packer"; else command -v ps2-packer 2>/dev/null; fi)
PACK       ?= 1

IRX_DIR     ?= $(PS2SDK)/iop/irx

# Diagnostics: 1 = general 120-frame reports; 2 = bounded deep capture.
# Deep capture adds measurable EE overhead.
# Small exact cached GSU loops; set 0 for interpreter-only A/B testing.
SNGSU_CACHED_BLOCKS ?= 1
ifeq ($(filter $(SNGSU_CACHED_BLOCKS),0 1),)
$(error SNGSU_CACHED_BLOCKS must be 0 or 1)
endif
# Experimental register-span backend: off until native EE A/B validates it.
SNGSU_REGISTER_SPAN ?= 0
ifneq ($(filter 0 1,$(SNGSU_REGISTER_SPAN)),$(SNGSU_REGISTER_SPAN))
$(error SNGSU_REGISTER_SPAN must be 0 or 1)
endif
# GSU -> R5900 native block backend. CI enables it first in diag1
# while retaining release and diag2 as stable/reference builds.
SNCPU_SA1_NATIVE_JIT ?= 0
SNCPU_SA1_NATIVE_VERIFY ?= 0
SNGSU_JIT ?= 0
SNGSU_JIT_SMALL_TABLES ?= 0
ifneq ($(filter 0 1,$(SNGSU_JIT_SMALL_TABLES)),$(SNGSU_JIT_SMALL_TABLES))
$(error SNGSU_JIT_SMALL_TABLES must be 0 or 1)
endif
ifeq ($(filter $(SNGSU_JIT),0 1),)
$(error SNGSU_JIT must be 0 or 1)
endif
# Structural GSU interpreter: enabled after matching native PCSX2 A/B.
SNGSU_STRUCTURAL ?= 1
ifeq ($(filter $(SNGSU_STRUCTURAL),0 1),)
$(error SNGSU_STRUCTURAL must be 0 or 1)
endif
# Experimental local pipeline / guarded conditional trace backends.
# Optional measured raster-loop and live fetch-range candidates.
SNGSU_FETCH_RANGE ?= 0
SNGSU_TEXTURE_KERNEL ?= 1
# Exact, independently isolable live-cache kernels. FULL remains opt-in.
SNGSU_ISLAND_KERNEL ?= 1
SNGSU_LDW_KERNEL ?= 1
SNGSU_DOOM_PLOT_KERNEL ?= 1
SNGSU_FILL_EDGE_KERNEL ?= 1
SNGSU_PLOT_SPAN_KERNEL ?= 1
SNGSU_JIT_FULL ?= 0
SNGSU_BIT_POLL ?= 1
SNGSU_STOP_FREE_QUANTUM ?= 1
SNGSU_MOVE_PAIR ?= 1
ifneq ($(filter 0 1,$(SNGSU_STOP_FREE_QUANTUM)),$(SNGSU_STOP_FREE_QUANTUM))
$(error SNGSU_STOP_FREE_QUANTUM must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_MOVE_PAIR)),$(SNGSU_MOVE_PAIR))
$(error SNGSU_MOVE_PAIR must be 0 or 1)
endif
SNGSU_IRQ_MASKED_QUANTUM ?= 1024
ifneq ($(filter 0 1,$(SNGSU_BIT_POLL)),$(SNGSU_BIT_POLL))
$(error SNGSU_BIT_POLL must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_ISLAND_KERNEL)),$(SNGSU_ISLAND_KERNEL))
$(error SNGSU_ISLAND_KERNEL must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_LDW_KERNEL)),$(SNGSU_LDW_KERNEL))
$(error SNGSU_LDW_KERNEL must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_DOOM_PLOT_KERNEL)),$(SNGSU_DOOM_PLOT_KERNEL))
$(error SNGSU_DOOM_PLOT_KERNEL must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_FILL_EDGE_KERNEL)),$(SNGSU_FILL_EDGE_KERNEL))
$(error SNGSU_FILL_EDGE_KERNEL must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_PLOT_SPAN_KERNEL)),$(SNGSU_PLOT_SPAN_KERNEL))
$(error SNGSU_PLOT_SPAN_KERNEL must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_JIT_FULL)),$(SNGSU_JIT_FULL))
$(error SNGSU_JIT_FULL must be 0 or 1)
endif
SNGSU_ROM_COPY_KERNEL ?= 0
SNGSU_EDGE_KERNEL ?= 0
ifneq ($(filter 0 1,$(SNGSU_EDGE_KERNEL)),$(SNGSU_EDGE_KERNEL))
$(error SNGSU_EDGE_KERNEL must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_ROM_COPY_KERNEL)),$(SNGSU_ROM_COPY_KERNEL))
$(error SNGSU_ROM_COPY_KERNEL must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_FETCH_RANGE)),$(SNGSU_FETCH_RANGE))
$(error SNGSU_FETCH_RANGE must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_TEXTURE_KERNEL)),$(SNGSU_TEXTURE_KERNEL))
$(error SNGSU_TEXTURE_KERNEL must be 0 or 1)
endif
SNGSU_LOCAL_PIPELINE ?= 0
SNGSU_LOCAL_PREFIX ?= 0
SNGSU_LOCAL_ALU ?= 0
SNGSU_LOCAL_PC ?= 0
ifneq ($(filter 0 1,$(SNGSU_LOCAL_PC)),$(SNGSU_LOCAL_PC))
$(error SNGSU_LOCAL_PC must be 0 or 1)
endif
SNGSU_JIT_ROM_REGION ?= 0
ifneq ($(filter 0 1,$(SNGSU_JIT_ROM_REGION)),$(SNGSU_JIT_ROM_REGION))
$(error SNGSU_JIT_ROM_REGION must be 0 or 1)
endif
SNGSU_JIT_SLICE_ONLY ?= 0
ifneq ($(filter 0 1,$(SNGSU_JIT_SLICE_ONLY)),$(SNGSU_JIT_SLICE_ONLY))
$(error SNGSU_JIT_SLICE_ONLY must be 0 or 1)
endif
SNGSU_JIT_COMPACT_DISPATCH ?= 0
ifneq ($(filter 0 1,$(SNGSU_JIT_COMPACT_DISPATCH)),$(SNGSU_JIT_COMPACT_DISPATCH))
$(error SNGSU_JIT_COMPACT_DISPATCH must be 0 or 1)
endif
SNGSU_JIT_DIRECT_TRACE ?= 0
SNGSU_JIT_CONDITIONAL_CHAIN ?= 0
ifneq ($(filter 0 1,$(SNGSU_LOCAL_PIPELINE)),$(SNGSU_LOCAL_PIPELINE))
$(error SNGSU_LOCAL_PIPELINE must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_LOCAL_PREFIX)),$(SNGSU_LOCAL_PREFIX))
$(error SNGSU_LOCAL_PREFIX must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_LOCAL_ALU)),$(SNGSU_LOCAL_ALU))
$(error SNGSU_LOCAL_ALU must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_JIT_DIRECT_TRACE)),$(SNGSU_JIT_DIRECT_TRACE))
$(error SNGSU_JIT_DIRECT_TRACE must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNGSU_JIT_CONDITIONAL_CHAIN)),$(SNGSU_JIT_CONDITIONAL_CHAIN))
$(error SNGSU_JIT_CONDITIONAL_CHAIN must be 0 or 1)
endif

# Wider JIT remains opt-in via SNGSU_JIT; permit old admission A/B.
SNGSU_JIT_WIDE ?= 1
ifeq ($(filter $(SNGSU_JIT_WIDE),0 1),)
$(error SNGSU_JIT_WIDE must be 0 or 1)
endif
# Guarded full-row/queued-event PLOT spans, validated in native PCSX2.
SNGSU_PLOT_SPANS ?= 1
ifeq ($(filter $(SNGSU_PLOT_SPANS),0 1),)
$(error SNGSU_PLOT_SPANS must be 0 or 1)
endif
# Native MMI aligned stores and cache refill, paired PCSX2 A/B.
SNGSU_MMI_STORE ?= 1
ifneq ($(filter 0 1,$(SNGSU_MMI_STORE)),$(SNGSU_MMI_STORE))
$(error SNGSU_MMI_STORE must be 0 or 1)
endif
# Localized compiler experiment: preserve the normal safety flags and
# leave every other translation unit at its established optimization level.
SNGSU_OPT_LEVEL ?= 2
ifneq ($(words $(SNGSU_OPT_LEVEL)),1)
$(error SNGSU_OPT_LEVEL must be 2, 3, or s)
endif
ifneq ($(filter 2 3 s,$(SNGSU_OPT_LEVEL)),$(SNGSU_OPT_LEVEL))
$(error SNGSU_OPT_LEVEL must be 2, 3, or s)
endif
SNES_DIAGNOSTICS ?= 0
ifneq ($(filter 0 1 2,$(SNES_DIAGNOSTICS)),$(SNES_DIAGNOSTICS))
$(error SNES_DIAGNOSTICS must be 0, 1 or 2)
endif
# Experimental COP2 shadow path; never changes production pixels.
PS2_BOOT_RECOVERY ?= 0
ifneq ($(filter 0 1,$(PS2_BOOT_RECOVERY)),$(PS2_BOOT_RECOVERY))
$(error PS2_BOOT_RECOVERY must be 0 or 1)
endif
SNES_VU0_SHADOW ?= 0
ifneq ($(filter 0 1,$(SNES_VU0_SHADOW)),$(SNES_VU0_SHADOW))
$(error SNES_VU0_SHADOW must be 0 or 1)
endif
ifeq ($(SNES_VU0_SHADOW),1)
ifneq ($(SNES_DIAGNOSTICS),2)
$(error SNES_VU0_SHADOW=1 requires SNES_DIAGNOSTICS=2)
endif
endif
SNES_DIAG_ENABLED := $(if $(filter-out 0,$(SNES_DIAGNOSTICS)),1,0)
SNES_DIAG_DEEP := $(if $(filter 2,$(SNES_DIAGNOSTICS)),1,0)

# Keep normal release builds free of timing instrumentation as well as logs.
# Opt in explicitly to the timing HUD; deep diagnostics remain separate.
SNES_TARGET_PROFILE ?= 0
ifneq ($(filter 0 1,$(SNES_TARGET_PROFILE)),$(SNES_TARGET_PROFILE))
$(error SNES_TARGET_PROFILE must be 0 or 1)
endif
ifeq ($(SNES_TARGET_PROFILE),1)
ifneq ($(SNES_DIAGNOSTICS),0)
$(error Use SNES_TARGET_PROFILE=1 with SNES_DIAGNOSTICS=0)
endif
endif

# Independent OBJ, physical CHR and decoded BG/hires line caches for A/B.
SNES_OBJ_CACHE ?= 1
SNES_OBJ_SKIP_EMPTY ?= 1
SNES_OBJ_DENSE_COPY ?= 1
SNES_BG_CHR_CACHE ?= 1
# When adjacent BG cells reuse the same physical CHR row and palette, reuse
# the already materialized palette-index row as well as the physical decode.
SNES_BG_CHR_REPEAT_FINAL ?= 1
SNES_BG_CACHE ?= 1
# Per-mode A/B switches. Mode 1 is the common path; Mode 5 keeps the decoded
# main/sub pair where avoiding the hires decoder is usually more valuable.
SNES_BG_CACHE_MODE1 ?= 1
SNES_BG_CACHE_BORROW_PIXELS ?= 1
# Experimental early probe regressed target race cadence; opt in for A/B.
SNES_BG_CACHE_EARLY_MODE1 ?= 0
# Exact normal-line memo bypass in Mode 0/3; keep Mode 1 independent.
SNES_BG_CACHE_EARLY_MODE03 ?= 1
ifneq ($(filter 0 1,$(SNES_BG_CACHE_EARLY_MODE03)),$(SNES_BG_CACHE_EARLY_MODE03))
$(error SNES_BG_CACHE_EARLY_MODE03 must be 0 or 1)
endif
ifneq ($(filter 0 1,$(SNES_BG_CACHE_EARLY_MODE1)),$(SNES_BG_CACHE_EARLY_MODE1))
$(error SNES_BG_CACHE_EARLY_MODE1 must be 0 or 1)
endif
SNES_BG_CACHE_MODE5 ?= 1
# Mode 2 line cache: independent ordinary-BG bisect switch.
SNES_BG_CACHE_OPT ?= 1
SNES_BG_CACHE_MODE2_NORMAL ?= 1
# Reuse dependency-generation results across the eight fine-Y scanlines that
# share one tile row. Set to 0 for A/B against faststamp-v2 behavior.
SNES_BG_CACHE_ROWMEMO ?= 1
# Keep several exact dependency rows per BG so row transitions across frames
# do not evict the only row-memo entry. Exact key/epoch checks make collisions misses only.
SNES_BG_CACHE_ROWMEMO_MULTI ?= 1
# Pack the exact BG line-cache key into three machine words for cheaper hit checks.
SNES_BG_CACHE_PACKED_KEY ?= 1
SNES_BG_CACHE_MOSAIC ?= 1
# Classify cached BG masks so transparent/uniform-priority hits avoid
# unnecessary pixel copies and priority-mask shifts.
SNES_BG_CACHE_MASKCLASS ?= 1
# EE aligned 264-byte line copies; set 0 for the memcpy control build.
SNES_BG_CACHE_FAST_COPY ?= 1
# Fold aligned single-tile CHR dependency addresses into chunk indexes.
SNES_BG_CACHE_FAST_STAMP ?= 1
# Feed the exact cached mask class into BG composition so empty and uniform-
# priority layers avoid mask algebra/pixel work.
SNES_BG_COMPOSE_MASKCLASS ?= 1
# Reuse exact per-scanline window masks across frames. This targets HDMA
# window effects which replay the same WH0/WH1 sequence every frame.
SNES_WINDOW_MASK_CACHE ?= 1
# Reuse the GS 3-plane color-math attribute expansion when the exact three
# resolved color masks for a scanline repeat.
SNES_COLORMATH_ATTR_CACHE ?= 1
# Renderer-owned 2 KiB palette LUTs in scratchpad; 0 keeps the EE RAM path.
SNES_GS_SCRATCH_LUT ?= 1
ifneq ($(filter 0 1,$(SNES_GS_SCRATCH_LUT)),$(SNES_GS_SCRATCH_LUT))
$(error SNES_GS_SCRATCH_LUT must be 0 or 1)
endif
# Iterate only programmed HDMA channels instead of scanning all eight twice per line.
SNES_HDMA_ACTIVE_LIST ?= 1
# 512 rows raises the combined graphics caches from 1.87 to 3.02 MiB.
SNES_BG_CACHE_LINES ?= 512

# Safe host recovery: after a missed VBlank, execute the missing emulated
# frame(s) without redrawing them before producing the next visible frame.
# Audio/input/CPU/HDMA remain at full rate while presentation catches up.
SNES_SAFE_FRAMESKIP ?= 1
SNES_MAX_CATCHUP_FRAMES ?= 3

# Conservative flags to bridge the GCC 3.2 (2003) -> GCC 15.1 (2025)
# gap in default optimization behavior. The original iaddis source was
# written assuming the older compiler's much more conservative defaults,
# so several modern auto-optimizations break hand-rolled GIF chains,
# DMA setup and pointer arithmetic in src/platform/ps2/gs/* and
# src/snes/ppu/snppublend_gs.cpp. Documented per flag:
#   -fno-tree-vectorize:                    no auto-SIMD of 256-wide blender loops
#   -fno-aggressive-loop-optimizations:     keep loops the source actually wrote
#   -fno-tree-pre:                          no PRE hoisting loads across DMA barriers
#   -fno-tree-loop-distribute-patterns:     no substituting memcpy/memset for raw loops
#   -fno-delete-null-pointer-checks:        keep null guards even when GCC "proves" non-null
#   -fno-isolate-erroneous-paths-dereference: keep "impossible" deref paths so DMA RPC works
#   -fwrapv:                                signed overflow = wrap (defined), not UB
#   -fsigned-char:                          char is signed (PS2-era assumption)
CONSERVATIVE_FLAGS := \
	-fno-strict-aliasing \
	-fno-tree-vectorize \
	-fno-aggressive-loop-optimizations \
	-fno-tree-pre \
	-fno-tree-loop-distribute-patterns \
	-fno-delete-null-pointer-checks \
	-fno-isolate-erroneous-paths-dereference \
	-fwrapv \
	-fsigned-char

CHARSET_FLAGS := -finput-charset=UTF-8 -fexec-charset=UTF-8

# MesenCE is the NES core. The legacy InfoNES backend has been removed.
include src/third_party/mesence/mesence_sources.mk
NES_SOURCES := $(MESENCE_CORE_SOURCES) src/nes/mesence/mesence_bridge.cpp src/nes/frontend/nessystem.cpp

# Experimental MMI voice mixer; keep the scalar path available for A/B.
SNES_SPC_VOICE_MMI ?= 1
ifneq ($(words $(SNES_SPC_VOICE_MMI)),1)
$(error SNES_SPC_VOICE_MMI must be one value: 0 or 1)
endif
ifneq ($(filter 0 1,$(SNES_SPC_VOICE_MMI)),$(SNES_SPC_VOICE_MMI))
$(error SNES_SPC_VOICE_MMI must be 0 or 1)
endif

# Full eight-tap FIR backend; one-tap and short blocks remain scalar.
SNES_SPC_FIR_MMI ?= 1
ifneq ($(words $(SNES_SPC_FIR_MMI)),1)
$(error SNES_SPC_FIR_MMI must be one value: 0 or 1)
endif
ifneq ($(filter 0 1,$(SNES_SPC_FIR_MMI)),$(SNES_SPC_FIR_MMI))
$(error SNES_SPC_FIR_MMI must be 0 or 1)
endif

# Exact BRR cache; keep uncached decoding available for cold-stream A/B.
SNES_SPC_BRR_CACHE ?= 1
ifneq ($(words $(SNES_SPC_BRR_CACHE)),1)
$(error SNES_SPC_BRR_CACHE must be one value: 0 or 1)
endif
ifneq ($(filter 0 1,$(SNES_SPC_BRR_CACHE)),$(SNES_SPC_BRR_CACHE))
$(error SNES_SPC_BRR_CACHE must be 0 or 1)
endif

# Experimental output comparison. The SNES mixer/resampler is shared.
AUDIO_BACKEND ?= rfauds2
ifeq ($(AUDIO_BACKEND),rfauds2)
AUDIO_RFAUDS2 := 1
AUDIO_SOURCE := src/modules/audio/audio_rfauds2.c \
	src/third_party/rfauds2/src/ee/client.c \
	src/third_party/rfauds2/src/ee/core.c
AUDIO_LIBS :=
AUDIO_IRX_NAMES := rfauds2
else ifeq ($(AUDIO_BACKEND),audsrv)
AUDIO_RFAUDS2 := 0
AUDIO_SOURCE := src/modules/audio/audio_audsrv.c
AUDIO_LIBS := -laudsrv
AUDIO_IRX_NAMES := audsrv freesd
else
$(error AUDIO_BACKEND must be audsrv or rfauds2)
endif

# The original 512-dot GS carrier is opt-in until tested on hardware.
SNES_CARRIER_NATIVE_HIRES ?= 0

CFLAGS := -G0 -O2 -Wall $(CONSERVATIVE_FLAGS) $(CHARSET_FLAGS) \
	-D_EE -DPS2 -DLSB_FIRST -DALIGN_DWORD -DCODE_PLATFORM=3 \
	-DSNES_CARRIER_NATIVE_HIRES=$(SNES_CARRIER_NATIVE_HIRES) \
	-DSNCPU_SA1_NATIVE_JIT=$(SNCPU_SA1_NATIVE_JIT) -DSNCPU_SA1_NATIVE_VERIFY=$(SNCPU_SA1_NATIVE_VERIFY) -DSNGSU_CACHED_BLOCKS=$(SNGSU_CACHED_BLOCKS) -DSNGSU_REGISTER_SPAN=$(SNGSU_REGISTER_SPAN) -DSNGSU_JIT=$(SNGSU_JIT) -DSNGSU_JIT_SMALL_TABLES=$(SNGSU_JIT_SMALL_TABLES) -DSNGSU_STRUCTURAL=$(SNGSU_STRUCTURAL) -DSNGSU_JIT_WIDE=$(SNGSU_JIT_WIDE) -DSNGSU_FETCH_RANGE=$(SNGSU_FETCH_RANGE) -DSNGSU_TEXTURE_KERNEL=$(SNGSU_TEXTURE_KERNEL) -DSNGSU_ISLAND_KERNEL=$(SNGSU_ISLAND_KERNEL) -DSNGSU_LDW_KERNEL=$(SNGSU_LDW_KERNEL) -DSNGSU_DOOM_PLOT_KERNEL=$(SNGSU_DOOM_PLOT_KERNEL) -DSNGSU_FILL_EDGE_KERNEL=$(SNGSU_FILL_EDGE_KERNEL) -DSNGSU_PLOT_SPAN_KERNEL=$(SNGSU_PLOT_SPAN_KERNEL) -DSNGSU_JIT_FULL=$(SNGSU_JIT_FULL) -DSNGSU_BIT_POLL=$(SNGSU_BIT_POLL) -DSNGSU_STOP_FREE_QUANTUM=$(SNGSU_STOP_FREE_QUANTUM) -DSNGSU_MOVE_PAIR=$(SNGSU_MOVE_PAIR) -DSNGSU_IRQ_MASKED_QUANTUM=$(SNGSU_IRQ_MASKED_QUANTUM) -DSNGSU_ROM_COPY_KERNEL=$(SNGSU_ROM_COPY_KERNEL) -DSNGSU_EDGE_KERNEL=$(SNGSU_EDGE_KERNEL) -DSNGSU_LOCAL_PC=$(SNGSU_LOCAL_PC) -DSNGSU_LOCAL_PIPELINE=$(SNGSU_LOCAL_PIPELINE) -DSNGSU_LOCAL_PREFIX=$(SNGSU_LOCAL_PREFIX) -DSNGSU_LOCAL_ALU=$(SNGSU_LOCAL_ALU) -DSNGSU_JIT_ROM_REGION=$(SNGSU_JIT_ROM_REGION) -DSNGSU_JIT_SLICE_ONLY=$(SNGSU_JIT_SLICE_ONLY) -DSNGSU_JIT_COMPACT_DISPATCH=$(SNGSU_JIT_COMPACT_DISPATCH) -DSNGSU_JIT_DIRECT_TRACE=$(SNGSU_JIT_DIRECT_TRACE) -DSNGSU_JIT_CONDITIONAL_CHAIN=$(SNGSU_JIT_CONDITIONAL_CHAIN) -DSNGSU_PLOT_SPANS=$(SNGSU_PLOT_SPANS) -DSNGSU_MMI_STORE=$(SNGSU_MMI_STORE) -DSNDBG_LOG=$(SNES_DIAG_ENABLED) -DSNDBG_DEEP=$(SNES_DIAG_DEEP) -DSNES_VU0_SHADOW=$(SNES_VU0_SHADOW) \
	-DSNES_TARGET_PROFILE=$(SNES_TARGET_PROFILE) -DAUDIO_RFAUDS2=$(AUDIO_RFAUDS2) -DSNSPCDSP_VOICE_MMI=$(SNES_SPC_VOICE_MMI) -DSNSPCDSP_FIR_MMI=$(SNES_SPC_FIR_MMI) -DSNSPCDSP_BRR_CACHE=$(SNES_SPC_BRR_CACHE) -DPS2_BOOT_RECOVERY=$(PS2_BOOT_RECOVERY) \
	-DSNPPU_OBJ_CACHE=$(SNES_OBJ_CACHE) \
	-DSNPPU_OBJ_SKIP_EMPTY=$(SNES_OBJ_SKIP_EMPTY) \
	-DSNPPU_OBJ_DENSE_COPY=$(SNES_OBJ_DENSE_COPY) \
	-DSNPPU_BG_CHR_CACHE=$(SNES_BG_CHR_CACHE) \
	-DSNPPU_BG_CHR_REPEAT_FINAL=$(SNES_BG_CHR_REPEAT_FINAL) \
	-DSNPPU_BG_CACHE=$(SNES_BG_CACHE) -DSNPPU_BG_LINE_CACHE_LINES=$(SNES_BG_CACHE_LINES) \
	-DSNPPU_BG_CACHE_MODE1=$(SNES_BG_CACHE_MODE1) -DSNPPU_BG_CACHE_MODE5=$(SNES_BG_CACHE_MODE5) -DSNPPU_BG_CACHE_BORROW_PIXELS=$(SNES_BG_CACHE_BORROW_PIXELS) \
	-DSNPPU_BG_CACHE_EARLY_MODE1=$(SNES_BG_CACHE_EARLY_MODE1) -DSNPPU_BG_CACHE_EARLY_MODE03=$(SNES_BG_CACHE_EARLY_MODE03) \
	-DSNPPU_BG_CACHE_OPT=$(SNES_BG_CACHE_OPT) -DSNPPU_BG_CACHE_MODE2_NORMAL=$(SNES_BG_CACHE_MODE2_NORMAL) \
	-DSNPPU_BG_CACHE_ROWMEMO=$(SNES_BG_CACHE_ROWMEMO) -DSNPPU_BG_CACHE_ROWMEMO_MULTI=$(SNES_BG_CACHE_ROWMEMO_MULTI) -DSNPPU_BG_CACHE_PACKED_KEY=$(SNES_BG_CACHE_PACKED_KEY) -DSNPPU_BG_CACHE_MOSAIC=$(SNES_BG_CACHE_MOSAIC) \
	-DSNPPU_BG_CACHE_MASKCLASS=$(SNES_BG_CACHE_MASKCLASS) -DSNPPU_BG_CACHE_FAST_COPY=$(SNES_BG_CACHE_FAST_COPY) -DSNPPU_BG_CACHE_FAST_STAMP=$(SNES_BG_CACHE_FAST_STAMP) \
	-DSNPPU_BG_COMPOSE_MASKCLASS=$(SNES_BG_COMPOSE_MASKCLASS) \
	-DSNPPU_WINDOW_MASK_CACHE=$(SNES_WINDOW_MASK_CACHE) -DSNPPU_COLORMATH_ATTR_CACHE=$(SNES_COLORMATH_ATTR_CACHE) \
	-DSNPPU_GS_SCRATCH_LUT=$(SNES_GS_SCRATCH_LUT) \
	-DSNESDMAC_HDMA_ACTIVE_LIST=$(SNES_HDMA_ACTIVE_LIST) \
	-DSNESTICLE_SAFE_FRAMESKIP=$(SNES_SAFE_FRAMESKIP) \
	-DSNESTICLE_MAX_CATCHUP_FRAMES=$(SNES_MAX_CATCHUP_FRAMES)

CXXFLAGS := -G0 -O2 -Wall $(CONSERVATIVE_FLAGS) -Wno-narrowing -Wno-overflow -fno-exceptions -fno-rtti -fpermissive $(CHARSET_FLAGS) \
	-D_EE -DPS2 -DLSB_FIRST -DALIGN_DWORD -DCODE_PLATFORM=3 \
	-DSNES_CARRIER_NATIVE_HIRES=$(SNES_CARRIER_NATIVE_HIRES) \
	-DSNCPU_SA1_NATIVE_JIT=$(SNCPU_SA1_NATIVE_JIT) -DSNCPU_SA1_NATIVE_VERIFY=$(SNCPU_SA1_NATIVE_VERIFY) -DSNGSU_CACHED_BLOCKS=$(SNGSU_CACHED_BLOCKS) -DSNGSU_REGISTER_SPAN=$(SNGSU_REGISTER_SPAN) -DSNGSU_JIT=$(SNGSU_JIT) -DSNGSU_JIT_SMALL_TABLES=$(SNGSU_JIT_SMALL_TABLES) -DSNGSU_STRUCTURAL=$(SNGSU_STRUCTURAL) -DSNGSU_JIT_WIDE=$(SNGSU_JIT_WIDE) -DSNGSU_FETCH_RANGE=$(SNGSU_FETCH_RANGE) -DSNGSU_TEXTURE_KERNEL=$(SNGSU_TEXTURE_KERNEL) -DSNGSU_ISLAND_KERNEL=$(SNGSU_ISLAND_KERNEL) -DSNGSU_LDW_KERNEL=$(SNGSU_LDW_KERNEL) -DSNGSU_DOOM_PLOT_KERNEL=$(SNGSU_DOOM_PLOT_KERNEL) -DSNGSU_FILL_EDGE_KERNEL=$(SNGSU_FILL_EDGE_KERNEL) -DSNGSU_PLOT_SPAN_KERNEL=$(SNGSU_PLOT_SPAN_KERNEL) -DSNGSU_JIT_FULL=$(SNGSU_JIT_FULL) -DSNGSU_BIT_POLL=$(SNGSU_BIT_POLL) -DSNGSU_STOP_FREE_QUANTUM=$(SNGSU_STOP_FREE_QUANTUM) -DSNGSU_MOVE_PAIR=$(SNGSU_MOVE_PAIR) -DSNGSU_IRQ_MASKED_QUANTUM=$(SNGSU_IRQ_MASKED_QUANTUM) -DSNGSU_ROM_COPY_KERNEL=$(SNGSU_ROM_COPY_KERNEL) -DSNGSU_EDGE_KERNEL=$(SNGSU_EDGE_KERNEL) -DSNGSU_LOCAL_PC=$(SNGSU_LOCAL_PC) -DSNGSU_LOCAL_PIPELINE=$(SNGSU_LOCAL_PIPELINE) -DSNGSU_LOCAL_PREFIX=$(SNGSU_LOCAL_PREFIX) -DSNGSU_LOCAL_ALU=$(SNGSU_LOCAL_ALU) -DSNGSU_JIT_ROM_REGION=$(SNGSU_JIT_ROM_REGION) -DSNGSU_JIT_SLICE_ONLY=$(SNGSU_JIT_SLICE_ONLY) -DSNGSU_JIT_COMPACT_DISPATCH=$(SNGSU_JIT_COMPACT_DISPATCH) -DSNGSU_JIT_DIRECT_TRACE=$(SNGSU_JIT_DIRECT_TRACE) -DSNGSU_JIT_CONDITIONAL_CHAIN=$(SNGSU_JIT_CONDITIONAL_CHAIN) -DSNGSU_PLOT_SPANS=$(SNGSU_PLOT_SPANS) -DSNGSU_MMI_STORE=$(SNGSU_MMI_STORE) -DSNDBG_LOG=$(SNES_DIAG_ENABLED) -DSNDBG_DEEP=$(SNES_DIAG_DEEP) -DSNES_VU0_SHADOW=$(SNES_VU0_SHADOW) \
	-DSNES_TARGET_PROFILE=$(SNES_TARGET_PROFILE) -DAUDIO_RFAUDS2=$(AUDIO_RFAUDS2) -DSNSPCDSP_VOICE_MMI=$(SNES_SPC_VOICE_MMI) -DSNSPCDSP_FIR_MMI=$(SNES_SPC_FIR_MMI) -DSNSPCDSP_BRR_CACHE=$(SNES_SPC_BRR_CACHE) -DPS2_BOOT_RECOVERY=$(PS2_BOOT_RECOVERY) \
	-DSNPPU_OBJ_CACHE=$(SNES_OBJ_CACHE) \
	-DSNPPU_OBJ_SKIP_EMPTY=$(SNES_OBJ_SKIP_EMPTY) \
	-DSNPPU_OBJ_DENSE_COPY=$(SNES_OBJ_DENSE_COPY) \
	-DSNPPU_BG_CHR_CACHE=$(SNES_BG_CHR_CACHE) \
	-DSNPPU_BG_CHR_REPEAT_FINAL=$(SNES_BG_CHR_REPEAT_FINAL) \
	-DSNPPU_BG_CACHE=$(SNES_BG_CACHE) -DSNPPU_BG_LINE_CACHE_LINES=$(SNES_BG_CACHE_LINES) \
	-DSNPPU_BG_CACHE_MODE1=$(SNES_BG_CACHE_MODE1) -DSNPPU_BG_CACHE_MODE5=$(SNES_BG_CACHE_MODE5) -DSNPPU_BG_CACHE_BORROW_PIXELS=$(SNES_BG_CACHE_BORROW_PIXELS) \
	-DSNPPU_BG_CACHE_EARLY_MODE1=$(SNES_BG_CACHE_EARLY_MODE1) -DSNPPU_BG_CACHE_EARLY_MODE03=$(SNES_BG_CACHE_EARLY_MODE03) \
	-DSNPPU_BG_CACHE_OPT=$(SNES_BG_CACHE_OPT) -DSNPPU_BG_CACHE_MODE2_NORMAL=$(SNES_BG_CACHE_MODE2_NORMAL) \
	-DSNPPU_BG_CACHE_ROWMEMO=$(SNES_BG_CACHE_ROWMEMO) -DSNPPU_BG_CACHE_ROWMEMO_MULTI=$(SNES_BG_CACHE_ROWMEMO_MULTI) -DSNPPU_BG_CACHE_PACKED_KEY=$(SNES_BG_CACHE_PACKED_KEY) -DSNPPU_BG_CACHE_MOSAIC=$(SNES_BG_CACHE_MOSAIC) \
	-DSNPPU_BG_CACHE_MASKCLASS=$(SNES_BG_CACHE_MASKCLASS) -DSNPPU_BG_CACHE_FAST_COPY=$(SNES_BG_CACHE_FAST_COPY) -DSNPPU_BG_CACHE_FAST_STAMP=$(SNES_BG_CACHE_FAST_STAMP) \
	-DSNPPU_BG_COMPOSE_MASKCLASS=$(SNES_BG_COMPOSE_MASKCLASS) \
	-DSNPPU_WINDOW_MASK_CACHE=$(SNES_WINDOW_MASK_CACHE) -DSNPPU_COLORMATH_ATTR_CACHE=$(SNES_COLORMATH_ATTR_CACHE) \
	-DSNPPU_GS_SCRATCH_LUT=$(SNES_GS_SCRATCH_LUT) \
	-DSNESDMAC_HDMA_ACTIVE_LIST=$(SNES_HDMA_ACTIVE_LIST) \
	-DSNESTICLE_SAFE_FRAMESKIP=$(SNES_SAFE_FRAMESKIP) \
	-DSNESTICLE_MAX_CATCHUP_FRAMES=$(SNES_MAX_CATCHUP_FRAMES)

# The official libxmp-lite embedded/core configuration keeps the MOD/XM effect
# and loop engines while omitting desktop-only depackers and format extras,
# which matters for both ELF size and EE CPU on the PS2.
CFLAGS   += -DLIBXMP_CORE_PLAYER
CXXFLAGS += -DLIBXMP_CORE_PLAYER

# ---- versao + data/hora da build (TZ Brasilia, UTC-3) -----------------
# A release atual e' o padrao; passe APP_VERSION= para gerar nomes/banner
# sem numero ou APP_VERSION=x.y.z para testar uma versao futura.
# __DATE__/__TIME__ pegariam UTC (3h adiantado no Brasil); por isso a
# data/hora vem do Makefile com TZ fixo de Brasilia.
APP_VERSION ?= 1.1.2
ifeq ($(strip $(APP_VERSION)),)
VER_SUFFIX      :=
APP_VERSION_DEF :=
else
VER_SUFFIX      := _v$(APP_VERSION)
APP_VERSION_DEF := -DAPP_VERSION=\"$(APP_VERSION)\"
endif
ELF_OUT_NAME := SNESticle_Revive$(VER_SUFFIX)
BUILD_DATE   := $(shell TZ='America/Sao_Paulo' date '+%Y-%m-%d')
BUILD_TIME   := $(shell TZ='America/Sao_Paulo' date '+%H:%M:%S')
VERSION_DEFS := $(APP_VERSION_DEF) -DBUILD_DATE=\"$(BUILD_DATE)\" -DBUILD_TIME=\"$(BUILD_TIME)\"
# Only these two translation units use the banner/date macros. Globally
# defining a changing timestamp makes unchanged objects miss compiler caches.
VERSION_OBJECTS := $(OBJ_DIR)/platform/ps2/system/mainloop_init.o $(OBJ_DIR)/platform/ps2/system/mainloop_menu_runtime.o
# The diagnostic capture identity changes independently of the core flags.
# Only its small sink translation unit needs rebuilding on a new commit.
BUILD_REVISION ?= $(shell git rev-parse --verify HEAD 2>/dev/null || printf unknown)
BUILD_VARIANT ?= local
BUILD_RUN_ID ?= local
DIAG_ID_FILE := $(BUILD_META_DIR)/diag-identity.txt
DIAG_ID_OBJECT := $(OBJ_DIR)/modules/audio/audio_log.o
DIAG_ID_DEFS := $(APP_VERSION_DEF) -DBUILD_REVISION=\"$(BUILD_REVISION)\" -DBUILD_VARIANT=\"$(BUILD_VARIANT)\" -DBUILD_RUN_ID=\"$(BUILD_RUN_ID)\"


# Cover art: absolute COVERS_PATH takes priority over ROM-relative lookup.
# Default: <rom>.png, covers/ and Named_Boxarts/ beside the ROM.
COVERS_PATH ?=
ifneq ($(strip $(COVERS_PATH)),)
COVERS_DEF := -DCOVERS_PATH=\"$(COVERS_PATH)\"
else
COVERS_DEF :=
endif
CFLAGS   += $(COVERS_DEF)
CXXFLAGS += $(COVERS_DEF)

# COVER=y downloads Libretro art into the ISO staging tree; default is offline.
# make covers ROMS=... writes artwork beside ROMs without modifying ROM files.
COVER ?= n
cover ?= $(COVER)
COVER_SYSTEM ?= auto
COVER_JOBS ?= 6
COVER_BASE_URL ?= https://thumbnails.libretro.com
COVER_FETCH_TOOL ?= $(CURDIR)/.github/maintenance/fetch_libretro_covers.py
PYTHON ?= python3

# ---- Trilha de fundo do menu (BGM) -----------------------------------
# BGM_PATH e' VAZIO por padrao: o emulador procura a 1a faixa .mod/.xm em
# pastas padrao (mc0:/SNESticle/bgm, mmce0:/SNESticle/bgm,
# mmce1:/SNESticle/bgm, mass:/SNESticle/bgm, mass:/bgm, cdfs:/BGM).
# Passe um caminho absoluto para uma pasta unica de musicas:
#     make BGM_PATH=mass:/snes/bgm
#     make BGM_PATH=mc0:/SNESticle/bgm
#     make BGM_PATH=mmce0:/SNESticle/bgm
#     make BGM_PATH=hdd0:/+OPL/SNESticle/bgm
# Sem BGM_PATH, o HDD habilitado procura essas pastas dinamicamente na
# primeira particao APA/PFS que contenha SNESticle/bgm ou bgm.
# Esse caminho e' tentado PRIMEIRO; os padrao ficam de fallback.
BGM_PATH ?=
ifneq ($(strip $(BGM_PATH)),)
BGM_DEF := -DBGM_PATH=\"$(BGM_PATH)\"
else
BGM_DEF :=
endif
CFLAGS   += $(BGM_DEF)
CXXFLAGS += $(BGM_DEF)

# Taxa de sintese da trilha de menu (Hz).  A saida e' sempre reamostrada
# para 48 kHz.  24000 = leve (garante 60fps), 32000 = meio-termo (padrao),
# 48000 = nativo (mais pesado).  Ex.:  make BGM_RATE=24000
BGM_RATE ?= 24000
CFLAGS   += -DBGM_RATE=$(BGM_RATE)
CXXFLAGS += -DBGM_RATE=$(BGM_RATE)

# ---- ps2_drivers feature probe ---------------------------------------
# init_usb_driver() (ps2_drivers) nao e' mais usado: o USB sobe pela stack
# BDM embutida (UsbBdmLoadEmbeddedIrx em embedded_irx.cpp).  O antigo probe
# INIT_USB_TAKES_BOOL (que detectava a assinatura do init_usb_driver) foi
# removido junto com o wrapper init_usb_driver_compat().

# PROFILE=1 liga o profiler embutido (define CODE_PROFILE=1). No jogo,
# aperte R3 para capturar 1 frame; o resumo por secao (NesExecuteFrame,
# Frame, etc.) aparece no console NA TELA via ConPrint -- tire um print.
PROFILE ?= 0
ifeq ($(PROFILE),1)
  CFLAGS   += -DCODE_PROFILE=1
  CXXFLAGS += -DCODE_PROFILE=1
endif

# ----------------------------------------------------------------------

INCS := \
	-I$(EMBED_DIR) \
	-I$(CURDIR)/src \
	-I$(CURDIR)/src/app \
	-I$(CURDIR)/src/common/base \
	-I$(CURDIR)/src/common/debug \
	-I$(CURDIR)/src/common/io \
	-I$(CURDIR)/src/common/media \
	-I$(CURDIR)/src/common/render \
	-I$(CURDIR)/src/modules/mcsave \
	-I$(CURDIR)/src/modules/netplay \
	-I$(CURDIR)/src/modules/netplay/protocol \
	-I$(CURDIR)/src/modules/audio \
	-I$(CURDIR)/src/third_party/rfauds2/include \
	-I$(CURDIR)/src/platform/ps2 \
	-I$(CURDIR)/src/platform/ps2/cdvd \
	-I$(CURDIR)/src/platform/ps2/common \
	-I$(CURDIR)/src/platform/ps2/gs \
	-I$(CURDIR)/src/platform/ps2/input \
	-I$(CURDIR)/src/platform/ps2/i18n \
	-I$(CURDIR)/src/platform/ps2/lowlevel \
	-I$(CURDIR)/src/platform/ps2/memcard \
	-I$(CURDIR)/src/platform/ps2/system \
	-I$(CURDIR)/src/platform/ps2/ui \
	-I$(CURDIR)/src/snes/apu \
	-I$(CURDIR)/src/snes/core \
	-I$(CURDIR)/src/snes/cpu \
	-I$(CURDIR)/src/snes/ppu \
	-I$(CURDIR)/src/snes/rom \
	-I$(CURDIR)/src/snes/state \
	-I$(CURDIR)/src/nes/frontend \
	-I$(CURDIR)/src/third_party/miniz \
	-I$(CURDIR)/src/third_party/upng \
	-I$(CURDIR)/src/third_party/jar \
	-I$(CURDIR)/src/third_party/libxmp-lite/include \
	-I$(CURDIR)/src/third_party/libxmp-lite/src \
	-I$(CURDIR)/src/third_party/libxmp-lite/src/loaders \
	-I$(PS2SDK)/common/include \
	-I$(PS2SDK)/ee/include \
	-I$(PS2SDK)/ports/include \
	-I$(GSKIT)/include

LIBDIRS := \
	-L$(PS2SDK)/ee/lib \
	-L$(PS2SDK)/ports/lib \
	-L$(GSKIT)/lib

# gsKit + dmaKit must come before the SDK's libgraph, because
# gsKit pulls in DMA helpers from dmaKit and the linker resolves
# left-to-right. Linking order is also why -lkernel/-lc/-lm/-lstdc++
# is kept at the end.
#
# -lps2_drivers comes from the ps2dev modern toolchain
# (https://github.com/fjtrujy/ps2_drivers). It provides
# init_ps2_filesystem_driver() and friends, plus embedded copies
# of the IRX modules they need (iomanX, fileXio, mcman, mcserv,
# cdfs, etc.). With this in place, newlib stdio fopen/fread/fwrite
# on "mc0:/...", "cdfs:/...", "mass:/..." routes through iomanX
# instead of the legacy rom0:FILEIO RPC.
#
# The static archive already embeds the IRX data via bin2c, so it
# must come *before* the libs it depends on so the linker pulls in
# the right symbols (poweroff, fileXio, iomanX, etc.).
LIBS := \
	-lgskit -ldmakit -lgskit_toolkit \
	-lps2_drivers \
	-lpoweroff -lfileXio -lcdvd \
	-lmc -lpad -lnetman -lps2ip \
	$(AUDIO_LIBS) \
	-lpatches \
	-lcglue \
	-ldebug -lkernel -lc -lm -lstdc++ -lsupc++ -latomic -lgcc

SRCS := \
    src/platform/ps2/ps2sdk_stubs.c \
	src/common/media/bmpfile.cpp \
	src/platform/ps2/cdvd/cd.c \
	src/modules/cdvd/cdvd_rpc.c \
	src/common/base/console.cpp \
	src/common/base/dataio.cpp \
	src/app/emumovie.cpp \
	src/app/emurom.cpp \
	src/app/emushell.cpp \
	src/app/emusys.cpp \
	src/common/base/file.cpp \
	src/common/base/font_ui.cpp \
	src/common/base/font_cjk_data.cpp \
	src/platform/ps2/i18n/i18n.cpp \
	src/common/base/font.cpp \
	src/platform/ps2/gs/gpfifo.c \
	src/platform/ps2/gs/gpprim.c \
	src/platform/ps2/gs/gs.c \
	src/platform/ps2/gs/gskit_backend.c \
	src/platform/ps2/gs/gslist.c \
	src/platform/ps2/lowlevel/hw.s \
	src/platform/ps2/input/input.cpp \
	src/common/base/inputdevice.cpp \
	src/platform/ps2/lowlevel/libxmtap.c \
	src/platform/ps2/lowlevel/libxpad.c \
	src/app/main.cpp \
	src/platform/ps2/system/mainloop.cpp \
	src/modules/mcsave/mcsave_ee.c \
	src/platform/ps2/memcard/memcard.cpp \
	src/common/render/memspace.cpp \
	src/common/render/mixbuffer.cpp \
	src/common/io/miniz_compat.c \
	src/third_party/miniz/miniz.c \
	src/third_party/miniz/miniz_tdef.c \
	src/third_party/miniz/miniz_tinfl.c \
	src/third_party/miniz/miniz_zip.c \
	src/third_party/upng/upng.c \
	src/third_party/libxmp-lite/src/virtual.c \
	src/third_party/libxmp-lite/src/format.c \
	src/third_party/libxmp-lite/src/period.c \
	src/third_party/libxmp-lite/src/player.c \
	src/third_party/libxmp-lite/src/read_event.c \
	src/third_party/libxmp-lite/src/misc.c \
	src/third_party/libxmp-lite/src/dataio.c \
	src/third_party/libxmp-lite/src/lfo.c \
	src/third_party/libxmp-lite/src/scan.c \
	src/third_party/libxmp-lite/src/control.c \
	src/third_party/libxmp-lite/src/filter.c \
	src/third_party/libxmp-lite/src/effects.c \
	src/third_party/libxmp-lite/src/flow.c \
	src/third_party/libxmp-lite/src/mixer.c \
	src/third_party/libxmp-lite/src/mix_all.c \
	src/third_party/libxmp-lite/src/load_helpers.c \
	src/third_party/libxmp-lite/src/load.c \
	src/third_party/libxmp-lite/src/filetype.c \
	src/third_party/libxmp-lite/src/hio.c \
	src/third_party/libxmp-lite/src/smix.c \
	src/third_party/libxmp-lite/src/memio.c \
	src/third_party/libxmp-lite/src/rng.c \
	src/third_party/libxmp-lite/src/loaders/common.c \
	src/third_party/libxmp-lite/src/loaders/itsex.c \
	src/third_party/libxmp-lite/src/loaders/sample.c \
	src/third_party/libxmp-lite/src/loaders/xm_load.c \
	src/third_party/libxmp-lite/src/loaders/mod_load.c \
	src/third_party/libxmp-lite/src/loaders/s3m_load.c \
	src/third_party/libxmp-lite/src/loaders/it_load.c \
	src/modules/netplay/netplay_ee.c \
	src/modules/netplay/protocol/netclient.c \
	src/modules/netplay/protocol/netpacket.c \
	src/modules/netplay/protocol/netqueue.c \
	src/modules/netplay/protocol/netrelay.c \
	src/modules/netplay/protocol/netserver.c \
	src/modules/netplay/protocol/netsocket.c \
	src/modules/netplay/protocol/netsys_ee.c \
	src/common/base/pathext.cpp \
	src/common/base/pixelformat.cpp \
	src/common/render/poly.cpp \
	src/common/debug/prof.c \
	src/common/debug/profctr.c \
	src/common/debug/proflog.c \
	src/platform/ps2/lowlevel/ps2dma.c \
	src/common/render/rendersurface.cpp \
	src/common/render/audmixbuffer.cpp \
	src/modules/audio/audio_log.c \
	$(AUDIO_SOURCE) \
	src/snes/cpu/sn65816.S \
	src/snes/cpu/sn65816_plain.S \
	src/snes/cpu/sn65816_sa1.S \
	src/snes/cpu/sn65816_sa1_norom.S \
	src/snes/cpu/sn65816_sa1host.S \
	src/snes/cpu/sncpu.c \
	src/snes/cpu/sncpu_c.c \
	src/snes/cpu/sndisasm.c \
	src/snes/core/sndma.cpp \
	src/snes/core/snes.cpp \
	src/snes/core/sndsp1.cpp \
	src/snes/core/sndsp2.cpp \
	src/snes/core/sndsp4.cpp \
	src/snes/core/dsp4/Dsp4.cpp \
	src/snes/core/sngsu.cpp \
	src/snes/core/snsa1.cpp \
	src/snes/core/snobc1.cpp \
	src/snes/core/sncx4.cpp \
	src/snes/core/snsdd1.cpp \
	src/snes/core/snsrtc.cpp \
	src/snes/core/snesreg.cpp \
	src/snes/core/snio.cpp \
	src/snes/core/snmiracle.cpp \
	src/snes/core/snmask128.cpp \
	src/snes/core/snmemmap.cpp \
	src/snes/ppu/snppubg.cpp \
	src/snes/ppu/snppublend_gs.cpp \
	src/snes/ppu/snppucolor.cpp \
	src/snes/ppu/snppu.cpp \
	src/snes/ppu/snppuobj.cpp \
	src/snes/ppu/snppurender8.cpp \
	src/snes/ppu/snppurender.cpp \
	src/snes/rom/snrom.cpp \
	src/snes/apu/snspcbrr.c \
	src/snes/apu/snspcmix_voice_ps2.S \
	src/snes/apu/snspc.c \
	src/snes/apu/snspc_c.c \
	src/snes/apu/snspcdisasm.c \
	src/snes/apu/snspcdsp.cpp \
	src/snes/apu/snspcio.cpp \
	src/snes/apu/snspcmix.cpp \
	src/snes/apu/snspcrom.c \
	src/snes/apu/snspctimer.cpp \
	src/snes/state/snstate.cpp \
	src/common/render/surface.cpp \
	src/common/render/texture.cpp \
	src/platform/ps2/system/titleman.c \
	src/platform/ps2/ui/uiBrowser.cpp \
	src/platform/ps2/ui/uiCover.cpp \
	src/platform/ps2/ui/uiChrome.cpp \
	src/platform/ps2/ui/uiIcons.cpp \
	src/platform/ps2/ui/uiLog.cpp \
	src/platform/ps2/ui/uiMenu.cpp \
	src/platform/ps2/ui/uiNetwork.cpp \
	src/platform/ps2/ui/uiVideo.cpp \
	src/platform/ps2/system/version.cpp \
	src/common/render/wavfile.cpp \
	src/common/debug/dbgterm.cpp \
	src/platform/ps2/system/mainloop_state.cpp \
	src/platform/ps2/system/mainloop_iop.cpp \
	src/platform/ps2/system/mainloop_net.cpp \
	src/platform/ps2/system/mainloop_smb.cpp \
	src/platform/ps2/system/mainloop_ui.cpp \
	src/platform/ps2/system/mainloop_install.cpp \
	src/platform/ps2/system/mainloop_menu.cpp \
	src/platform/ps2/system/mainloop_browser.cpp \
	src/platform/ps2/system/mainloop_load.cpp \
	src/platform/ps2/system/mainloop_input.cpp \
	src/platform/ps2/system/mainloop_exec.cpp \
	src/platform/ps2/system/mainloop_globals.cpp \
	src/platform/ps2/system/mainloop_init.cpp \
	src/platform/ps2/system/mainloop_render.cpp \
	src/platform/ps2/system/mainloop_process.cpp \
	src/platform/ps2/system/mainloop_menu_runtime.cpp \
	src/platform/ps2/system/mainloop_bgm.cpp \
	src/platform/ps2/system/global_alloc.cpp \
	src/platform/ps2/system/embedded_irx.cpp \
	src/nes/frontend/nesrom.cpp \
	$(NES_SOURCES)

OBJS := \
	$(patsubst src/%.c,$(OBJ_DIR)/%.o,$(filter %.c,$(SRCS))) \
	$(patsubst src/%.cpp,$(OBJ_DIR)/%.o,$(filter %.cpp,$(SRCS))) \
	$(patsubst src/%.s,$(OBJ_DIR)/%.o,$(filter %.s,$(SRCS))) \
	$(patsubst src/%.S,$(OBJ_DIR)/%.o,$(filter %.S,$(SRCS)))

# Rastreamento de dependencia de headers.  -MMD faz o compilador gerar um
# .d por objeto listando os headers que ele inclui; -MP adiciona alvos
# phony para cada header (evita erro se um header for removido).  O
# -include puxa esses .d de volta, entao editar um header (ex.: xmp.h)
# recompila TODO .c/.cpp que o inclui.  Sem isso, um .o velho linkava
# contra um header desatualizado -> ex.: "undefined reference" a uma
# funcao recem-adicionada no header.  (DEPFLAGS ja' era usado nas regras
# de compilacao, mas nunca tinha sido definido -> expandia vazio.)
DEPFLAGS := -MMD -MP
DEPS := $(OBJS:.o=.d)
-include $(DEPS)

SDK_NET_IRX := ps2dev9.irx netman.irx ps2ip-nm.irx smap.irx
SDK_COMPAT_NET_IRX := ps2ip.irx ps2ips.irx smap-ps2ip.irx
SDK_MC_IRX := mcman.irx mcserv.irx
SDK_EXTRA_IRX := ioptrap.irx poweroff.irx

# IRX modules embedded directly into the ELF via bin2c.  The custom
# IRX search paths (host:, cdrom:) used by the original iaddis code
# do not work on emulators or stripped-down PS2 setups, so every IRX
# the ELF needs is shipped inside the executable and loaded via
# SifExecModuleBuffer.  The ELF is now fully self-contained: no
# IRX file has to be placed next to it on disc / mass / mc.
#
# Audio: audsrv.irx from the PS2SDK ($(PS2SDK)/iop/irx/audsrv.irx).
# Replaces the legacy iaddis SJPCM2.IRX, whose RPC server was
# unreliable on modern IOPs / emulators.  See
# src/modules/sjpcm/sjpcm_rpc.c for the EE-side wrapper.  freesd.irx
# is shipped alongside it as a fallback SPU2 driver for setups whose
# rom0:LIBSD is absent (early Japanese models, some emulators).
#
# Memory card: sio2man + mcman + mcserv embedded and loaded by
# src/platform/ps2/system/embedded_irx.cpp::MemCardLoadEmbeddedIrx,
# the same way ps2_drivers' init_memcard_driver(true) would internally
# bin2c them but pinned here to whatever PS2SDK this tree ships.
# The iaddis-era custom MCSAVE.IRX (async memory-card writer) has
# been retired: it would hang on NetherSX2 / non-faithful IOPs in
# MCSave_Init -> SifBindRpc, and mainloop_state.cpp::MCSave_Write
# already has a synchronous newlib-stdio fallback that goes through
# mcman/mcserv via iomanX.  All save paths now use that sync route.
#
# Networking: the legacy iaddis NETPLAY.IRX has been retired entirely.
# The netplay protocol runs on the EE side
# (src/modules/netplay/protocol/*.c, mirroring
# hugorsgarcia/PS2SNESticle/SNESticle/Modules/netplay/Source/*) and
# talks directly to lwIP through PS2SDK's <sys/socket.h> shims.  The
# net stack bring-up is the modern PS2SDK netman + ps2ip flow:
#   ps2dev9.irx -> netman.irx -> NetManInit() -> smap.irx ->
#   ps2ip.irx -> ps2ipInit()
# All four .irx files are embedded into the ELF via bin2c and loaded
# from src/platform/ps2/system/embedded_irx.cpp::NetIfLoadEmbeddedIrx.
# smbman.irx is also embedded, but loaded only when smb: is opened after
# DHCP succeeds; it never enters the normal boot path.
#
# The legacy iaddis CDVD.IRX is also no longer needed. The in-tree
# cdfs_stream.irx registers cdfs: and streams directories instead of using
# PS2SDK cdfs.irx's fixed 256-entry table.
EMBED_IRX_NAMES := $(AUDIO_IRX_NAMES) sio2man mcman mcserv padman mtapman ps2dev9 netman smap ps2ip smbman cdfs_stream usbd bdm bdmfs_fatfs usbmass_bd ps2atad ps2hdd mmceman mx4sio_bd

# Pin the complete SIO2 storage/input group to one verified PS2SDK revision.
# This prevents a future SDK update from mixing an incompatible sio2man with
# mmceman/mx4sio, mcman or padman.  It also prevents the v1.0.2 regression
# where optional missing drivers still produced visible empty menu entries.
# Paths remain overridable for driver testing; missing files fail check-env.
SIO2MAN_IRX_PATH   ?= $(CURDIR)/irx/sio2man.irx
MCMAN_IRX_PATH     ?= $(CURDIR)/irx/mcman.irx
MCSERV_IRX_PATH    ?= $(CURDIR)/irx/mcserv.irx
PADMAN_IRX_PATH    ?= $(CURDIR)/irx/padman.irx
MTAPMAN_IRX_PATH   ?= $(CURDIR)/irx/mtapman.irx
MMCEMAN_IRX_PATH   ?= $(CURDIR)/irx/mmceman.irx
MX4SIO_BD_IRX_PATH ?= $(CURDIR)/irx/mx4sio_bd.irx
CDFS_STREAM_IRX_PATH ?= $(CURDIR)/irx/cdfs_stream.irx
SMBMAN_IRX_PATH      ?= $(CURDIR)/irx/smbman.irx

# ps2fs.irx (PFS): sistema de arquivos das particoes APA do HD interno.
# Necessario para MONTAR e ler dentro de uma particao (pfs0:).  Opcional:
# so' embute se existir no PS2SDK (define HAVE_PS2FS), para nao quebrar o
# build em SDK que nao tenha o modulo.
PS2FS_IRX_PATH ?= $(PS2SDK)/iop/irx/ps2fs.irx
ifneq ($(wildcard $(PS2FS_IRX_PATH)),)
EMBED_IRX_NAMES += ps2fs
CFLAGS   += -DHAVE_PS2FS=1
CXXFLAGS += -DHAVE_PS2FS=1
endif

EMBED_HEADERS := $(patsubst %,$(EMBED_DIR)/%_irx.h,$(EMBED_IRX_NAMES))

UI_ICONS_IIF_PATH := $(CURDIR)/src/platform/ps2/ui/assets/ui_icons.iif
UI_ICONS_HEADER   := $(EMBED_DIR)/ui_icons_iif.h

RFAUDS2_IRX_PATH ?= $(CURDIR)/irx/rfauds2.irx
AUDSRV_IRX_PATH  ?= $(PS2SDK)/iop/irx/audsrv.irx
FREESD_IRX_PATH  ?= $(PS2SDK)/iop/irx/freesd.irx
PS2DEV9_IRX_PATH ?= $(PS2SDK)/iop/irx/ps2dev9.irx
NETMAN_IRX_PATH  ?= $(PS2SDK)/iop/irx/netman.irx
SMAP_IRX_PATH    ?= $(PS2SDK)/iop/irx/smap.irx
PS2IP_IRX_PATH   ?= $(PS2SDK)/iop/irx/ps2ip.irx

# Stack BDM moderna (USB + FAT/exFAT/GPT).  Mantenha os quatro modulos
# FIXADOS juntos: depender do $(PS2SDK) de quem compilava misturava revisoes
# e, em particular, podia embutir o usbd completo que regrediu em pendrives
# reais.  usbd_mini e' o FreeUsbd compativel usado pelo OPL para BDM.  Os
# caminhos continuam substituiveis na linha de comando para testes de driver.
USBD_IRX_PATH        ?= $(CURDIR)/irx/usbd_mini.irx
BDM_IRX_PATH         ?= $(CURDIR)/irx/bdm.irx
BDMFS_FATFS_IRX_PATH ?= $(CURDIR)/irx/bdmfs_fatfs.irx
USBMASS_BD_IRX_PATH  ?= $(CURDIR)/irx/usbmass_bd.irx
# ATA block device para BDM: expoe o HD INTERNO (FAT/exFAT) como um massN:,
# igual ao OPL moderno.  Usa o ps2dev9.irx (ja' embutido) como barramento.
# HD interno formato APA (igual HDD-OSD/OPL): ps2atad (ATA) + ps2hdd
# (expoe hdd0:), sobre o ps2dev9.irx ja' embutido.
PS2ATAD_IRX_PATH     ?= $(PS2SDK)/iop/irx/ps2atad.irx
PS2HDD_IRX_PATH      ?= $(PS2SDK)/iop/irx/ps2hdd.irx
# PS2FS_IRX_PATH definido acima (bloco opcional HAVE_PS2FS).

.PHONY: all clean strip list count package package-irx check-env packed elf fix-packer fast serial turbo rebuild-fast help covers ensure-ps2sdk install-ps2sdk ps2sdk-env ensure-ps2dev install-ps2dev-tar ps2dev-env build-begin build-summary copy-output iso-build-image ensure-ps2-packer install-ps2-packer ensure-iso-tool install-iso-tool ensure-local-ps2-packer

all: check-env $(TARGET)

check-env: ensure-ps2dev
ifeq ($(AUDIO_BACKEND),rfauds2)
	@test -f "$(RFAUDS2_IRX_PATH)" || (echo "ERROR: required RFAuds2 IRX not found: $(RFAUDS2_IRX_PATH)"; exit 1)
endif
	@test -d "$(PS2SDK)" || (echo "ERROR: PS2SDK not found at $(PS2SDK)"; exit 1)
	@test -d "$(IRX_DIR)" || (echo "ERRO: pasta de IRX nao encontrada em $(IRX_DIR)"; exit 1)
	@test -f "$(SIO2MAN_IRX_PATH)" || (echo "ERROR: required SIO2MAN IRX not found: $(SIO2MAN_IRX_PATH)"; exit 1)
	@test -f "$(MCMAN_IRX_PATH)" || (echo "ERROR: required MCMAN IRX not found: $(MCMAN_IRX_PATH)"; exit 1)
	@test -f "$(MCSERV_IRX_PATH)" || (echo "ERROR: required MCSERV IRX not found: $(MCSERV_IRX_PATH)"; exit 1)
	@test -f "$(PADMAN_IRX_PATH)" || (echo "ERROR: required PADMAN IRX not found: $(PADMAN_IRX_PATH)"; exit 1)
	@test -f "$(MTAPMAN_IRX_PATH)" || (echo "ERROR: required MTAPMAN IRX not found: $(MTAPMAN_IRX_PATH)"; exit 1)
	@test -f "$(MMCEMAN_IRX_PATH)" || (echo "ERROR: required MMCE IRX not found: $(MMCEMAN_IRX_PATH)"; exit 1)
	@test -f "$(MX4SIO_BD_IRX_PATH)" || (echo "ERROR: required MX4SIO IRX not found: $(MX4SIO_BD_IRX_PATH)"; exit 1)
	@test -f "$(CDFS_STREAM_IRX_PATH)" || (echo "ERROR: required streaming CDFS IRX not found: $(CDFS_STREAM_IRX_PATH)"; exit 1)
	@test -f "$(SMBMAN_IRX_PATH)" || (echo "ERROR: required SMB filesystem IRX not found: $(SMBMAN_IRX_PATH)"; exit 1)
	@test -f "$(USBD_IRX_PATH)" || (echo "ERROR: required FreeUsbd mini IRX not found: $(USBD_IRX_PATH)"; exit 1)
	@test -f "$(BDM_IRX_PATH)" || (echo "ERROR: required BDM IRX not found: $(BDM_IRX_PATH)"; exit 1)
	@test -f "$(BDMFS_FATFS_IRX_PATH)" || (echo "ERROR: required FAT/exFAT IRX not found: $(BDMFS_FATFS_IRX_PATH)"; exit 1)
	@test -f "$(USBMASS_BD_IRX_PATH)" || (echo "ERROR: required USB mass IRX not found: $(USBMASS_BD_IRX_PATH)"; exit 1)

$(OBJ_DIR):
	@mkdir -p "$(OBJ_DIR)"

# Make does not normally notice when a command-line define changes.  In
# particular, an ELF built once with SNES_DIAGNOSTICS=1 could keep the heavy
# per-pixel/per-instruction counters when the next plain `make iso` reused its
# objects.  Update this marker only when the compile mode changes; every
# object depends on it, so returning to the normal mode really recompiles with
# SNDBG_LOG=0 while identical consecutive builds remain incremental.
.PHONY: FORCE_COMPILE_MODE
FORCE_COMPILE_MODE:

$(BUILD_CONFIG_FILE): FORCE_COMPILE_MODE | $(OBJ_DIR)
	@mkdir -p "$(BUILD_META_DIR)"; \
	mode='CC=$(EE_CC) CXX=$(EE_CXX) SNGSU_OPT_LEVEL=$(SNGSU_OPT_LEVEL) APP_VERSION=$(APP_VERSION) CFLAGS=$(CFLAGS) CXXFLAGS=$(CXXFLAGS) INCS=$(INCS) LIBDIRS=$(LIBDIRS) LIBS=$(LIBS) SRCS=$(SRCS) MESENCE_FLAGS=$(MESENCE_FLAGS) DEPFLAGS=$(DEPFLAGS)'; \
	if [ ! -f "$@" ] || [ "$$(cat "$@")" != "$$mode" ]; then \
		printf '%s\n' "$$mode" > "$@"; \
	fi

$(PKG_DIR):
	@mkdir -p "$(PKG_DIR)"

$(EMBED_DIR):
	@mkdir -p "$(EMBED_DIR)"

# bin2c emits a .c file containing both the array definition and the size
# value, with internal "#ifndef __<label>__" header guards. Renaming to .h
# lets us include each generated file exactly once into embedded_irx.cpp,
# which keeps the array definitions as ordinary file-scope globals.
$(EMBED_DIR)/rfauds2_irx.h: $(RFAUDS2_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,rfauds2_irx)
$(EMBED_DIR)/audsrv_irx.h: $(AUDSRV_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,audsrv_irx)
$(EMBED_DIR)/freesd_irx.h: $(FREESD_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,freesd_irx)
$(EMBED_DIR)/sio2man_irx.h: $(SIO2MAN_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,sio2man_irx)
$(EMBED_DIR)/mcman_irx.h: $(MCMAN_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,mcman_irx)
$(EMBED_DIR)/mcserv_irx.h: $(MCSERV_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,mcserv_irx)
$(EMBED_DIR)/padman_irx.h: $(PADMAN_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,padman_irx)
$(EMBED_DIR)/mtapman_irx.h: $(MTAPMAN_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,mtapman_irx)
$(EMBED_DIR)/ps2dev9_irx.h: $(PS2DEV9_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,ps2dev9_irx)
$(EMBED_DIR)/netman_irx.h: $(NETMAN_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,netman_irx)
$(EMBED_DIR)/smap_irx.h: $(SMAP_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,smap_irx)
$(EMBED_DIR)/ps2ip_irx.h: $(PS2IP_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,ps2ip_irx)
$(EMBED_DIR)/smbman_irx.h: $(SMBMAN_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,smbman_irx)
$(EMBED_DIR)/cdfs_stream_irx.h: $(CDFS_STREAM_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,cdfs_stream_irx)
$(EMBED_DIR)/usbd_irx.h: $(USBD_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,usbd_irx)
$(EMBED_DIR)/bdm_irx.h: $(BDM_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,bdm_irx)
$(EMBED_DIR)/bdmfs_fatfs_irx.h: $(BDMFS_FATFS_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,bdmfs_fatfs_irx)
$(EMBED_DIR)/usbmass_bd_irx.h: $(USBMASS_BD_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,usbmass_bd_irx)
$(EMBED_DIR)/ps2atad_irx.h: $(PS2ATAD_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,ps2atad_irx)
$(EMBED_DIR)/ps2hdd_irx.h: $(PS2HDD_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,ps2hdd_irx)
$(EMBED_DIR)/ps2fs_irx.h: $(PS2FS_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,ps2fs_irx)
$(EMBED_DIR)/mmceman_irx.h: $(MMCEMAN_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,mmceman_irx)
$(EMBED_DIR)/mx4sio_bd_irx.h: $(MX4SIO_BD_IRX_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,mx4sio_bd_irx)

$(UI_ICONS_HEADER): $(UI_ICONS_IIF_PATH) | $(EMBED_DIR)
	$(call RUN_BIN2C,$<,$@,ui_icons_iif)

# embedded_irx.cpp #includes the generated headers, so make sure they
# exist before that file is compiled.

define RUN_BIN2C
	@mkdir -p "$(dir $(2))" "$(OBJ_DIR)/.logs"
	@log="$(OBJ_DIR)/.logs/bin2c_$(notdir $(2)).log"; \
	name=$$(basename "$(1)"); \
	start=$$(date +%s%N); \
	if $(BIN2C) "$(1)" "$(2)" "$(3)" > "$$log" 2>&1; then rc=0; else rc=$$?; fi; \
	end=$$(date +%s%N); \
	elapsed=$$(awk "BEGIN { printf \"%.2f\", ($$end - $$start) / 1000000000 }"); \
	reset=""; green=""; red=""; \
	if [ "$(COLOR)" = "1" ]; then reset="\033[0m"; green="\033[32m"; red="\033[31m"; fi; \
	if [ "$$rc" -ne 0 ]; then \
		msg=$$(head -n1 "$$log" | sed "s/^[[:space:]]*//" | cut -c1-$(MSG_WIDTH)); \
		[ -n "$$msg" ] || msg="bin2c failed"; \
		printf "[ BIN2C ] %-23s [ $${red}ERROR$${reset} -> %ss -> %s ]\n" "$$name" "$$elapsed" "$$msg"; \
		cat "$$log"; \
		exit "$$rc"; \
	else \
		printf "[ BIN2C ] %-23s [ $${green}OK$${reset} -> %ss ]\n" "$$name" "$$elapsed"; \
	fi
endef

define RUN_LINK
	@mkdir -p "$(dir $(1))" "$(OBJ_DIR)/.logs"
	@log="$(OBJ_DIR)/.logs/link_$(notdir $(1)).log"; \
	name=$$(basename "$(1)"); \
	start=$$(date +%s%N); \
	if $(2) > "$$log" 2>&1; then rc=0; else rc=$$?; fi; \
	end=$$(date +%s%N); \
	elapsed=$$(awk "BEGIN { printf \"%.2f\", ($$end - $$start) / 1000000000 }"); \
	reset=""; green=""; yellow=""; red=""; \
	if [ "$(COLOR)" = "1" ]; then reset="\033[0m"; green="\033[32m"; yellow="\033[33m"; red="\033[31m"; fi; \
	if [ "$$rc" -ne 0 ]; then \
		msg=$$(grep -Eim1 "error:|fatal:|undefined reference|cannot find|No such file" "$$log" | sed "s/^[[:space:]]*//" | cut -c1-$(MSG_WIDTH)); \
		[ -n "$$msg" ] || msg="link failed"; \
		printf "[ LD    ] %-23s [ $${red}ERROR$${reset} -> %ss -> %s ]\n" "$$name" "$$elapsed" "$$msg"; \
		cat "$$log"; \
		exit "$$rc"; \
	elif grep -Eiq "warning:" "$$log"; then \
		msg=$$(grep -Eim1 "warning:" "$$log" | sed "s/^[[:space:]]*//" | cut -c1-$(MSG_WIDTH)); \
		printf "[ LD    ] %-23s [ $${yellow}WARN$${reset} -> %ss -> %s ]\n" "$$name" "$$elapsed" "$$msg"; \
	else \
		printf "[ LD    ] %-23s [ $${green}OK$${reset} -> %ss ]\n" "$$name" "$$elapsed"; \
	fi
endef

define RUN_COMPILE
	@mkdir -p "$(dir $@)" "$(OBJ_DIR)/.logs/$(dir $(patsubst $(OBJ_DIR)/%,%,$@))" "$(BUILD_META_DIR)"
	@log="$(OBJ_DIR)/.logs/$(patsubst $(OBJ_DIR)/%,%,$@).log"; \
	src_name=$$(basename "$(2)"); \
	start=$$(date +%s%N); \
	if $(3) > "$$log" 2>&1; then rc=0; else rc=$$?; fi; \
	end=$$(date +%s%N); \
	elapsed=$$(awk "BEGIN { printf \"%.2f\", ($$end - $$start) / 1000000000 }"); \
	printf "%s\t%s\n" "$$elapsed" "$(2)" >> "$(BUILD_TIMINGS_FILE)"; \
	done_count=$$(find "$(OBJ_DIR)" -type f -name '*.o' 2>/dev/null | wc -l | tr -d ' '); \
	total="$(BUILD_TOTAL)"; \
	if [ -z "$$total" ] || [ "$$total" = "0" ]; then total=1; fi; \
	percent=$$((done_count * 100 / total)); \
	name_width=$$((23 - $${#percent})); \
	[ "$$name_width" -lt 18 ] && name_width=18; \
	src_name=$$(printf "%s" "$$src_name" | cut -c1-$$name_width); \
	reset=""; green=""; yellow=""; red=""; \
	if [ "$(COLOR)" = "1" ]; then \
		reset="\033[0m"; green="\033[32m"; yellow="\033[33m"; red="\033[31m"; \
	fi; \
	if [ "$$rc" -ne 0 ]; then \
		msg=$$(grep -Eim1 "error:|fatal:|undefined reference|No such file" "$$log" | sed "s/^[[:space:]]*//" | cut -c1-$(MSG_WIDTH)); \
		[ -n "$$msg" ] || msg="compiler failed"; \
		printf "%s\n" "$$src_name" >> "$(BUILD_ERROR_FILE)"; \
		printf "[ %s%% ] %-3s %-*s [ $${red}ERROR$${reset} -> %ss -> %s ]\n" "$$percent" "$(1)" "$$name_width" "$$src_name" "$$elapsed" "$$msg"; \
		cat "$$log"; \
		exit "$$rc"; \
	elif grep -Eiq "warning:" "$$log"; then \
		msg=$$(grep -Eim1 "warning:" "$$log" | sed "s|.*/||; s/^[[:space:]]*//" | cut -c1-$(MSG_WIDTH)); \
		printf "%s\n" "$$src_name" >> "$(BUILD_WARN_FILE)"; \
		printf "[ %s%% ] %-3s %-*s [ $${yellow}WARN$${reset} -> %ss -> %s ]\n" "$$percent" "$(1)" "$$name_width" "$$src_name" "$$elapsed" "$$msg"; \
		if [ "$(SHOW_WARN_LOG)" = "1" ]; then cat "$$log"; fi; \
	else \
		printf "%s\n" "$$src_name" >> "$(BUILD_OK_FILE)"; \
		printf "[ %s%% ] %-3s %-*s [ $${green}OK$${reset} -> %ss ]\n" "$$percent" "$(1)" "$$name_width" "$$src_name" "$$elapsed"; \
	fi
endef
$(OBJ_DIR)/platform/ps2/system/embedded_irx.o: $(EMBED_HEADERS)
$(OBJ_DIR)/platform/ps2/ui/uiIcons.o: $(UI_ICONS_HEADER)

$(OBJS): $(BUILD_CONFIG_FILE)
$(TARGET): $(BUILD_CONFIG_FILE)
$(VERSION_OBJECTS): private CXXFLAGS += $(VERSION_DEFS)
$(DIAG_ID_OBJECT): private CFLAGS += $(DIAG_ID_DEFS)
$(DIAG_ID_OBJECT): $(DIAG_ID_FILE)
$(DIAG_ID_FILE): FORCE_COMPILE_MODE | $(OBJ_DIR)
	@mkdir -p "$(BUILD_META_DIR)"; \
	identity='$(APP_VERSION) $(BUILD_REVISION) $(BUILD_VARIANT) $(BUILD_RUN_ID)'; \
	if [ ! -f "$@" ] || [ "$$(cat "$@")" != "$$identity" ]; then printf '%s\n' "$$identity" > "$@"; fi

# Remove a newly written incomplete target if its recipe fails.
.DELETE_ON_ERROR:

$(OBJ_DIR)/%.o: src/%.c | $(OBJ_DIR)
	$(call RUN_COMPILE,CC,$<,$(COMPILER_LAUNCHER) $(EE_CC) $(CFLAGS) $(DEPFLAGS) $(INCS) -c "$<" -o "$@")
# Isolate the supplied C++20 port's RTTI/exceptions and compiler
# settings from the legacy SNES core and frontend. No standalone PS2 drivers.
MESENCE_FLAGS = $(filter-out -O2 -fno-exceptions -fno-rtti -fpermissive,$(CXXFLAGS)) -O2 -std=gnu++20 -DPS2_PORT -DMESEN_NES_ONLY -Isrc/third_party/mesence/src -Isrc/third_party/mesence/src/Core
$(OBJ_DIR)/third_party/mesence/%.o: src/third_party/mesence/%.cpp | $(OBJ_DIR)
	$(call RUN_COMPILE,CXX,$<,$(COMPILER_LAUNCHER) $(EE_CXX) $(MESENCE_FLAGS) $(DEPFLAGS) -c "$<" -o "$@")
$(OBJ_DIR)/nes/mesence/mesence_bridge.o: src/nes/mesence/mesence_bridge.cpp | $(OBJ_DIR)
	$(call RUN_COMPILE,CXX,$<,$(COMPILER_LAUNCHER) $(EE_CXX) $(MESENCE_FLAGS) $(DEPFLAGS) -c "$<" -o "$@")

$(OBJ_DIR)/%.o: src/%.cpp | $(OBJ_DIR)
	$(call RUN_COMPILE,CXX,$<,$(COMPILER_LAUNCHER) $(EE_CXX) $(CXXFLAGS) $(DEPFLAGS) $(INCS) -c "$<" -o "$@")
$(OBJ_DIR)/%.o: src/%.s | $(OBJ_DIR)
	$(call RUN_COMPILE,AS,$<,$(COMPILER_LAUNCHER) $(EE_CC) $(CFLAGS) $(DEPFLAGS) $(INCS) -c "$<" -o "$@")
$(OBJ_DIR)/%.o: src/%.S | $(OBJ_DIR)
	$(call RUN_COMPILE,AS,$<,$(COMPILER_LAUNCHER) $(EE_CC) $(CFLAGS) $(DEPFLAGS) $(INCS) -c "$<" -o "$@")
$(TARGET): $(OBJS) | $(OBJ_DIR)
	$(call RUN_LINK,$@,$(EE_CXX) -o "$@" $(OBJS) $(LIBDIRS) $(LIBS))

$(TARGET_STRIPPED): $(TARGET)
	@cp -f "$(TARGET)" "$@"
	@$(EE_STRIP) "$@"
	@echo "[ STRIP ] $@ ($$(wc -c <'$@') bytes)"

strip: $(TARGET_STRIPPED)
	@echo "$(TARGET_STRIPPED)"

# Local ps2-packer rebuilt from source.  We compile a private copy
# under build/tools/ps2-packer/ on demand whenever the system one is
# broken (see the health check inside the $(TARGET_PACKED) recipe
# below).  Users can also invoke this directly with `make fix-packer`
# when they want to skip auto-detection.
#
# Why this exists: some ps2dev pre-built bundles ship a ps2-packer
# binary whose getopt prints "Unknown option <FFFD>" even when called
# with zero args -- the binary is otherwise the right arch (verified
# AArch64-native on a real Android proot Debian by a user) but somehow
# corrupted at build / packaging time.  Rebuilding from
# https://github.com/ps2dev/ps2-packer master produces a working
# binary on the exact same host, so the fix is to always rebuild from
# source as soon as we detect the bug.  Source clone is depth=1 so
# the download is small.
PS2_PACKER_TOOLS ?= $(OBJ_DIR)/tools
PS2_PACKER_LOCAL ?= $(PS2_PACKER_SRC_DIR)/ps2-packer
PS2_PACKER_REPO_URL ?= https://github.com/ps2dev/ps2-packer.git

$(PS2_PACKER_LOCAL):
	@set -e; \
	mkdir -p "$(PS2_PACKER_TOOLS)"; \
	host_cc=$$(command -v cc 2>/dev/null || command -v gcc 2>/dev/null || command -v clang 2>/dev/null || true); \
	if [ -z "$$host_cc" ]; then \
		echo "ERROR: no host C compiler found"; \
		echo "       install with: apt install build-essential"; \
		exit 1; \
	fi; \
	if ! command -v git >/dev/null 2>&1; then \
		echo "ERROR: git not found"; \
		exit 1; \
	fi; \
	if [ ! -d "$(PS2_PACKER_SRC_DIR)/.git" ]; then \
		echo "[ PACK ] fetching ps2-packer source"; \
		rm -rf "$(PS2_PACKER_SRC_DIR)"; \
		git clone --depth=1 "$(PS2_PACKER_REPO_URL)" "$(PS2_PACKER_SRC_DIR)" >/dev/null 2>&1; \
	fi; \
	echo "[ PACK ] building local ps2-packer"; \
	$(MAKE) -C "$(PS2_PACKER_SRC_DIR)" ps2-packer CC="$$host_cc" >/dev/null; \
	cp -f "$(PS2_PACKER_SRC_DIR)/ps2-packer" "$(PS2_PACKER_LOCAL)"; \
	chmod +x "$(PS2_PACKER_LOCAL)"; \
	rm -rf "$(PS2_PACKER_TOOLS)/stub"; \
	cp -R "$(PS2_PACKER_SRC_DIR)/stub" "$(PS2_PACKER_TOOLS)/stub"
fix-packer: $(PS2_PACKER_LOCAL)
	@echo "[fix-packer] OK -> $(PS2_PACKER_LOCAL)"
	@"$(PS2_PACKER_LOCAL)" 2>&1 | head -3 | sed 's/^/[fix-packer]   /'
	@echo "[fix-packer] use com:  make iso PS2_PACKER='$(PS2_PACKER_LOCAL)'"
	@echo "[fix-packer] (ou nao faca nada -- make iso ja detecta e usa esse)"

# Packed ELF preserves load addresses; see israpps/wLaunchELF_ISR.
# Sanitize CR/tab/outer whitespace in paths; -- ends option parsing.
# Rebuild a broken ps2-packer locally if its argument check fails.
$(TARGET_PACKED): ensure-local-ps2-packer $(TARGET)
	@set -e; \
	mkdir -p "$(dir $@)" "$(OBJ_DIR)/.logs"; \
	log="$(OBJ_DIR)/.logs/pack_$$(basename "$@").log"; \
	name=$$(basename "$@"); \
	in_elf="$(abspath $(TARGET))"; \
	out_elf="$(abspath $@)"; \
	start=$$(date +%s%N); \
	if cd "$(PS2_PACKER_SRC_DIR)" && ./ps2-packer "$$in_elf" "$$out_elf" > "$$log" 2>&1; then rc=0; else rc=$$?; fi; \
	end=$$(date +%s%N); \
	elapsed=$$(awk "BEGIN { printf \"%.2f\", ($$end - $$start) / 1000000000 }"); \
	reset=""; green=""; red=""; cyan=""; \
	if [ "$(COLOR)" = "1" ]; then reset="\033[0m"; green="\033[32m"; red="\033[31m"; cyan="\033[36m"; fi; \
	if [ "$$rc" -ne 0 ]; then \
		msg=$$(grep -Eim1 "Unable|error|failed|cannot|No such file|Unknown option" "$$log" | sed "s/^[[:space:]]*//" | cut -c1-70); \
		[ -n "$$msg" ] || msg="pack failed"; \
		printf "$${cyan}[ PACK ]$${reset} %-24s [ $${red}ERROR$${reset} -> %ss -> %s ]\n" "$$name" "$$elapsed" "$$msg"; \
		cat "$$log"; \
		exit "$$rc"; \
	else \
		bytes=$$(wc -c <"$@" | tr -d " "); \
		printf "$${cyan}[ PACK ]$${reset} %-24s [ $${green}OK$${reset} -> %ss -> %s bytes ]\n" "$$name" "$$elapsed" "$$bytes"; \
	fi
packed: $(TARGET_PACKED)

# Standalone ELF copy target.  Mirrors the ISO `out=` flow but skips
# the ISO build entirely: useful when booting via wLaunchELF / uLE /
# PSXLink / PCSX2 directly without burning a disc.
#
# Usage:
#   make elf                    # builds stripped + packed standalone ELFs
#   make elf out=<pasta>        # copies SNESticle(.packed).elf -> <pasta>/
#
# When PACK=1 (default) both the stripped/unpacked and the packed ELF are
# copied; the packed one (`SNESticle.packed.elf`, ~490 KB) is the one
# you want to ship. The linked ELF with debug symbols remains available as
# build/SNESticle.elf, but is never copied as a standalone release file.
elf: $(TARGET_STRIPPED) $(if $(filter 1,$(PACK)),$(TARGET_PACKED))
	@if [ -n "$(strip $(out))" ]; then \
		mkdir -p "$(out)"; \
		cp -f "$(TARGET_STRIPPED)" "$(out)/$(ELF_OUT_NAME).elf"; \
		echo "[elf] $(ELF_OUT_NAME).elf -> $(out)/ ($$(wc -c <'$(TARGET_STRIPPED)') bytes, stripped/unpacked)"; \
		if [ "$(PACK)" = "1" ] && [ -f "$(TARGET_PACKED)" ]; then \
			cp -f "$(TARGET_PACKED)" "$(out)/$(ELF_OUT_NAME).packed.elf"; \
			echo "[elf] $(ELF_OUT_NAME).packed.elf -> $(out)/ ($$(wc -c <'$(TARGET_PACKED)') bytes, packed)"; \
		fi; \
	else \
		echo "[elf] $(TARGET_STRIPPED) ($$(wc -c <'$(TARGET_STRIPPED)') bytes, stripped/unpacked)"; \
		if [ "$(PACK)" = "1" ] && [ -f "$(TARGET_PACKED)" ]; then \
			echo "[elf] $(TARGET_PACKED) ($$(wc -c <'$(TARGET_PACKED)') bytes, packed)"; \
		fi; \
		echo "[elf] (passe out=<pasta> para copiar)"; \
	fi

package: check-env $(TARGET_STRIPPED) package-irx

package-irx: $(TARGET_STRIPPED) | $(PKG_DIR)
	@set -e; \
	echo "PKG $(PKG_DIR)"; \
	cp "$(TARGET_STRIPPED)" "$(PKG_DIR)/SNESticle.elf"; \
	copy_sdk() { \
		f="$$1"; found=""; \
		for cand in "$$f" "$$(printf '%s' "$$f" | tr '[:upper:]' '[:lower:]')" "$$(printf '%s' "$$f" | tr '[:lower:]' '[:upper:]')"; do \
			if [ -f "$(IRX_DIR)/$$cand" ]; then \
				cp "$(IRX_DIR)/$$cand" "$(PKG_DIR)/"; \
				echo "  + $$cand"; found=1; break; \
			fi; \
		done; \
		if [ -z "$$found" ]; then echo "  ! faltando $$f em $(IRX_DIR)"; fi; \
	}; \
	echo "== SDK network IRX =="; \
	for f in $(SDK_NET_IRX); do copy_sdk "$$f"; done; \
	echo "== SDK compat network IRX =="; \
	for f in $(SDK_COMPAT_NET_IRX); do copy_sdk "$$f"; done; \
	echo "== SDK memory card IRX =="; \
	for f in $(SDK_MC_IRX); do copy_sdk "$$f"; done; \
	echo "== SDK extra IRX =="; \
	for f in $(SDK_EXTRA_IRX); do copy_sdk "$$f"; done; \
	echo "Pronto: $(PKG_DIR)"
clean:
	@set -e; \
	reset=""; green=""; yellow=""; red=""; \
	if [ "$(COLOR)" = "1" ]; then \
		reset="\033[0m"; green="\033[32m"; yellow="\033[33m"; red="\033[31m"; \
	fi; \
	if [ -d "$(OBJ_DIR)" ] || [ -f "$(TARGET_PACKED)" ]; then \
		if rm -rf "$(OBJ_DIR)" && rm -f "$(TARGET_PACKED)"; then \
			printf "$${green}[ CLEAN ]$${reset} BUILD FOLDER DELETED SUCCESSFULLY!\n"; \
		else \
			printf "$${red}[ CLEAN ]$${reset} ERROR -> FAILED TO DELETE BUILD FOLDER!\n"; \
			exit 1; \
		fi; \
	else \
		printf "$${yellow}[ CLEAN ]$${reset} NOTHING TO CLEAN.\n"; \
	fi
list:
	@printf '%s\n' $(SRCS)

count:
	@printf 'sources: %s\n' "$(words $(SRCS))"
	@printf 'objects: %s\n' "$(words $(OBJS))"

# ---- ISO (OPL-compatible, adapted from InfinityStation) ----
#
# OPL (Open PS2 Loader) exige que:
#   1. Nome do arquivo ISO: '<GAME_ID>.<NomeBonito>.iso'
#   2. ELF dentro da ISO chamado exatamente '<GAME_ID>' (sem extensao)
#   3. SYSTEM.CNF com 'BOOT2 = cdrom0:\<GAME_ID>;1'
#
# IMPORTANTE: NAO usar -iso-level 2 ou -full-iso9660-filenames!
# O CDVDMAN do OPL assume ISO9660 level 1 estrito com buffer de
# 14 caracteres por entrada do TOC. Nomes longos no PVD estouram
# o buffer e o OPL pinta a tela branca.
#
# -J -joliet-long adiciona um Joliet SVD com nomes originais (UCS-2)
# para que o launcher mostre nomes bonitos. O OPL so le o PVD
# (sector 16), entao a coexistencia e segura.
#
# SLUS_999.99 e um ID nao alocado pela Sony, comum em homebrew.
# Override: make iso ISO_GAME_ID=SLPM_625.99
#
# Uso:
#   make iso                          # gera ISO sem ROMs
#   make iso roms=<pasta>             # gera ISO com ROMs
#   make iso roms=<pasta> out=<pasta> # gera ISO + copia pra <pasta>
#   make iso roms=<pasta> bgm=<pasta> # + soundtracks .mod/.xm (cdfs:/BGM)

ISO_GAME_ID   ?= SLUS_999.99
ISO_GAME_NAME ?= SNESticle_Revive$(VER_SUFFIX)
ISO_LABEL     ?= SNESTICLE_REVIVE
ISO_ROOT_DIR  ?= $(OBJ_DIR)/iso_root
ISO_OUT       ?= $(OBJ_DIR)/$(ISO_GAME_ID).$(ISO_GAME_NAME).iso
ISO_BOOT      ?= $(ISO_GAME_ID)
ISO_VMODE     ?= NTSC
SMB_CONFIG    ?=

# User-facing knobs (lowercase)
OUT ?=
out ?= $(OUT)
roms ?= $(ROMS)
BGM ?=
bgm ?= $(BGM)

.PHONY: iso-check iso-root iso

# Baixa capas diretamente para uma pasta de ROMs. Diferente de COVER=y no
# alvo `iso`, este alvo altera apenas a pasta indicada adicionando Named_*;
# os arquivos das ROMs nunca sao abertos para escrita.
covers:
	@set -e; \
	if [ -z "$(strip $(roms))" ]; then \
		echo "ERRO: informe a pasta: make covers ROMS=/caminho/das/roms"; \
		exit 1; \
	fi; \
	if [ ! -d "$(roms)" ]; then \
		echo "ERRO: pasta de ROMs nao existe: $(roms)"; \
		exit 1; \
	fi; \
	if ! command -v "$(PYTHON)" >/dev/null 2>&1; then \
		echo "ERRO: Python 3 nao encontrado (PYTHON=$(PYTHON))"; \
		exit 1; \
	fi; \
	"$(PYTHON)" "$(COVER_FETCH_TOOL)" \
		--roms "$(roms)" \
		--output "$(roms)" \
		--system "$(COVER_SYSTEM)" \
		--jobs "$(COVER_JOBS)" \
		--base-url "$(COVER_BASE_URL)"

iso-check:
	@set -e; \
	if command -v mkisofs >/dev/null 2>&1 || command -v genisoimage >/dev/null 2>&1 || command -v xorriso >/dev/null 2>&1; then \
		exit 0; \
	fi; \
	printf "[ SETUP ] ISO tool is missing. Install xorriso now? [y/N] "; \
	if [ "$(AUTO_INSTALL)" = "yes" ] || [ "$(AUTO_INSTALL)" = "1" ]; then ans="y"; \
	elif [ "$(AUTO_INSTALL)" = "no" ] || [ "$(AUTO_INSTALL)" = "0" ]; then ans="n"; \
	else read ans; fi; \
	case "$$ans" in \
		y|Y|yes|YES|s|S|sim|SIM) $(MAKE) --no-print-directory install-iso-tool ;; \
		*) echo "[ SETUP ] skipped ISO tool install"; exit 1 ;; \
	esac
iso-root: $(TARGET_STRIPPED) iso-check
	@rm -rf "$(ISO_ROOT_DIR)"
	@mkdir -p "$(ISO_ROOT_DIR)"
	@# Ship a ps2-packer'd ELF inside the ISO when PACK=1 (default).
	@# The packed stub is self-extracting and behaves exactly like
	@# the original to the BIOS / OPL / wLaunchELF / NetherSX2 /
	@# PCSX2.  ps2-packer typically shrinks the loadable image from
	@# ~1.6 MB to ~490 KB, ~70% off; this comes straight from the
	@# wLaunchELF_ISR Makefile pattern (UNC-BOOT.ELF + BOOT.ELF).
	@# Fall back to a plain ee-strip'd ELF when PACK=0 or when
	@# ps2-packer is not on PATH.  Real PS2 BIOS / OPL / strict
	@# emulators (AetherSX2, ArmSX2) refuse to load ELFs with debug
	@# sections present, so the fallback path strips before copying;
	@# the host build under build/ stays unstripped for symbol info.
	@set -e; \
	use_packed=0; \
	if [ "$(PACK)" = "1" ] && command -v $(PS2_PACKER) >/dev/null 2>&1; then \
		if $(MAKE) -s $(TARGET_PACKED) && [ -s "$(TARGET_PACKED)" ]; then \
			use_packed=1; \
		else \
			echo "[ ISO-ROOT ] AVISO: ps2-packer falhou; caindo pro ELF strip simples"; \
			echo "[ ISO-ROOT ]        (rode 'make packed' isolado pra ver o erro)"; \
		fi; \
	fi; \
	if [ "$$use_packed" = "1" ]; then \
		cp "$(TARGET_PACKED)" "$(ISO_ROOT_DIR)/$(ISO_BOOT)"; \
		echo "[ ISO-ROOT ] packed $(ISO_BOOT) ($$(wc -c <"$(ISO_ROOT_DIR)/$(ISO_BOOT)") bytes)"; \
	else \
		cp "$(TARGET_STRIPPED)" "$(ISO_ROOT_DIR)/$(ISO_BOOT)"; \
		echo "[ ISO-ROOT ] stripped $(ISO_BOOT) ($$(wc -c <"$(ISO_ROOT_DIR)/$(ISO_BOOT)") bytes)"; \
	fi
	@# SYSTEM.CNF must use CRLF line endings: real PS2 BIOS and the
	@# AetherSX2 / ArmSX2 / OPL parsers reject LF-only files (silent
	@# failure: black screen). NetherSX2 accepts LF, which masked the
	@# bug. Use printf with literal \r\n.
	@printf '%s\r\n' \
		"BOOT2 = cdrom0:\\$(ISO_BOOT);1" \
		"VER = 1.00" \
		"VMODE = $(ISO_VMODE)" > "$(ISO_ROOT_DIR)/SYSTEM.CNF"
	@echo "[ ISO-ROOT ] SYSTEM.CNF:"
	@cat "$(ISO_ROOT_DIR)/SYSTEM.CNF"
	@# Optional single-share network config. Keep it opt-in because it may
	@# contain credentials. The runtime also accepts SMB.CNF from the memory
	@# card or beside a standalone ELF.
	@if [ -n "$(strip $(SMB_CONFIG))" ]; then \
		if [ ! -f "$(SMB_CONFIG)" ]; then \
			echo "ERRO: SMB_CONFIG nao existe: $(SMB_CONFIG)"; \
			exit 1; \
		fi; \
		cp -f "$(SMB_CONFIG)" "$(ISO_ROOT_DIR)/SMB.CNF"; \
		echo "[ ISO-ROOT ] SMB.CNF incluido (credenciais nao exibidas)"; \
	fi
	@# No loose IRX files are copied into the ISO any more.  The ELF
	@# embeds every IRX it needs (audsrv, freesd, sio2man, mcman,
	@# mcserv, ps2dev9, netman, smap, ps2ip) via bin2c and loads them
	@# from memory through SifExecModuleBuffer in
	@# src/platform/ps2/system/embedded_irx.cpp.  The iaddis-era
	@# CDVD/SJPCM2/MCSAVE/NETPLAY IRXs have all been retired.
	@if [ -n "$(strip $(roms))" ]; then \
		if [ ! -d "$(roms)" ]; then \
			echo "ERRO: pasta de ROMs nao existe: $(roms)"; \
			exit 1; \
		fi; \
		mkdir -p "$(ISO_ROOT_DIR)/ROMS"; \
		( cd "$(roms)" && \
		  find . -type f \
			\( -iname '*.smc' -o -iname '*.sfc' -o -iname '*.swc' \
			   -o -iname '*.fig' -o -iname '*.nes' -o -iname '*.fds' \
			   -o -iname 'disksys.rom' -o -iname '*.zip' -o -iname '*.gz' \
			   -o -iname '*.png' -o -iname 'COVERS.IDX' \) \
			-exec cp -f --parents {} "$(ISO_ROOT_DIR)/ROMS/" \; ) ; \
		echo "[ ISO-ROOT ] ROMs copied from $(roms)"; \
	else \
		echo "[ ISO-ROOT ] Sem ROMs (use roms=<pasta> para incluir)"; \
	fi
	@set -e; \
	case "$(strip $(cover))" in \
		y|Y|yes|YES|1|s|S|sim|SIM) \
			if [ -z "$(strip $(roms))" ]; then \
				echo "[ COVER ] COVER=y ignorado: nenhuma pasta ROMS= foi informada"; \
			elif ! command -v "$(PYTHON)" >/dev/null 2>&1; then \
				echo "ERRO: COVER=y precisa de Python 3 (PYTHON=$(PYTHON))"; \
				exit 1; \
			else \
				"$(PYTHON)" "$(COVER_FETCH_TOOL)" \
					--roms "$(roms)" \
					--output "$(ISO_ROOT_DIR)/ROMS" \
					--system "$(COVER_SYSTEM)" \
					--jobs "$(COVER_JOBS)" \
					--base-url "$(COVER_BASE_URL)"; \
			fi ;; \
		""|n|N|no|NO|0|nao|NAO) : ;; \
		*) echo "ERRO: COVER/cover aceita somente y ou n (recebido: $(cover))"; exit 1 ;; \
	esac
	@# Soundtracks do menu: copia .mod/.xm de bgm=<pasta> para BGM/ no
	@# ISO, que vira cdfs:/BGM no disco -- uma das pastas que o player
	@# de BGM (mainloop_bgm.cpp) varre por padrao.
	@if [ -n "$(strip $(bgm))" ]; then \
		if [ ! -d "$(bgm)" ]; then \
			echo "ERRO: pasta de BGM nao existe: $(bgm)"; \
			exit 1; \
		fi; \
		mkdir -p "$(ISO_ROOT_DIR)/BGM"; \
		( cd "$(bgm)" && \
		  bgm_count=$$(find . -type f \( -iname '*.mod' -o -iname '*.xm' \) -print | wc -l | tr -d ' '); \
		  if [ "$$bgm_count" -eq 0 ]; then \
			echo "ERRO: nenhuma faixa .mod/.xm encontrada em $(bgm)"; \
			exit 1; \
		  fi; \
		  find . -type f \( -iname '*.mod' -o -iname '*.xm' \) \
			-exec cp -f --parents {} "$(ISO_ROOT_DIR)/BGM/" \; ; \
		  echo "[ ISO-ROOT ] BGM: $$bgm_count faixa(s) de $(bgm) -> cdfs:/BGM" ) ; \
	fi
	@if [ -d "$(CURDIR)/cdroot" ]; then \
		cp -a "$(CURDIR)/cdroot/." "$(ISO_ROOT_DIR)/"; \
		echo "[ ISO-ROOT ] cdroot extras copiados"; \
	fi

# Probe order is mkisofs -> genisoimage -> xorriso. Real mkisofs and
# genisoimage emit a stricter ISO9660 level-1 PVD than xorriso's
# mkisofs emulation, which is what OPL's CDVDMAN expects (it walks
# the path table assuming a 14-char filename buffer; xorriso
# sometimes leaks long names from the Joliet -joliet-long extension
# into the PVD path table and overflows that buffer -> blank screen).
# xorriso stays as a fallback so the build still works on systems
# that only ship libisoburn.
#
# Common flags across all three:
#   -iso-level 1   strict 8.3 names in the PVD (OPL requirement).
#                  Joliet (-J) provides long names in the SVD only.
#   -pad           pad the image to a multiple of 16 sectors. Real
#                  PS2 hardware and AetherSX2 both validate the
#                  trailing sector count; without -pad the disc may
#                  be reported as size 0 by libcdvd.
#   -sysid/-A/-publisher PLAYSTATION   matches the Sony master disc
#                  PVD layout. AetherSX2's CDVD detector keys on
#                  these strings to flag the image as a PS2 game.
iso:
	@reset=""; cyan=""; if [ "$(COLOR)" = "1" ]; then reset="\033[0m"; cyan="\033[36m"; fi; printf "$${cyan}[ ISO ]$${reset} build: JOBS=$(EFFECTIVE_JOBS), LOAD_LIMIT=$(if $(LOAD_LIMIT),$(LOAD_LIMIT),off)\n"
	+@$(MAKE) --no-print-directory build-begin
	+@$(MAKE) --no-print-directory check-env
	+@$(MAKE) --no-print-directory iso-check
	+@$(MAKE) --no-print-directory $(OUTPUT_SYNC) $(PARALLEL_FLAGS) $(TARGET)
	+@$(MAKE) --no-print-directory iso-root
	+@$(MAKE) --no-print-directory iso-build-image
	+@$(MAKE) --no-print-directory build-summary

iso-build-image:
	@set -e; \
	mkdir -p "$$(dirname "$(ISO_OUT)")" "$(OBJ_DIR)/.logs"; \
	log="$(OBJ_DIR)/.logs/iso_$$(basename "$(ISO_OUT)").log"; \
	name=$$(basename "$(ISO_OUT)"); \
	start=$$(date +%s%N); \
	tool=""; \
	if command -v mkisofs >/dev/null 2>&1; then tool="mkisofs"; \
	elif command -v genisoimage >/dev/null 2>&1; then tool="genisoimage"; \
	elif command -v xorriso >/dev/null 2>&1; then tool="xorriso"; \
	else echo "ERROR: no ISO generator found"; exit 1; fi; \
	if [ "$$tool" = "xorriso" ]; then \
		xorriso -as mkisofs \
			-iso-level 1 -pad \
			-V "$(ISO_LABEL)" \
			-sysid PLAYSTATION \
			-A PLAYSTATION \
			-publisher PLAYSTATION \
			-J -joliet-long \
			-o "$(ISO_OUT)" \
			"$(ISO_ROOT_DIR)" > "$$log" 2>&1; \
	else \
		"$$tool" \
			-iso-level 1 -pad \
			-V "$(ISO_LABEL)" \
			-sysid PLAYSTATION \
			-A PLAYSTATION \
			-publisher PLAYSTATION \
			-J -joliet-long \
			-o "$(ISO_OUT)" \
			"$(ISO_ROOT_DIR)" > "$$log" 2>&1; \
	fi; \
	rc=$$?; \
	end=$$(date +%s%N); \
	elapsed=$$(awk "BEGIN { printf \"%.2f\", ($$end - $$start) / 1000000000 }"); \
	reset=""; green=""; red=""; cyan=""; \
	if [ "$(COLOR)" = "1" ]; then reset="\033[0m"; green="\033[32m"; red="\033[31m"; cyan="\033[36m"; fi; \
	if [ "$$rc" -ne 0 ]; then \
		msg=$$(grep -Eim1 "error:|fatal:|failed|cannot|No such file" "$$log" | sed "s/^[[:space:]]*//" | cut -c1-70); \
		[ -n "$$msg" ] || msg="ISO generation failed"; \
		printf "$${cyan}[ ISO ]$${reset} %-24s [ $${red}ERROR$${reset} -> %ss -> %s ]\n" "$$name" "$$elapsed" "$$msg"; \
		tail -60 "$$log"; \
		exit "$$rc"; \
	fi; \
	bytes=$$(wc -c <"$(ISO_OUT)" | tr -d " "); \
	printf "$${cyan}[ ISO ]$${reset} %-24s [ $${green}OK$${reset} -> %ss -> %s bytes ]\n" "$$name" "$$elapsed" "$$bytes"; \
	printf "%s\n" "$(ISO_OUT)" > "$(BUILD_OUTPUT_FILE)"; \
	if [ -n "$(strip $(out))" ]; then \
		mkdir -p "$(out)"; \
		cp -f "$(ISO_OUT)" "$(out)/"; \
		cp -f "$(TARGET_STRIPPED)" "$(out)/$(ELF_OUT_NAME).elf"; \
		copied="$(out)/$$(basename "$(ISO_OUT)"); $(out)/$(ELF_OUT_NAME).elf"; \
		printf "$${green}[ COPY ]$${reset} ISO -> $(out)/$$(basename "$(ISO_OUT)")\n"; \
		printf "$${green}[ COPY ]$${reset} ELF -> $(out)/$(ELF_OUT_NAME).elf\n"; \
		if [ "$(PACK)" = "1" ] && [ -f "$(TARGET_PACKED)" ]; then \
			cp -f "$(TARGET_PACKED)" "$(out)/$(ELF_OUT_NAME).packed.elf"; \
			copied="$$copied; $(out)/$(ELF_OUT_NAME).packed.elf"; \
			printf "$${green}[ COPY ]$${reset} PACKED ELF -> $(out)/$(ELF_OUT_NAME).packed.elf\n"; \
		fi; \
		printf "%s\n" "$$copied" > "$(BUILD_COPIED_FILE)"; \
	fi

# ---- /ISO ----

# Keep the measured EE scheduler optimization local to these files.
# Do not raise the global optimization level (the audio mixer requires -O1).
$(OBJ_DIR)/snes/core/snsa1.o: private CXXFLAGS += -O3
$(OBJ_DIR)/snes/core/snes.o: private CXXFLAGS += -O3
$(OBJ_DIR)/snes/cpu/sncpu.o: private CFLAGS += -O3

# Keep the SuperFX optimization level isolated from the rest of the emulator.
$(OBJ_DIR)/snes/core/sngsu.o: src/snes/core/sngsu.cpp | $(OBJ_DIR)
	$(call RUN_COMPILE,CXX,$<,$(COMPILER_LAUNCHER) $(EE_CXX) $(CXXFLAGS) $(DEPFLAGS) -O$(SNGSU_OPT_LEVEL) $(INCS) -c "$<" -o "$@")

# GCC 15.2 -O2 corrompe asm 128-bit do _MixChannel (audio direito quebrado).
# Fix do hugorsgarcia/PS2SNESticle (PORTING.md Bug 7).
$(OBJ_DIR)/snes/apu/snspcmix.o: src/snes/apu/snspcmix.cpp | $(OBJ_DIR)
	$(call RUN_COMPILE,CXX,$<,$(COMPILER_LAUNCHER) $(EE_CXX) $(CXXFLAGS) $(DEPFLAGS) -O1 $(INCS) -c "$<" -o "$@")
fast:
	@reset=""; cyan=""; if [ "$(COLOR)" = "1" ]; then reset="\033[0m"; cyan="\033[36m"; fi; printf "$${cyan}[ FAST ]$${reset} build: JOBS=$(EFFECTIVE_JOBS), LOAD_LIMIT=$(if $(LOAD_LIMIT),$(LOAD_LIMIT),off)\n"
	+@$(MAKE) --no-print-directory build-begin
	+@$(MAKE) --no-print-directory check-env
	+@$(MAKE) --no-print-directory $(OUTPUT_SYNC) $(PARALLEL_FLAGS) $(TARGET)
	+@$(MAKE) --no-print-directory copy-output
	+@$(MAKE) --no-print-directory build-summary
serial:
	@reset=""; green=""; if [ "$(COLOR)" = "1" ]; then reset="\033[0m"; green="\033[32m"; fi; printf "$${green}[ SERIAL ]$${reset} single job build\n"
	+@$(MAKE) --no-print-directory -j1 all

turbo:
	@reset=""; yellow=""; if [ "$(COLOR)" = "1" ]; then reset="\033[0m"; yellow="\033[33m"; fi; printf "$${yellow}[ TURBO ]$${reset} aggressive build: JOBS=4 (or inherited -j), LOAD_LIMIT=$(if $(LOAD_LIMIT),$(LOAD_LIMIT),off)\n"
	+@$(MAKE) --no-print-directory check-env
	+@$(MAKE) --no-print-directory $(OUTPUT_SYNC) $(if $(filter -j% --jobs%,$(MAKEFLAGS)),,-j4) $(if $(strip $(LOAD_LIMIT)),-l$(LOAD_LIMIT)) $(TARGET)

rebuild-fast:
	+@$(MAKE) --no-print-directory clean
	+@$(MAKE) --no-print-directory check-env
	+@$(MAKE) --no-print-directory $(OUTPUT_SYNC) $(PARALLEL_FLAGS) $(TARGET)

help:
	@reset=""; cyan=""; green=""; yellow=""; \
	if [ "$(COLOR)" = "1" ]; then \
		reset="\033[0m"; cyan="\033[36m"; green="\033[32m"; yellow="\033[33m"; \
	fi; \
	printf "$${cyan}[ HELP ]$${reset} SNESticleRevive Makefile\n"; \
	printf "\n"; \
	printf "$${green}Build commands:$${reset}\n"; \
	printf "  make                         Build ELF, auto JOBS (up to 4)\n"; \
	printf "  make JOBS=2                  Build ELF with 2 workers\n"; \
	printf "  make JOBS=3                  Build ELF with 3 workers\n"; \
	printf "  make serial                  Build with one worker\n"; \
	printf "  make turbo                   Build with 4 workers\n"; \
	printf "  make rebuild-fast            Clean and rebuild\n"; \
	printf "  make clean                   Delete build folder\n"; \
	printf "\n"; \
	printf "$${green}Output commands:$${reset}\n"; \
	printf "  make OUT=/sdcard             Build and copy SNESticle.elf to OUT\n"; \
	printf "  make out=/sdcard             Same as OUT=/sdcard\n"; \
	printf "  make elf OUT=/sdcard         Build ELF/packed ELF and copy to OUT\n"; \
	printf "  make iso ROMS=/path OUT=/out Build ISO with ROM folder and copy to OUT\n"; \
	printf "  make iso roms=/path out=/out Same as uppercase variables\n"; \
	printf "  make iso ROMS=/p OUT=/o JOBS=3  Parallel ISO build (now honors JOBS)\n"; \
	printf "  make iso ROMS=/p COVER=y       Fetch all Libretro art into the ISO\n"; \
	printf "  make iso SMB_CONFIG=/p/SMB.CNF Add read-only SMB share config\n"; \
	printf "  make covers ROMS=/path         Fetch art beside ROMs for any device\n"; \
	printf "  make iso PACK=0              Build ISO using unpacked ELF\n"; \
	printf "\n"; \
	printf "$${green}Info commands:$${reset}\n"; \
	printf "  make list                    List source files used by build\n"; \
	printf "  make count                   Count source files\n"; \
	printf "  make check-env               Check PS2DEV/PS2SDK environment\n"; \
	printf "\n"; \
	printf "$${green}PS2DEV commands:$${reset}\n"; \
	printf "  make install-ps2dev-tar      Download/extract prebuilt PS2DEV\n"; \
	printf "  make ps2dev-env              Write PS2DEV env file\n"; \
	printf "\n"; \
	printf "$${green}Useful variables:$${reset}\n"; \
	printf "  JOBS=auto                    Number of build workers (make -j also supported)\n"; \
	printf "  LOAD_LIMIT=N                 Optional load limit (default: off)\n"; \
	printf "  COLOR=0                      Disable colored output\n"; \
	printf "  SHOW_WARN_LOG=1              Print full warning logs\n"; \
	printf "  VERBOSE=1                    Show full warning AND error text (no truncation)\n"; \
	printf "  PROFILE=1                    Enable on-screen profiler (press R3 in-game)\n"; \
	printf "  SNES_DIAGNOSTICS=1           Universal low-overhead SNES diagnostic report\n"; \
	printf "  SNES_DIAGNOSTICS=2           Automatic deep PPU/DMA/chip capture\n"; \
	printf "  SNES_TARGET_PROFILE=1        Coarse target timing HUD (diagnostics=0)\n"; \
	printf "  SNES_SPC_VOICE_MMI=0         Use the scalar S-DSP voice mixer for A/B\n"; \
	printf "  SNES_SPC_BRR_CACHE=0         Decode each BRR block without cache for A/B\n"; \
	printf "  SNES_SPC_FIR_MMI=0           Use scalar full-eight-tap FIR for A/B\n"; \
	printf "  SNES_OBJ_CACHE=0             Disable OBJ 4bpp CHR cache for A/B tests\n"; \
	printf "  SNES_OBJ_SKIP_EMPTY=0        Disable transparent OBJ compaction for A/B tests\n"; \
	printf "  SNES_OBJ_DENSE_COPY=0        Disable full-row OBJ memcpy fast path for A/B tests\n"; \
	printf "  SNES_BG_CHR_CACHE=0          Disable physical BG 2bpp/4bpp cache for A/B\n"; \
	printf "  SNES_BG_CHR_REPEAT_FINAL=0   Disable final repeated-CHR row reuse for A/B\n"; \
	printf "  SNES_BG_CACHE=0              Disable decoded BG/hires line caches for A/B\n"; \
	printf "  SNES_BG_CACHE_MODE1=0        Disable Mode 1 decoded line cache only\n"; \
	printf "  SNES_BG_CACHE_BORROW_PIXELS=0 Materialize cached BG pixels for A/B\n"; \
	printf "  SNES_BG_CACHE_EARLY_MODE03=0 Disable pre-map Mode 0/3 line probe for A/B\n"; \
	printf "  SNES_BG_CACHE_EARLY_MODE1=1  Enable experimental pre-map Mode 1 line probe for A/B\n"; \
	printf "  SNES_BG_CACHE_MODE5=0        Disable Mode 5 decoded line cache only\n"; \
	printf "  SNES_BG_CACHE_OPT=0          Disable Mode 2 decoded line cache\n"; \
	printf "  SNES_BG_CACHE_MODE2_NORMAL=0 Disable ordinary Mode 2 cache, keep OPT\n"; \
	printf "  SNES_BG_CACHE_ROWMEMO=0      Disable fast dependency row memo for A/B\n"; \
	printf "  SNES_BG_CACHE_ROWMEMO_MULTI=0 Use legacy single-entry row memo for A/B\n"; \
	printf "  SNES_BG_CACHE_PACKED_KEY=0   Use legacy field-by-field BG line key for A/B\n"; \
	printf "  SNES_BG_CACHE_MOSAIC=0       Disable exact-phase mosaic line cache for A/B\n"; \
	printf "  SNES_BG_CACHE_FAST_STAMP=0   Use original CHR stamp walk for A/B\n"; \
	printf "  SNES_BG_CACHE_FAST_COPY=0    Use generic memcpy for BG line copies for A/B\n"; \
	printf "  SNES_BG_CACHE_MASKCLASS=0    Disable cached-mask classification fast path for A/B\n"; \
	printf "  SNES_BG_COMPOSE_MASKCLASS=0  Disable mask-class BG composition shortcuts for A/B\n"; \
	printf "  SNES_WINDOW_MASK_CACHE=0      Disable per-line window-mask cache for A/B\n"; \
	printf "  SNES_COLORMATH_ATTR_CACHE=0   Disable GS color-attribute cache for A/B\n"; \
	printf "  SNES_GS_SCRATCH_LUT=0         Keep GS palette LUTs in EE RAM for A/B\n"; \
	printf "  SNES_HDMA_ACTIVE_LIST=0       Disable compact HDMA channel iteration for A/B\n"; \
	printf "  SNES_SAFE_FRAMESKIP=0        Disable missed-VBlank video recovery for A/B\n"; \
	printf "  SNES_MAX_CATCHUP_FRAMES=3    Maximum hidden catch-up frames per presentation\n"; \
	printf "  OUT=/path                    Copy final ELF to this folder\n"; \
	printf "  out=/path                    Same as OUT=/path\n"; \
	printf "  ROMS=/path                   ROM folder for ISO build\n"; \
	printf "  roms=/path                   Same as ROMS=/path\n"; \
	printf "  SMB_CONFIG=/path/SMB.CNF     Copy SMB network config into ISO root\n"; \
	printf "  COVER=n                      No network/downloads (default)\n"; \
	printf "  COVER=y / cover=y            Auto-fetch box/title/snap/logo for ISO\n"; \
	printf "  COVER_SYSTEM=auto            Detect SNES/NES; accepts snes or nes\n"; \
	printf "  COVER_JOBS=6                 Parallel thumbnail downloads\n"; \
	printf "  PACK=1                       Use packed ELF when possible\n"; \
	printf "  PS2DEV=/path                 Override PS2DEV install path\n"; \
	printf "  AUTO_INSTALL=ask             Ask before installing missing tools\n"; \
	printf "  AUTO_INSTALL=yes             Install missing tools without asking\n"; \
	printf "  AUTO_INSTALL=no              Never install missing tools\n"; \
	printf "\n"; \
	printf "$${yellow}Examples:$${reset}\n"; \
	printf "  make\n"; \
	printf "  make JOBS=2\n"; \
	printf "  make OUT=/sdcard\n"; \
	printf "  make iso ROMS=/sdcard/roms_snes OUT=/sdcard/ps2 COVER=y\n"; \
	printf "  make covers ROMS=/sdcard/roms_snes\n"

ensure-ps2dev:
	@set -e; \
	if [ -d "$(PS2SDK)" ] && { [ -x "$(PS2DEV)/ee/bin/ee-gcc" ] || [ -x "$(PS2DEV)/ee/bin/mips64r5900el-ps2-elf-gcc" ] || command -v ee-gcc >/dev/null 2>&1 || command -v mips64r5900el-ps2-elf-gcc >/dev/null 2>&1; }; then \
		$(MAKE) --no-print-directory ps2dev-env >/dev/null; \
	else \
		printf "[ SETUP ] PS2DEV/PS2SDK is missing. Install now? [y/N] "; \
		if [ "$(AUTO_INSTALL)" = "yes" ] || [ "$(AUTO_INSTALL)" = "1" ]; then ans="y"; \
		elif [ "$(AUTO_INSTALL)" = "no" ] || [ "$(AUTO_INSTALL)" = "0" ]; then ans="n"; \
		else read ans; fi; \
		case "$$ans" in \
			y|Y|yes|YES|s|S|sim|SIM) $(MAKE) --no-print-directory install-ps2dev-tar ;; \
			*) echo "[ SETUP ] skipped PS2DEV install"; exit 1 ;; \
		esac; \
	fi
install-ps2dev-tar:
	@set -e; \
	url="$(PS2DEV_URL)"; \
	arch=$$(uname -m); \
	if [ "$$url" = "auto" ]; then \
		case "$$arch" in \
			aarch64|arm64|armv7*|armv8*) url="$(PS2DEV_URL_ARM)" ;; \
			*) url="$(PS2DEV_URL_DEFAULT)" ;; \
		esac; \
	fi; \
	echo "[ps2dev] arch=$$arch"; \
	echo "[ps2dev] url=$$url"; \
	echo "[ps2dev] prefix=$(PS2DEV)"; \
	echo "[ps2dev] cache=$(PS2DEV_ARCHIVE_DIR)"; \
	if ! command -v wget >/dev/null 2>&1; then \
		echo "[ps2dev] wget not found"; \
		exit 1; \
	fi; \
	if ! command -v tar >/dev/null 2>&1; then \
		echo "[ps2dev] tar not found"; \
		exit 1; \
	fi; \
	mkdir -p "$(PS2DEV)" "$(PS2DEV_ARCHIVE_DIR)"; \
	if [ -f "$(PS2DEV_ARCHIVE)" ]; then \
		if tar -tzf "$(PS2DEV_ARCHIVE)" >/dev/null 2>&1; then \
			echo "[ps2dev] using cached archive"; \
		else \
			echo "[ps2dev] cached archive is broken"; \
			rm -f "$(PS2DEV_ARCHIVE)"; \
		fi; \
	fi; \
	if [ ! -f "$(PS2DEV_ARCHIVE)" ]; then \
		echo "[ps2dev] downloading"; \
		wget -c -O "$(PS2DEV_ARCHIVE).tmp" "$$url"; \
		tar -tzf "$(PS2DEV_ARCHIVE).tmp" >/dev/null; \
		mv -f "$(PS2DEV_ARCHIVE).tmp" "$(PS2DEV_ARCHIVE)"; \
	fi; \
	echo "[ps2dev] extracting"; \
	tar -xzf "$(PS2DEV_ARCHIVE)" --strip-components=1 -C "$(PS2DEV)"; \
	$(MAKE) --no-print-directory ps2dev-env >/dev/null; \
	if [ -d "$(PS2SDK)" ] && { [ -x "$(PS2DEV)/ee/bin/ee-gcc" ] || [ -x "$(PS2DEV)/ee/bin/mips64r5900el-ps2-elf-gcc" ]; }; then \
		echo "[ps2dev] done"; \
	else \
		echo "[ps2dev] install failed"; \
		exit 1; \
	fi

ps2dev-env:
	@mkdir -p "$(PS2DEV)"
	@printf '%s\n' \
	'export PS2DEV="$(PS2DEV)"' \
	'export PS2SDK="$(PS2SDK)"' \
	'export GSKIT="$(GSKIT)"' \
	'export PATH="$$PS2DEV/bin:$$PS2DEV/ee/bin:$$PS2DEV/iop/bin:$$PS2DEV/dvp/bin:$$PS2SDK/bin:$$PATH"' \
	> "$(PS2DEV_ENV)"
	@echo "[ps2dev] env file: $(PS2DEV_ENV)"

build-begin:
	@mkdir -p "$(BUILD_META_DIR)"
	@: > "$(BUILD_OK_FILE)"
	@: > "$(BUILD_WARN_FILE)"
	@: > "$(BUILD_ERROR_FILE)"
	@: > "$(BUILD_TIMINGS_FILE)"
	@rm -f "$(BUILD_COPIED_FILE)" "$(BUILD_OUTPUT_FILE)"
	@date +%s > "$(BUILD_START_EPOCH)"
	@date "+%Y-%m-%d %H:%M:%S" > "$(BUILD_START_TEXT)"

copy-output: $(TARGET_STRIPPED)
	@if [ -n "$(strip $(out))" ]; then \
		mkdir -p "$(out)"; \
		cp -f "$(TARGET_STRIPPED)" "$(out)/$(ELF_OUT_NAME).elf"; \
		bytes=$$(wc -c <"$(TARGET_STRIPPED)"); \
		reset=""; green=""; \
		if [ "$(COLOR)" = "1" ]; then reset="\033[0m"; green="\033[32m"; fi; \
		printf "$${green}[ COPY ]$${reset} $(ELF_OUT_NAME).elf -> $(out)/ (%s bytes)\n" "$$bytes"; \
		mkdir -p "$(BUILD_META_DIR)"; \
		printf "%s\n" "$(out)/$(ELF_OUT_NAME).elf" > "$(BUILD_COPIED_FILE)"; \
	fi

build-summary:
	@set -e; \
	mkdir -p "$(BUILD_META_DIR)"; \
	end_epoch=$$(date +%s); \
	end_text=$$(date "+%Y-%m-%d %H:%M:%S"); \
	start_epoch=$$(cat "$(BUILD_START_EPOCH)" 2>/dev/null || echo "$$end_epoch"); \
	start_text=$$(cat "$(BUILD_START_TEXT)" 2>/dev/null || echo "unknown"); \
	seconds=$$((end_epoch - start_epoch)); \
	mins=$$((seconds / 60)); \
	secs=$$((seconds % 60)); \
	ok=$$(wc -l < "$(BUILD_OK_FILE)" 2>/dev/null || echo 0); \
	warn=$$(wc -l < "$(BUILD_WARN_FILE)" 2>/dev/null || echo 0); \
	err=$$(wc -l < "$(BUILD_ERROR_FILE)" 2>/dev/null || echo 0); \
	total=$$((ok + warn + err)); \
	copied=$$(cat "$(BUILD_COPIED_FILE)" 2>/dev/null || true); \
	[ -n "$$copied" ] || copied="no"; \
	output=$$(cat "$(BUILD_OUTPUT_FILE)" 2>/dev/null || true); \
	[ -n "$$output" ] || output="$(TARGET)"; \
	reset=""; cyan=""; green=""; yellow=""; red=""; \
	if [ "$(COLOR)" = "1" ]; then \
		reset="\033[0m"; cyan="\033[36m"; green="\033[32m"; yellow="\033[33m"; red="\033[31m"; \
	fi; \
	printf "\n$${cyan}[ SUMMARY ]$${reset}\n"; \
	printf "Started : %s\n" "$$start_text"; \
	printf "Finished: %s\n" "$$end_text"; \
	printf "Duration: %02dm %02ds\n" "$$mins" "$$secs"; \
	printf "Files   : %s compiled\n" "$$total"; \
	printf "OK      : $${green}%s$${reset}\n" "$$ok"; \
	printf "WARN    : $${yellow}%s$${reset}\n" "$$warn"; \
	printf "ERROR   : $${red}%s$${reset}\n" "$$err"; \
	printf "Jobs    : %s\n" "$(EFFECTIVE_JOBS)"; \
	printf "Output  : %s\n" "$$output"; \
	printf "Copied  : %s\n" "$$copied"; \
	if [ -s "$(BUILD_TIMINGS_FILE)" ]; then \
		printf "\nSlowest compilations (seconds, source):\n"; \
		LC_ALL=C sort -nr "$(BUILD_TIMINGS_FILE)" | head -10; \
	fi

ensure-iso-tool:
	@set -e; \
	if command -v mkisofs >/dev/null 2>&1 || command -v genisoimage >/dev/null 2>&1 || command -v xorriso >/dev/null 2>&1; then \
		exit 0; \
	fi; \
	printf "[ SETUP ] ISO tool is missing. Install xorriso now? [y/N] "; \
	if [ "$(AUTO_INSTALL)" = "yes" ] || [ "$(AUTO_INSTALL)" = "1" ]; then ans="y"; \
	elif [ "$(AUTO_INSTALL)" = "no" ] || [ "$(AUTO_INSTALL)" = "0" ]; then ans="n"; \
	else read ans; fi; \
	case "$$ans" in \
		y|Y|yes|YES|s|S|sim|SIM) $(MAKE) --no-print-directory install-iso-tool ;; \
		*) echo "[ SETUP ] skipped ISO tool install"; exit 1 ;; \
	esac
install-iso-tool:
	@set -e; \
	echo "[ SETUP ] installing xorriso"; \
	if command -v apt-get >/dev/null 2>&1; then \
		apt-get update; \
		apt-get install -y xorriso; \
	elif command -v pkg >/dev/null 2>&1; then \
		pkg install -y xorriso; \
	elif command -v pacman >/dev/null 2>&1; then \
		pacman -S --needed --noconfirm xorriso; \
	else \
		echo "[ SETUP ] no supported package manager found"; \
		exit 1; \
	fi
ensure-ps2-packer:
	@set -e; \
	if [ -n "$(PS2_PACKER)" ] && [ -x "$(PS2_PACKER)" ]; then \
		exit 0; \
	fi; \
	printf "[ SETUP ] ps2-packer is missing. Install now? [y/N] "; \
	if [ "$(AUTO_INSTALL)" = "yes" ] || [ "$(AUTO_INSTALL)" = "1" ]; then ans="y"; \
	elif [ "$(AUTO_INSTALL)" = "no" ] || [ "$(AUTO_INSTALL)" = "0" ]; then ans="n"; \
	else read ans; fi; \
	case "$$ans" in \
		y|Y|yes|YES|s|S|sim|SIM) $(MAKE) --no-print-directory install-ps2-packer ;; \
		*) echo "[ SETUP ] skipped ps2-packer install"; exit 1 ;; \
	esac

install-ps2-packer:
	@set -e; \
	echo "[ SETUP ] installing ps2-packer"; \
	if command -v pacman >/dev/null 2>&1; then \
		pacman -S --needed --noconfirm ps2-packer; \
	else \
		if command -v apt-get >/dev/null 2>&1; then \
			apt-get update; \
			apt-get install -y git make gcc g++ zlib1g-dev liblzma-dev liblzo2-dev liblz4-dev; \
		elif command -v pkg >/dev/null 2>&1; then \
			pkg install -y git make clang zlib xz lz4; \
		fi; \
		test -d "$(PS2SDK)" || (echo "[ SETUP ] PS2SDK missing. Run: make install-ps2dev-tar"; exit 1); \
		mkdir -p "$(PS2DEV_CACHE_DIR)"; \
		if [ ! -d "$(PS2_PACKER_SRC_DIR)/.git" ]; then \
			rm -rf "$(PS2_PACKER_SRC_DIR)"; \
			git clone --depth=1 "$(PS2_PACKER_REPO)" "$(PS2_PACKER_SRC_DIR)"; \
		else \
			git -C "$(PS2_PACKER_SRC_DIR)" pull --ff-only || true; \
		fi; \
		$(MAKE) -C "$(PS2_PACKER_SRC_DIR)" clean >/dev/null 2>&1 || true; \
		$(MAKE) -C "$(PS2_PACKER_SRC_DIR)" install PREFIX="$(PS2DEV)" PS2DEV="$(PS2DEV)" PS2SDK="$(PS2SDK)"; \
	fi; \
	if [ -x "$(PS2DEV)/bin/ps2-packer" ] || command -v ps2-packer >/dev/null 2>&1; then \
		echo "[ SETUP ] ps2-packer installed"; \
	else \
		echo "[ SETUP ] ps2-packer install failed"; \
		exit 1; \
	fi

ensure-local-ps2-packer:
	@set -e; \
	if [ -x "$(PS2_PACKER_LOCAL)" ] && [ -f "$(PS2_PACKER_SRC_DIR)/stub/lzma-1d00-stub" ]; then \
		exit 0; \
	fi; \
	printf "[ SETUP ] ps2-packer/stubs are missing. Build now? [y/N] "; \
	if [ "$(AUTO_INSTALL)" = "yes" ] || [ "$(AUTO_INSTALL)" = "1" ]; then ans="y"; \
	elif [ "$(AUTO_INSTALL)" = "no" ] || [ "$(AUTO_INSTALL)" = "0" ]; then ans="n"; \
	else read ans; fi; \
	case "$$ans" in \
		y|Y|yes|YES|s|S|sim|SIM) ;; \
		*) echo "[ SETUP ] skipped ps2-packer build"; exit 1 ;; \
	esac; \
	host_cc=$$(command -v cc 2>/dev/null || command -v gcc 2>/dev/null || command -v clang 2>/dev/null || true); \
	if [ -z "$$host_cc" ]; then \
		echo "ERROR: no host C compiler found"; \
		echo "Install with: apt install build-essential"; \
		exit 1; \
	fi; \
	if ! command -v git >/dev/null 2>&1; then \
		echo "ERROR: git not found"; \
		exit 1; \
	fi; \
	if [ ! -d "$(PS2_PACKER_SRC_DIR)/.git" ]; then \
		echo "[ PACK ] fetching ps2-packer source"; \
		rm -rf "$(PS2_PACKER_SRC_DIR)"; \
		mkdir -p "$(dir $(PS2_PACKER_SRC_DIR))"; \
		git clone --depth=1 "$(PS2_PACKER_REPO_URL)" "$(PS2_PACKER_SRC_DIR)"; \
	fi; \
	echo "[ PACK ] building ps2-packer with stubs"; \
	PATH="$(PS2DEV)/bin:$(PS2DEV)/ee/bin:$(PS2DEV)/iop/bin:$(PS2DEV)/dvp/bin:$(PS2SDK)/bin:$$PATH" \
	$(MAKE) -C "$(PS2_PACKER_SRC_DIR)" all CC="$$host_cc" BIN2C="$(BIN2C)" PS2DEV="$(PS2DEV)" PS2SDK="$(PS2SDK)" >/dev/null; \
	test -x "$(PS2_PACKER_LOCAL)" || (echo "ERROR: local ps2-packer was not built"; exit 1); \
	test -f "$(PS2_PACKER_SRC_DIR)/stub/lzma-1d00-stub" || (echo "ERROR: ps2-packer stub was not built"; exit 1)
