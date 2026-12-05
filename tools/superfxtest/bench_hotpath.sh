#!/usr/bin/env bash
# Strict before/after host benchmarks with interleaved order and state hashes.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
BEFORE=$(CDPATH= cd -- "${1:?usage: bench_hotpath.sh PREVIOUS_CORE_DIRECTORY}" && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for diag in 0 1 2; do
    log=0; deep=0
    if [[ $diag != 0 ]]; then log=1; fi
    if [[ $diag == 2 ]]; then deep=1; fi
    for variant in before after; do
        SRC=$ROOT/src/snes/core
        [[ $variant != before ]] || SRC=$BEFORE
        "${CXX:-g++}" -O2 -std=gnu++17 -fwrapv -fno-strict-aliasing -fsigned-char \
            -DSNDBG_LOG="$log" -DSNDBG_DEEP="$deep" \
            -I"$SRC" -I"$ROOT/src/snes/core" -I"$ROOT/src/common/base" \
            "$ROOT/tools/superfxtest/hotpath_diff.cpp" "$SRC/sngsu.cpp" \
            -o "$TMP/$variant-$diag"
    done
done
python3 - "$TMP" <<'PY'
import subprocess,re,statistics,sys
from pathlib import Path
root=Path(sys.argv[1])
for diag in (0,1,2):
    results={}
    for i in range(7):
        for variant in ('before','after') if i%2==0 else ('after','before'):
            out=subprocess.check_output([str(root/f'{variant}-{diag}'),'bench'],text=True)
            rows=re.findall(r'benchmark (\w+) CLSR=(\d+): ([\d.]+) s, GO=(\d+), digest=(\w+)',out)
            assert len(rows)==14, out
            for name,clock,sec,go,h in rows:
                assert go=='1',(name,clock,out)
                key=name,clock
                z=results.setdefault(key,{'before':[],'after':[],'hash':h})
                assert h==z['hash'],(key,h,z['hash'])
                z[variant].append(float(sec))
    for key,z in results.items():
        a,b=statistics.median(z['before']),statistics.median(z['after'])
        print(f'diag={diag} {key[0]} CLSR={key[1]}: {a:.4f} -> {b:.4f} sec ({(a-b)/a*100:+.2f}% less time)',flush=True)
PY
