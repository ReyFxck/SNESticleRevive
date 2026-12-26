# Super FX exact-kernel integration (2026-12-25)

Based on main `f6ae361671222d25c753768715476db48287f6d0`.
Thanks to Yan (yan00png) for the supplied optimized source and investigation.
Its older base was `a22948152024fa1791fd231b3db8e8c133030b04` (22 commits
behind main). Only GSU/S-CPU scheduling and regression/build integration
are imported, not the older SA-1, audio, UI, PPU or CI/cache implementation.

## Exact paths and independent corrections

- Live-cache island (two forms), LDW/STW, fill-edge, two-colour PLOT
  and constant-colour PLOT span kernels are enabled by default.
- Preserve the drained LDW/STW write latch even at the slower clock.
- Preserve the actual final PLOT latency when a two-colour raster loop
  exits mid-iteration. Reserve a conservative complete-iteration bus
  bound before touching pixels in the span path; if it cannot fit, use
  the interpreter. Advance elapsed fetch accounting even without an
  active event.
- JIT FULL terminal ROMB/RPIX: reserve bus-latency headroom before
  executing a native leaf. The previous reproducer admitted base cost
  24 + 12 RPIX clocks into a 32-clock budget. The guard declines the
  leaf and leaves the actual instruction to the scalar executor.
- FULL remains opt-in, JIT remains disabled by default. Approximate
  JIT scheduling is explicitly rejected; no game-specific HLE imported.
- Batch the verified 16-bit BIT GO wait (with/without preceding TAY)
  only with masked GSU IRQ. End on a complete BIT, no tail overshoot.
- Run ordinary CPU instructions in up to 1024-clock quanta only with
  GSU IRQ masked and no pending GSU IRQ. Shared traps still synchronize
  at their guest clock. Both GSU register-write paths abort the CPU
  quantum on CFGR unmask; synchronize at each quantum end. No lazy
  debt across line ends. The unmasked path retains one-opcode sync.

## A/B knobs

`SNGSU_ISLAND_KERNEL`, `SNGSU_LDW_KERNEL`, `SNGSU_DOOM_PLOT_KERNEL`,
`SNGSU_FILL_EDGE_KERNEL`, `SNGSU_PLOT_SPAN_KERNEL`, `SNGSU_BIT_POLL`
can each be set to 0. `SNGSU_IRQ_MASKED_QUANTUM=1` restores the
one-opcode CPU scheduler. `SNGSU_JIT_FULL=1` is experimental and
requires `SNGSU_JIT=1`. Do not use approximate timing or frameskip.
ROM Lab accepts `ROMLAB_GSU_BIT_POLL` and
`ROMLAB_GSU_IRQ_MASKED_QUANTUM`.

## Local host validation

- Newly added targeted fixture: 4,608 cases, 9,216 snapshots, all
  five kernel flags individually enabled/disabled as one A/B set.
  Initial audit detected 890 divergent cases (LDW, Doom PLOT, PLOT span).
  After correction, OFF/ON digest `aedc895c8da1df89` matches.
  Six loop signatures hit (island variants 1250/604, LDW 996,
  fill-edge 356, Doom 1003, PLOT span 369 admissions).
- Native-code host model: 30 combinations (15 layouts x 2 force modes),
  including the FULL layout with PLOT-mid and the randomized
  65,536-case test where the original failed.
- Go poll span fixture: 600,000 comparisons across log levels;
  release/Diag1/Diag2 canonical GSU state parity.
- 3,072 matching full-emulator synthetic frame checkpoints for
  BIT polling, including 1,024 CFGR mask-to-unmask transition
  checkpoints with S-CPU IRQ enabled (plus 536,621 batched ops).
- 1,536 matching native LDA/AND/BNE GO polling frame checkpoints;
  Super FX cartridge SRAM/ROM and DMA checks pass.
- Integrated ROM Lab self-test and GSU fuzz (17,960 cases, 0 failures).

These are host-model/state tests, **not real PS2 frame times**. The
headless PCSX2 lab and EE toolchain were not available locally; validate
the packed PS2 variants via CI and compare real hardware scenes
before making performance claims or enabling experimental FULL.
