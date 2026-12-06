# Super FX broad execution, bus and graphics optimization

Base: aabf42d9d153a059620d2859693d899ea50ca764.
The preceding real Star Fox capture (20261206-005326) recorded 20.97%
block coverage. For 2,640 matching frames, 75,158,139 instructions retired
identically; core capacity improved from 45.79 to 47.80 FPS, actual frame
rate from 32.61 to 33.90, and mean GSU time from 10.403 to 9.593 ms.
The other 79% is not one loop: generic dispatch, memory access, flow and
scheduling costs are interleaved.

## Changes

- Generalize prefix and NOP successor dispatch, including uncached ROM,
  cache-line fills, further prefixes and arbitrary supported opcodes.
  Old INC/LOOP/delay-slot fusions also use the same complete fetch path.
  Preserve pipeline operands, prefix state, watchdog, STOP, budget debt,
  and exact instruction retirement. Legacy Run(instructions) stays single
  instruction per call.
- Precompute 96 ROM bank mappings when SetMemory binds a power-of-two ROM.
  Never cache a stale PBR-based address; cache fills and data reads use
  the current bank, including LoROM and HiROM mirrors. Unsupported banks,
  alternate revisions, irregular images and tiny RAM retain their fallback.
  Direct uncached code fetch and adjacent uncached word operands avoid
  unnecessary decode and helper calls; operand fusion requires no pending
  memory events.
- Reuse fast pending-RAM completion for operand and memory access clocks.
  Load a regular aligned guest word with a native little-endian operation,
  preserving odd-address swap and size-one mirroring.
- Expand cached loop validation to all pipeline rotations, up to eight bytes.
  Revalidate every byte and cache line. Try one more phase after initial
  interpreter progress where the loop target is nearby, not on every opcode.
  Keep known exact kernels on a cheaper direct selector.
- Add a constant-address LOOP/STW kernel with exact clock cost and final
  write latch. Intermediate duplicate stores cannot be observed by a guest
  read or ROM event (both prohibited inside this kernel). Preserve RAM
  alias ordering, watchdog and logical RAM write counters.
- Optimize large sequential STW runs with native packed word stores only
  within a single physical mirror and 16-bit address range. Small runs
  and size-one RAM retain the original path. Final pending high byte remains.
- Batch the interior of an already-started sequential PLOT row when no
  event is pending, taking transparency/dither and coverage into account.
  Leave the actual full-row transition and every flush to the original
  pixel-cache logic. Avoid empty pixel-cache flush calls.
- Inline master-clock conversion at the synchronization boundary; avoid
  calls into the active interpreter on idle or exhausted budgets. Preserve
  clock select/remainder, STOP LDA/AND/BNE boundary, and all IRQ events.
- PPU: skip plane lookup for blank 2/4bpp cache-miss rows and combine
  OBJ plane lookup bytes with native 64-bit integer operations. Preserve
  opacity, priority and cache semantics. This is portable integer code,
  not newly added MMI/VU assembly. Existing MMI/VU paths are unchanged.
- No guest-clock changes, no game-title hack, no frameskip change, no
  GS/video/audio/save modifications. HDMA/raster paths are deliberately
  unchanged; they were not the dominant Star Fox bottleneck.

## Diagnostics

Keep diag1 for performance runs. `[snes-gsu-dispatch]` reports retired
fused successors (disjoint from block retirement), the subset whose next
fetch was slow, outside-cache byte fetches (including operands), and
16-byte line fills. `[snes-gsu-fetch-sample]` separates outside-cache
from refill slice entry and prints the four most common sampled outside
entry opcodes. Sampled top counts are lower bounds, not exact opcode totals.
Diag2 stage timing is inclusive: fused successors can be included in
their leading opcode's stage; the exact opcode histogram remains exact.

```sh
python3 tools/romlab/analyze_superfx_log.py emulog.txt
```

## Validation

Host differential tests compare canonical architectural state vs aabf42d
in diag0, diag1 and diag2. In addition to existing tests, there are 210,336
wide-loop cases (631,008 snapshots), 44,928 exact-kernel cases (134,784
snapshots), and 28,672 bank-mapping cases covering all bank numbers,
LoROM/HiROM boundaries, ROM sizes and chip revisions.

New full-core fixtures cover prefix-heavy ALU, RAM stores/loads and
immediate operands, cached and uncached, finite/infinite and IRQ/NMI
variants. 432 checkpoints match; the wide loop suite adds 720 checkpoints.
The light/deep count suite covers 1,232,292,839 identical retired instructions
and validates the disjoint block/fused counters and cache-miss samples.
GO batch differential, IRQ/NMI, mapped ROM/RAM, bus/DMA, CPU/HDMA raster,
PPU hotpath and near-miss polling tests also run.
The block-off option remains available (SNGSU_CACHED_BLOCKS=0 or
ROMLAB_GSU_BLOCKS=0).

## Benchmark interpretation

Benchmarks compare with the immediately preceding exact-kernel build,
not the original release. Five alternating A/B repetitions pinned to one
host core, 150 timed frames after 30 warmup frames, diag1. All frame traces
match between versions. Positive values mean less host core time; they
are not PS2/Android FPS gains. The PS2 cross compiler and commercial game
are not available here. The user must test the real scene using diag1.

### Measured host core time reduction

| Synthetic workload | CLSR=0 | CLSR=1 |
|---|---:|---:|
| Prefix ALU, uncached | 11.40% | 13.82% |
| Mixed RAM, uncached | 4.49% | 4.92% |
| Immediate operands, uncached | 11.95% | 19.02% |
| Prefix ALU, cached | 14.29% | 20.62% |
| Mixed RAM, cached | 5.72% | -0.03% |
| Immediate operands, cached | 12.20% | -3.89% |
| Two-word delay-slot loop | 27.22% | 40.36% |
| Three-word delay-slot loop | -2.01% | 0.55% |
| Four-byte ALU loop | 30.07% | 66.86% |
| Eight-byte ALU loop | 41.16% | 76.84% |
| Transparent PLOT loop | -1.63% | -7.57% |
| Colored PLOT loop | 5.00% | 7.78% |
| Sequential STW | -4.06% | 1.40% |
| Sequential STB | 9.61% | 26.56% |
| Prefixed STW | 4.28% | 2.59% |
| Prefixed STB | 14.12% | 34.62% |

All 2,160 dispatch and 3,600 wide-loop benchmark trace checkpoints
matched. Negative values are measured slowdowns; the transparent PLOT
difference at CLSR=1 is approximately 1.38 ms over 150 timed frames.
These workloads are not weighted by Star Fox's actual opcode mix.

Thanks to @yan00png for the working older Super FX restoration reference.
