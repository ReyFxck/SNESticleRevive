#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
for v in before after; do
  dir=src/snes/ppu
  if [[ $v == before ]]; then dir=$1; fi
  "${CXX:-c++}" -O2 -DCODE_PLATFORM=1 -I"$dir" -Isrc/common/base tools/videotest/direct_lut_bench.cpp -o "$tmp/$v"
done
python3 - "$tmp" <<'PY'
import subprocess,statistics,sys
from pathlib import Path
p=Path(sys.argv[1]); samples={}; hashes={}
for i in range(7):
    for v in ('before','after') if i%2==0 else ('after','before'):
        for line in subprocess.check_output([str(p/v)],text=True).splitlines():
            scenario,t,h=line.split()
            assert hashes.setdefault(scenario,h)==h
            samples.setdefault((v,scenario),[]).append(float(t))
for s in sorted(hashes):
    a,b=[statistics.median(samples[v,s]) for v in ('before','after')]
    print(s,a,b,f'{(a-b)/a*100:+.2f}% less time')
PY
