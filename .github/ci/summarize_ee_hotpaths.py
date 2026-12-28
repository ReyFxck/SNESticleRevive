#!/usr/bin/env python3
"""Summarize static EE assembly; NOT a runtime profiler or cache-miss estimate."""
import argparse
import collections
import re
from pathlib import Path

FUNCTION = re.compile(r"^\s*[0-9a-f]+ <(.+)>:$")
INSTRUCTION = re.compile(r"^\s*[0-9a-f]+:\s+[0-9a-f]{8}\s+(\S+)\s*(.*)$")
TARGET = re.compile(r"::(?:RunActiveCycles|RunNativeBlock|FindNativeBlock|RunRegisterSpan|RunPositiveBudget|RunGoPollSpan|"
                    r"FetchPairSuccessor|AdvanceFetchEventsPending|PixFlush|PixMovePrimaryToSecondary|PipeWord|"
                    r"CodeReadSlow|RunExactStoreKernel|RunExactPlotKernel|Plot|Rpix|"
                    r"FetchLineBackgrounds|RenderLine8|SyncGSUTo)\(")
LOAD = re.compile(r"^(?:l(?:b|bu|h|hu|w|wu|wl|wr|d|dl|dr|q|wc1|qc2))$")
STORE = re.compile(r"^(?:s(?:b|h|w|wl|wr|d|dl|dr|q|wc1|qc2))$")
MMI = re.compile(r"^(?:p(?:add|sub|ceq|cgt|max|min|and|or|xor|nor|sll|srl|sra|ext|cpy|pac|mult|madd|div|mf|mt|abs|lzc)|qfsrv)")

def report(path):
    name = None
    counter = collections.Counter()
    frames = []
    def emit():
        if name and counter:
            print(f"{name}: {sum(counter.values())} static instructions / "
                  f"{sum(counter.values())*4} bytes; loads={sum(v for k,v in counter.items() if LOAD.fullmatch(k))}, "
                  f"stores={sum(v for k,v in counter.items() if STORE.fullmatch(k))}, "
                  f"nops={counter['nop']}, calls={counter['jal']+counter['jalr']+counter['bal']}, "
                  f"MMI={sum(v for k,v in counter.items() if MMI.match(k))}, "
                  f"ld/sd={counter['ld']}/{counter['sd']}, "
                  f"unaligned64={sum(counter[k] for k in ('ldl','ldr','sdl','sdr'))}, "
                  f"stack decrements={','.join(map(str,frames)) or '-'}")
    for line in path.read_text(errors="replace").splitlines():
        f = FUNCTION.match(line)
        if f:
            emit()
            name = f[1] if TARGET.search(f[1]) else None
            counter.clear()
            frames.clear()
            continue
        if name:
            m = INSTRUCTION.match(line)
            if m:
                op, operands = m.groups()
                counter[op] += 1
                stack = re.match(r"sp,sp,-(\d+)", operands)
                if op in ("addiu", "daddiu") and stack:
                    frames.append(int(stack[1]))
    emit()

if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("disassembly", nargs="+", type=Path)
    args = p.parse_args()
    print("Static machine instructions only; excludes runtime frequency and cache effects.")
    for file in args.disassembly:
        print(f"\n[{file.name}]")
        report(file)
