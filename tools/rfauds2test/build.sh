#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
flags=(-std=c11 -O2 -pthread -Wall -Wextra -Werror -DCODE_PLATFORM=1 -DCODE_DEBUG=0 -DCODE_PROFILE=0)
if [[ ${SANITIZE:-0} == 1 ]]; then
    flags+=(-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all)
fi
"${CC:-gcc}" "${flags[@]}" -Iinclude -I../../src/common/base -I../../src/modules/audio \
    -I../../src/snes/core -I../../src/third_party/rfauds2/include \
    adapter_test.c ../../src/modules/audio/audio_rfauds2.c -o adapter_test
./adapter_test
test_bin=$(mktemp)
trap 'rm -f "$test_bin"' EXIT
"${CC:-gcc}" "${flags[@]}" -I../../src/modules/audio diag_line_queue_test.c -o "$test_bin"
"$test_bin"

"${CC:-gcc}" "${flags[@]}" -I../../src/modules/audio audrate_test.c -o "$test_bin"
"$test_bin"

"${CC:-gcc}" "${flags[@]}" -I../../src/modules/audio audstretch_test.c -lm -o "$test_bin"
"$test_bin"

# Exercise the actual IOP scheduler in the vendored driver, including missed deadlines.
"${CC:-gcc}" "${flags[@]}" -I../../src/third_party/rfauds2/src/iop/src \
    refill_state_test.c ../../src/third_party/rfauds2/src/iop/src/refill_state.c -o "$test_bin"
"$test_bin"
"${CC:-gcc}" "${flags[@]}" -I../../src/modules/audio audcontinuity_test.c -o "$test_bin"
"$test_bin"
# Compile and exercise the diagnostic branch as well as the Release adapter.
"${CC:-gcc}" "${flags[@]}" -DSNDBG_LOG=1 -Iinclude -I../../src/common/base -I../../src/modules/audio \
    -I../../src/snes/core -I../../src/third_party/rfauds2/include \
    adapter_test.c ../../src/modules/audio/audio_rfauds2.c -o "$test_bin"
"$test_bin"
