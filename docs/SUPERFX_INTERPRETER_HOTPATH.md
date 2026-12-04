# Super FX interpreter hot paths

Baseline: the Star Fox boot fix in SUPERFX_BEAM_POLL_REFRESH.md, including
the DRAM refresh timing reference contributed by @yan00png. Keep that
fix intact; the user confirmed the intro and title screen now render.

The supplied Star Fox deep log at frame 2280 measured GSU 46%, S-CPU
45%, PPU 8%, MDMA 3% and mix 2%, with 3,443,738 cache hits vs 7,870
cache misses (99.77% hits among accesses within the cache window).
There were 3,375,103 GSU instructions during this window.

Changes:
- Dispatch all 256 GSU opcode bytes with a dense switch, preserving every
  handler and its exact ALT/WITH/pipeline/branch semantics.
- Return immediately from valid code cache lines. Keep the original
  fill, physical mirror handling, uncached reads, costs and counters.
- Keep clock accounting on the fast path and only process the ROM/RAM
  latency events when one is pending. A word read drains queued writes
  once rather than twice (neither byte read advances clocks).
- Use the existing S-CPU signal-free fast path during GSU execution,
  retaining synchronization after each 65816 instruction and all
  IRQ/DMA/reschedule checks. No larger scheduler slices or poll skipping.

Host validation:
- GSU regression suite: 17,960 fuzz cases, zero failures; 98,304
  bitplane cases.
- Differential fixture: 32,768 opcode / prefix / clock / revision /
  random state cases; 294,912 complete state + SRAM snapshots matched
  in each of normal and deep builds (589,824 total).
- Both ROM Lab builds: MC1/GSU2 bus tests and 128 beam-poll phases pass.
- Long cached jobs with simultaneous 65816 GO polling: 64 matching
  frame checkpoints total across ordinary and deep configurations.
- CPU/HDMA regression for non-SuperFX carts: 160 identical frame
  checkpoints. ROM Lab self-test passes.

Synthetic host microbenchmark, median of 5 sequential trials.
The workload loops on ALU, prefixes, PLOT, RAM accesses and branches
for 128 million master clocks. Both GO and output digests matched.

| Build | CLSR | Before (s) | After (s) | Speedup |
|---|---|---:|---:|---:|
| Normal | 0 | 0.1211 | 0.0708 | 1.71x |
| Normal | 1 | 0.3524 | 0.1994 | 1.77x |
| Deep | 0 | 0.1201 | 0.0754 | 1.59x |
| Deep | 1 | 0.3554 | 0.2197 | 1.62x |

These are host-side GSU-only speeds, not PS2 FPS. PS2 cross-compiler and
commercial-ROM gameplay were not available in this environment; the EE
instruction cache, CPU/GSU interaction, renderer and audio will affect
real-world improvements. Test the target with diagnostics level 1
for profiling and normal/release for gameplay speed.

Reproduce:
- bash tools/superfxtest/build.sh && tools/superfxtest/gsu_test
- bash tools/superfxtest/compare_hotpath.sh PREVIOUS_CORE_DIRECTORY
- python3 tools/romlab/test_superfx_hotpath.py OLD_ROMLAB NEW_ROMLAB
- python3 tools/romlab/test_superfx_bus.py tools/romlab/romlab
- python3 tools/romlab/test_superfx_refresh.py tools/romlab/romlab
- tools/romlab/romlab self-test

No modification to guest clock rates, instruction cycle costs, IRQ
semantics, DRAM refresh, audio backend, PPU, HDMA or save format.
