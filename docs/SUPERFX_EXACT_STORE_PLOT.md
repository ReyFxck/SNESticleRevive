# Super FX exact store and PLOT kernels

Base: 0429e29 (Optimize SuperFX wide cached traces and timed RAM execution).
Based on the Star Fox diag1 capture emulog(20261206-001656).txt, the
printed top-six-per-window signatures include 44,812 samples of 31 D1 3C D1
and 8,698 of 3C 4C. These are lower bounds, not instruction counts.
The preceding implementation accelerated only 11.05% of all retired
instructions in the full capture (including boot).

## Implementation

- Specialize STW (R1); INC R1; LOOP; INC R1. Check all four cached pipeline
  rotations, including the store and delay-slot entry. Revalidate the bytes
  and both cache lines; accept the first store only when its source is R0
  and ALT1 is clear. For all other rotations the preceding INC/LOOP resets
  the prefix before the store. Without a pending ROM event, derive exact
  first/steady iteration clock costs and retain the final pending high byte.
  Each completed word keeps byte order, odd address swapping, RAM bank,
  mirror, address wrapping and the original buffered write order.
- Specialize LOOP/PLOT in both rotations. LOOP clears the prefix; a slot
  entered with ALT1 is rejected so RPIX cannot be treated as PLOT. Transparent
  pixels with neither pending bus event collapse arithmetically. Nontransparent
  pixels use the original Plot and pixel-cache/flush helpers; don't change
  their costs or memory ordering. If the slot-first PLOT flush exhausts the
  slice, retire just PLOT and preserve the resolved pipeline/PC.
- Pair LOOP with a cached PLOT delay slot in the ordinary decoder, including
  non-taken loops, only when there is budget to begin the second opcode.
- Never skip the last non-taken iteration, cache misses, unsupported prefixes,
  watchdog reporting boundary or necessary pending events. Retain the generic
  short/wide blocks and Step on near-misses. The kernel selector is bounded
  and operates on bytes, not a title or fixed game PC.
- New diag1/diag2 counters: `[snes-gsu-kernels]` includes exact-store and
  plot runs/retired. These are subsets of existing block/wide counters and
  are reset at the same diagnostic window boundary. The analyzer reports
  both percentages of total guest work. The diag2 opcode histogram counts
  each retired opcode; stage timers remain inclusive samples.
- No changes to guest clocks, scheduler, PPU, GS, CPU/HDMA, audio, save files,
  or PS2 video modes. No VU or JIT. Existing block-off build setting
  SNGSU_CACHED_BLOCKS=0 disables specialized blocks as well as older blocks;
  ordinary cached delay-slot pairs remain enabled.

## Host validation

- 44,928 new exact kernel cases (134,784 state snapshots per diagnostic mode)
  cover all rotations, both clocks, cache edges, prefixes, dirty pixel cache,
  pending events, tiny/irregular RAM, aliasing, register wrap and watchdog
  boundaries. All canonical state digests match base in diag0/1/2, as do
  the existing full opcode, memory, flags, event, pair and wide-loop fixtures.
- 720 full-core wide-loop checkpoints match, including the two PLOT fixtures
  and finite/infinite, IRQ/NMI variations.
- 997,322,328 guest instructions counted identically across diag1/diag2,
  including the exact kernel counters and deep opcode histogram.
- Native GO polling (1,536 checkpoints), timer IRQ/NMI (120), RAM/ROM
  mappings, bus DMA, CPU/HDMA raster (160), pipeline pairs (144), 128 beam
  polling phases and 6,720 near-miss signature checkpoints also pass.

## Host timing (diag0 and diag1)

Five alternating A/B repetitions pinned to one host CPU, 150 timed frames
after 30 warmup frames, against 0429e29. Full-core states match. Percentages
show less elapsed core time (not PS2 FPS).

| Fixture | diag0 CLSR=0 | diag0 CLSR=1 | diag1 CLSR=0 | diag1 CLSR=1 |
|---|---:|---:|---:|---:|
| STW/INC/LOOP/INC | 43.82% | 60.31% | 29.00% | 52.36% |
| LOOP/PLOT (color) | 39.31% | 50.18% | 37.79% | 50.58% |
| LOOP/PLOT (transparent) | 74.18% | 92.52% | 69.18% | 90.59% |
| ALU 4-byte control | -2.48% | 0.12% | 10.36% | -3.78% |

Real Star Fox performance needs a diag1 capture on the user's device, in
the same scene. The PS2 MIPS toolchain/console are not available here; the
host numbers must not be presented as console gains.

Thanks to @yan00png for the earlier working Super FX reference.
