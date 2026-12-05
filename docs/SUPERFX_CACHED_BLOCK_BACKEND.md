# Super FX cached-loop execution and profiling

This patch builds on the previous poll scheduler refinement. It does not change
the PS2 video/audio backends, HDMA, CPU memory maps or guest clock rate.

## Execution

The scheduler recognizes two short, entirely cached taken-loop shapes at active
slice entry: LOOP + NOP/INC, and INC + LOOP + NOP/INC. The initial opcode
must be LOOP or INC R1 (the observed slice-entry candidates). The branch target
must be the first byte and all the fetched bytes must stay on a valid cache line.
Each complete taken iteration is accounted for arithmetically, including flags,
prefix, R12 modulo 16 bits, cache hits, cycle budget and diagnostic retirement.
If the fast path cannot prove these conditions, including pending ROM/RAM events,
it returns to the ordinary interpreter. The last non-taken iteration and partial
iterations remain in the original decoder. No persistent decoded cache or
executable memory is used. This is portable integer C++ with constant-divisor
arithmetic intended for efficient EE code generation, not a native JIT.

Build with `SNGSU_CACHED_BLOCKS=0` to disable it on PS2, or
`ROMLAB_GSU_BLOCKS=0` with tools/romlab/build.sh. The default is enabled.
No VU0 changes: it is not a substitute for the instruction decoder and its
potential for pixel packing should be measured before modifying it.

## Diagnostics

- diag1/diag2: `[snes-gsu-work]` exact guest retired instructions per window.
- `[snes-gsu-block]`: enabled flag, runs, guest instructions covered by blocks,
  sampled PC minus R13 distances (1, 2–8, 9–32, other).
- `[snes-gsu-slice-cost]`: ~1 in 32 active slice entries; counts, timer
  ticks and guest instructions in each entry class (cache hit/no pending,
  RAM pending, ROM pending, miss; miss has priority over ROM, then RAM).
  These classify the entry, not every operation inside the slice.
- diag2: `[snes-gsu-stage]` calls, samples and timer deltas for ALU, flow,
  RAM/ROM opcode forms, pixel, other, slow code fetch, pending events, pixel
  flush, word write and block execution. Approximately 1 in 128 calls
  sampled per stage. Opcode-form timing includes fused pairs, where present.
  Helper timings overlap the outer opcode timing; they must not be summed.
  Immediate/alternate forms may be counted in the RAM-form group.
- diag2: `[snes-gsu-opcode-total]` and four `[snes-gsu-opcode-top]` rows:
  exact histogram total and 16 most retired opcode byte values (not sample
  counts), including opcodes handled by pairs and blocks.

Compare with the existing GSU total, batch, sync, RAM/ROM, PPU and frame
logs. Use diag1 for normal throughput tests, and diag2 for a short 15–25
second capture of the same slow gameplay section. Diag2 instruments individual
steps and intentionally costs more; do not compare its FPS to diag1.
Do not confuse PS2/ARMSX2 presentation FPS with SNES emulation speed.

Optional summary:
```sh
python3 tools/romlab/analyze_superfx_log.py emulog.txt
```

## Sources

- https://www.sneslab.net/wiki/LOOP_(Super_FX) — R12 decrement, target,
  flags and prefetched delay slot.
- https://israpps.github.io/ps2tek/PS2/EE/ — EE architecture.
- https://www.ps2dev.com/files/vu-instruction-manual.pdf — VU architecture.

Thanks to @yan00png for the earlier contributed Super FX source reference.

## Host validation

All three diagnostic configurations: 42,000 loop edge cases (126,000 state
snapshots per configuration), 100,000 GO poll span states, 17,960 fuzz cases.
Full-core fixtures compare timer IRQ/NMI, native polling, all 56 near-miss
poll signatures, shared RAM/ROM aliases, DMA, raster CPU/HDMA and beam polling.
214,389,307 exact retired instructions agree between diag1 and diag2, with
the opcode histogram also checked. Block-off A/B fixtures match frame states.
The log analyzer was exercised on a real ROMLab diag2 report.

Median of five alternating host runs, 150 measured frames (after warmup):

| Build | Workload | CLSR=0 | CLSR=1 |
|---|---|---:|---:|
| diag0 | cached INC/LOOP | -19.58% time | -28.89% time |
| diag0 | INC/STW/LOOP | +0.91% time | -0.51% time |
| diag1 | cached INC/LOOP | -12.92% time | -26.31% time |
| diag1 | INC/STW/LOOP | +2.34% time | -0.11% time |

Seven alternating native polling runs: diag0 -0.72%/+0.91% time
(CLSR 0/1), diag1 +1.99%/+0.81%. Small differences may be measurement noise
or new diagnostic overhead. These are synthetic host measurements, not
predictions of Star Fox FPS or a PS2 hardware validation.
