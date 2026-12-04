#!/usr/bin/env bash
# Compare whole-mixer host timings while requiring identical PCM/state hashes.
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
flags=(-O2 -fno-strict-aliasing -fwrapv -ffunction-sections -fdata-sections
       -DCODE_PLATFORM=1 -DCODE_DEBUG=0 -DCODE_PROFILE=0 -DSNDBG_LOG=0
       -I src/common/base -I src/common/render -I src/common/debug
       -I src/snes/apu -I src/snes/core -I src/snes/cpu)
"${CC:-cc}" "${flags[@]}" -c src/snes/apu/snspcbrr.c -o "$tmp/brr.o"
for variant in before after; do
    mix=src/snes/apu/snspcmix.cpp
    [[ $variant != before ]] || mix=$1/snspcmix.cpp
    "${CXX:-c++}" "${flags[@]}" -Wl,--gc-sections tools/pputest/mixer_feedback_test.cpp \
        "$mix" src/snes/apu/snspcdsp.cpp "$tmp/brr.o" src/common/render/mixbuffer.cpp -o "$tmp/$variant"
done
python3 - "$tmp" <<'PY'
import subprocess,statistics,sys,time
from pathlib import Path
p=Path(sys.argv[1]); samples={'before':[],'after':[]}; expected=None
for i in range(7):
    for variant in ('before','after') if i%2==0 else ('after','before'):
        t=time.monotonic()
        result=subprocess.check_output([str(p/variant)])
        samples[variant].append(time.monotonic()-t)
        if expected is None: expected=result
        assert expected==result
a,b=[statistics.median(samples[v]) for v in ('before','after')]
print(f'Whole mixer fixture: {a:.5f} -> {b:.5f} s ({(a-b)/a*100:+.2f}% less time); exact PCM and state hashes.')
PY
