#!/usr/bin/env bash
# Pass a directory containing the previous snppudirectprobe.h.
set -euo pipefail
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
BEFORE=$(CDPATH= cd -- "${1:?usage: bench_window_probe.sh PREVIOUS_HEADER_DIR}" && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for v in before after; do
  dir=$ROOT/src/snes/ppu
  [[ "$v" != before ]] || dir=$BEFORE
  "${CXX:-c++}" -O2 -DCODE_PLATFORM=1 -DCODE_DEBUG=0 -I "$dir" -I "$ROOT/src/common/base" \
    "$ROOT/tools/videotest/window_probe_bench.cpp" -o "$TMP/$v"
done
python3 - "$TMP" <<'PY'
import statistics as s,subprocess,sys
r={}
for n in range(7):
    for v in ('before','after') if n%2==0 else ('after','before'):
        for row in subprocess.check_output([sys.argv[1]+'/'+v],text=True).splitlines():
            k,t,d=row.split()
            a=r.setdefault(k,{'before':[],'after':[],'digest':d})
            assert d==a['digest'], (k,d,a['digest'])
            a[v].append(float(t))
for k,a in r.items():
    b,c=map(s.median,[a['before'],a['after']])
    print(k,b,c,100*(b-c)/b)
PY
