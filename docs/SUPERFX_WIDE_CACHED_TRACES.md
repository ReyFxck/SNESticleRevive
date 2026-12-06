# Super FX wide cached traces and timed RAM hotpaths

Base: a231e57 (Optimize SuperFX cached loops and expand GSU profiling).
The Star Fox diag1/diag2 logs recorded no executions of the old 2–3-byte
cached-loop backend. In the first comparable 720 frames, 9,999 of 11,103
sampled D1/3C entries had PC-R13 distance 2–8. This distance is **not**
automatically the loop length: R15 points to the next prefetch.

## Changes

* Preserve the previous short-loop route. At an anchored LOOP or immediately
  preceding INC R1, validate both cache lines if needed, the actual branch
  byte, delay slot and every byte between the target and anchor. A 16-entry
  host-only trace metadata cache stores positive and negative classifications.
  Every use revalidates live cache bits, pipeline and bounded raw bytes;
  no executable memory, game-name hacks or skipped guest clocks.
* For 2–8-byte pure INC/DEC/NOP traces, collapse complete taken iterations,
  including 16-bit wrapping, flags, prefix reset, real branch and opcode
  counts. Other bytes cannot be silently interpreted as operands.
* A second trace kernel covers single STW/STB forms (with optional WITH/ALT1)
  with INC/DEC/NOP and LOOP. Keep the timed pending RAM byte in local scalar
  variables. Retire every actual store in the correct order, including odd
  addresses, mirrors, pending writes and delay slots. Conservative cycle
  budget, no pending ROM event and a validated power-of-two RAM mapping.
  The final non-taken iteration, partial tails, invalid cache, PC-source
  prefixes and unsupported traces go through the reference decoder.
* Shared cached-successor retirement for prefix + store or MOVE/MOVES, and
  LOOP + NOP. Every successor must have budget to begin and its own cached
  fetch. The watchdog, flags, GO, callback order and counts are unchanged.
* Optimize RAM-only completion at fetch, word-store draining when ROM is
  not pending, prevalidated ROM mirrors, and lay out the reset-together
  prefix bytes for efficient aligned stores. The generic RAM/ROM path
  remains available for irregular images.
* Avoid dispatch when no GSU clock budget remains, and expose the low SFR
  directly at native GO poll tails (no read side effect at $3030).
  All execution paths share the existing GSU normal-slice and native GO
  polling scheduler. CPU/HDMA/GS/audio paths are unchanged except diagnostic
  reporting in the SNES core. Do not coarsen the synchronization or alter
  guest speed to manufacture FPS. No JIT or VU0 microcode in this change.

## Diagnostics

* `[snes-gsu-block]`: combined short and wide block coverage.
* `[snes-gsu-wide]`: wide runs/retired, subset using the timed-store kernel,
  unavailable trace samples, overflow count from the bounded signature table.
* `[snes-gsu-trace]`: up to six most frequent verified raw cache byte
  strings per window, target bank/address of the first occurrence. These
  are sampled raw bytes, not a disassembly or proof that every opcode is
  supported by the accelerating kernel. The table retains up to 64 unique
  byte strings; rare overflow is reported. Counts are lower bounds when
  combining only the printed top six from multiple windows.
* The existing diag2 histogram remains exact, including fused and accelerated
  opcodes. Stage timer samples are inclusive and helper stages overlap;
  bypassed per-opcode work is accounted for by the block stage. Direct
  RAM-only completions do not invoke the generic event helper.

Use diag1 for the next performance run (same scene and duration), diag2 only
for a shorter detailed trace. The optional analyzer now prints the verified
loop signatures, wide/store coverage and total active/idle/batch share:

```sh
python3 tools/romlab/analyze_superfx_log.py emulog.txt
```

Fallback build settings: PS2 `SNGSU_CACHED_BLOCKS=0`, or ROMLab
`ROMLAB_GSU_BLOCKS=0`. These disable both short and wide block kernels;
the exact shared prefix/store and memory optimizations remain enabled.

## Validation

* Full architectural state comparison vs a231e57: 88,032 new wide-loop cases
  and 165,888 pair/prefix cases (264,096 and 497,664 snapshots per diagnostic
  configuration), in addition to the existing fixtures.
* 100,000 GO poll span states per mode; 17,960 opcode fuzz cases.
* Full-core fixtures: IRQ/NMI, DMA, ROM/RAM aliases, beam polling, native
  GO polling, CPU/HDMA raster, ROMLab self-test, finite/infinite loop traces.
* 576 full-core checkpoints across eight wide-loop shapes, both clocks,
  finite/infinite cases with and without IRQ/NMI.
* 806,746,013 retired instructions agree exactly between diag1 and diag2,
  including block counts and deep opcode histogram totals.
* Block-off comparison and separate diagnostic builds.

Host measurements are not PS2 hardware measurements. The PS2 ELF build,
real Star Fox trace coverage and in-game gain require CI and device tests.

Thanks to @yan00png for the earlier Super FX reference contribution.

## Final host benchmarks

Median of five alternating A/B runs pinned to one host CPU, 150 measured
frames after warmup, vs a231e57. Positive percentages are **less time**
(not FPS increase). Full-core traces matched at all 2,880 checkpoints
in each benchmark run.

| Synthetic workload | diag0 CLSR=0 | diag0 CLSR=1 | diag1 CLSR=0 | diag1 CLSR=1 |
|---|---:|---:|---:|---:|
| LOOP + STW delay slot (2 bytes) | 17.43% | 31.64% | 18.76% | 35.51% |
| INC + LOOP + STW (3 bytes) | 18.48% | 28.00% | 16.40% | 32.24% |
| ALU (4 bytes) | 36.97% | 50.20% | 34.99% | 48.42% |
| ALU (8 bytes) | 15.17% | 22.88% | 10.99% | 20.85% |
| STW | 11.98% | 26.17% | 15.38% | 28.22% |
| STB | 18.90% | 21.96% | 17.37% | 26.09% |
| WITH + STW | 16.75% | 30.65% | 17.81% | 34.77% |
| WITH + ALT1 + STB | 9.40% | 14.20% | 14.23% | 16.22% |

Native GO polling workload (seven alternating runs) showed -0.30%/+1.97%
less time for diag0 (CLSR 0/1), and -2.63%/+0.15% for diag1. Thus this
workload is approximately unchanged, with a small diag1 slowdown at CLSR=0;
the new trace sampling adds work. Do not extrapolate these figures to a
commercial game.

All 56 near-miss polling signatures (6,720 checkpoints) also matched.
