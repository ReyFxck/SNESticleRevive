# Super FX pipeline, branch dispatch and pixel bus hot paths

Baseline: SuperFX-Batched-Poll. The new user log (Star Fox USA v1.2,
2026-12-04, diag1) compares 11 windows with identical GO poll-op counts:
median core capacity 26.7 -> 32.4 fps, CPU ticks 4.34M -> 3.05M,
GSU estimated 4.57M -> 3.83M. Some later workloads were GSU-heavy
(62% reported). Keep the previous scheduling optimizations and
@yan00png's timing/bus reference intact.

## Changes
- Use one PC retirement increment for all opcodes. A branch/jump or
  explicit R15 write biases its internal target by -1, preserving the
  prefetched delay slot, including 16-bit wrap; no per-opcode PC
  modified flag round trip. Preserve the old field for layout.
- TO/FROM/WITH, ALT and branch opcodes go straight to PC retirement
  without an extra prefix reset decision. Branch conditions dispatch
  directly, without a second opcode switch. Fetching the displacement
  cannot change the ALU flags.
- STOP returns an explicit exit to the active-cycle loop, so the hot
  interpreter need not reload GO on every instruction. Initial GO,
  clock budget, STOP IRQ, and pending writes remain checked.
- 16-bit operands (IWT/LM/SM) share one valid-cache-line check if both
  subsequent fetches are in the same line. Preserve the low prefetch,
  exact clocks, hit count, next instruction and pending bus events;
  use the prior byte-by-byte pipeline at line edges or misses.
- Timed byte/word loads drain the write buffer once. Word loads charge
  both bus latencies together; aligned and odd-swapped values and
  arbitrary RAM-size mirroring remain identical.
- RPIX drains both pixel caches and the final pending byte before
  starting the timed reads. Combine read latency and check normal
  power-of-two RAM mapping once per pixel.
- Partial pixel rows preserve every read-modify-write and its timing
  while committing intermediate planes without temporary buffer
  bookkeeping. Full rows with normal RAM and no pending ROM read
  use a single timing debit and mirrored byte stores. Final plane
  remains buffered as before. Other cases keep the timed fallback.
- Direct SFR-low read for the common $3030 address. All other MMIO
  and aliases unchanged. No other subsystem or video mode modified.

## Host validation
- 744,448 matching internal snapshots: 294,912 opcode, 49,152
  memory and 28,160 operand-edge snapshots per normal/deep variant.
  The edge fixture covers 14,080 combinations of clock, ALT mode,
  destination register, cache line validity, PC wrap, RAM and ROM
  execution, and pending events in each build.
- 200,000 randomized batch-vs-original instruction-boundary states.
- 98,304 plane cases; 17,960 GSU fuzz cases, no failures.
- Normal/light/deep ROM Lab native GO polling: 4,608 matching frames.
  Periodic timer IRQ/NMI: 360 matching frames. Long GSU jobs:
  96 matching checkpoints.
- Plain CPU/HDMA 160 matching frames, 128 beam polling phases,
  Super FX bus ownership fixtures and ROM Lab self-test passed.
- Benchmarks (host, 7 runs per configuration, interleaved order,
  same final register/RAM digest and GO status). Reduction in
  processing time relative to the prior patch:
  
  | Workload | Normal CLSR0 | Normal CLSR1 | Deep CLSR0 | Deep CLSR1 |
  | --- | ---: | ---: | ---: | ---: |
  | Mixed arithmetic | -0.16% | +4.04% | -1.13% | +2.08% |
  | 16-bit immediate/memory | +9.06% | +14.64% | +5.87% | +7.74% |
  | Pixel operations | +11.91% | +8.17% | +17.25% | +19.02% |

  Positive means reduced cost. Small mixed-workload variations
  are within typical timing noise; no claim of PS2 FPS gain.
  Host compiler only; real R5900 CI and Star Fox testing pending.
  No VU/MMI assembly added without target compiler/equivalence tests.

## Reproduce
    bash tools/superfxtest/compare_hotpath.sh PREVIOUS_CORE_DIRECTORY
    bash tools/superfxtest/bench_hotpath.sh PREVIOUS_CORE_DIRECTORY
    bash tools/superfxtest/test_go_batch.sh
    python3 tools/romlab/test_superfx_native_poll.py OLD_ROMLAB NEW_ROMLAB

Use diag1 for the next gameplay measurement; retain same ROM,
frameskip/audio settings, and emulator configuration. Compare
capacity, absolute GSU ticks/frame and native GO polling counts.
