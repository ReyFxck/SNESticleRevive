#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/../.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
flags=(-O2 -fno-strict-aliasing -fwrapv -ffunction-sections -fdata-sections
       -DCODE_PLATFORM=1 -DCODE_DEBUG=0 -DCODE_PROFILE=0 -DSNDBG_LOG=0
       -I src/common/base -I src/common/render -I src/common/debug
       -I src/snes/apu -I src/snes/core -I src/snes/cpu)
${CC:-cc} "${flags[@]}" -c src/snes/apu/snspcbrr.c -o "$work/brr.o"
${CXX:-c++} "${flags[@]}" -Wl,--gc-sections tools/pputest/mixer_feedback_test.cpp \
    src/snes/apu/snspcmix.cpp src/snes/apu/snspcdsp.cpp "$work/brr.o" \
    src/common/render/mixbuffer.cpp -o "$work/test"
"$work/test" > "$work/cached.txt"
cat "$work/cached.txt"
${CXX:-c++} "${flags[@]}" -DSNSPCDSP_BRR_CACHE=0 -Wl,--gc-sections tools/pputest/mixer_feedback_test.cpp \
    src/snes/apu/snspcmix.cpp src/snes/apu/snspcdsp.cpp "$work/brr.o" \
    src/common/render/mixbuffer.cpp -o "$work/test-no-cache"
"$work/test-no-cache" > "$work/uncached.txt"
diff -u "$work/uncached.txt" "$work/cached.txt"
# Exercise the exact PS2 prefix/tail routing with a portable leaf model.
${CXX:-c++} "${flags[@]}" -DSNSPCDSP_MMI_HOST_TEST=1 -Wl,--gc-sections tools/pputest/mixer_feedback_test.cpp \
    src/snes/apu/snspcmix.cpp src/snes/apu/snspcdsp.cpp "$work/brr.o" \
    src/common/render/mixbuffer.cpp -o "$work/test-mmi-wrapper"
"$work/test-mmi-wrapper"
# Compare actual streaming PCM to an independent cubic resampling oracle.
${CXX:-c++} "${flags[@]}" -I src/modules/audio -Wl,--gc-sections \
    tools/pputest/audio_resampler_test.cpp src/common/render/audmixbuffer.cpp \
    src/common/render/mixbuffer.cpp -o "$work/test-resampler"
"$work/test-resampler"

# Synthetic clicks and discontinuities: no ROM or output hardware needed.
${CXX:-c++} "${flags[@]}" -Wl,--gc-sections tools/pputest/audio_discontinuity_test.cpp \
    src/snes/apu/snspcmix.cpp src/snes/apu/snspcdsp.cpp "$work/brr.o" \
    src/common/render/mixbuffer.cpp -o "$work/test-discontinuity"
"$work/test-discontinuity"
