# Super FX — EE working-set and PPU refactor

Base: `4c0f96822cfcf65f5ec6b4777df68bec41a3eaf0`.

## What changes in the normal build

- Share the GSU pending-bus-event and fused-successor slow machinery instead of
  expanding it repeatedly inside each opcode handler. Keep the normal fast gate
  and cycle-debit checks in place. Lazy source-register reads preserve the
  prefetch-time value of R15 and avoid reading Rs for unrelated instructions.
- Reuse the already calculated positive cycle budget at the master-clock
  synchronization boundary. Preserve negative debt and half-clock remainder.
- Align both 8-byte pixel rows, avoiding the original source-level unaligned
  load; streamline tile and row addressing for 2/4/8bpp and OBJ layout.
- Separate PPU background fetch/decode from composition (same cache references,
  windows, BG/OBJ order, color math, hires and Mode 7). No video-mode, scaling,
  interlace, frameskip or audio-policy changes.
- Inline the 31/32 unsampled diagnostic gate; retain the full sampled report.
- Produce a concise native EE assembly summary (`ee-hotpaths.txt`) as part
  of the existing architecture-report CI artifact. The counters are static
  instruction counts, NOT measured runtime cycles/cache misses.
- Preserve the GSU timing/bus reference contribution by @yan00png.

## Experimental register spans

`SNGSU_REGISTER_SPAN=0` is the **default**, including the CI variants.
`SNGSU_REGISTER_SPAN=1` enables a register-only predecoded path in diag0/1.
It forms no executable memory, does not bypass bus events/cache refills,
does not change clock budgets, and leaves special R14/R15 writes and all
unsupported instructions to the original decoder. Diag2 always uses the
regular decoder. The new `[snes-gsu-register-span]` window reports actual
coverage and is understood by the log analyzer.

The candidate matched the supplied Star Fox replay, but its initial host
benchmark was around 4% slower, so it is not enabled by default. Do not
mistake this path for a native JIT or a completed VU/MMI implementation.

Host A/B build switch: `ROMLAB_GSU_REGISTER_SPAN=1`.
Differential testing: `SNGSU_REGISTER_SPAN=1 bash tools/superfxtest/compare_hotpath.sh PREVIOUS_CORE_DIR`.

## Validation performed

Host native compiler, not the PS2 compiler:

- Original vs current GSU differential fixture: diag0, diag1, diag2 passed
  both with the normal and optional register-span setting.
- 32,768 opcode/prefix/clock/revision cases (294,912 snapshots),
  32,768 no-event entry cases (131,072 snapshots), 16,384 pixel/word cases
  (49,152 snapshots), all 32,768 tile origins, plus additional fixture cases.
- 100,000 exact full/partial GO poll states per diagnostic profile.
- Core GSU oracle: 17,960 fuzz cases, zero failures; bitplane conversion:
  98,304 coverage/bpp cases.
- 432 matching dispatch checkpoints; 720 matching wide-loop checkpoints.
- 1,232,292,839 retired GSU instructions counted exactly in diag1/diag2.
- PPU hotpath, HDMA active-list and scan oracle, VRAM stamp invalidation,
  OAM, Mode 7 mosaic, APU memory and timer, CPU ALU/DMA mapping tests passed.
- User-supplied Star Fox US v1.2: 7,500 boot/campaign checkpoints,
  1,200 Corneria neutral, 1,200 Corneria with input, all identical except
  runtime performance measurement. No ROM or state is distributed.
- Host replay median (seven alternating runs, one CPU affinity):
  neutral 1842.88 -> 1896.74 host-core fps (+2.92%);
  movement 1847.79 -> 1815.77 (-1.73%). These are not PS2 game FPS.

Host object symbol sizes (diag1, x86-64, O2; not EE instruction counts):

| Function | Base bytes | Current bytes |
| --- | ---: | ---: |
| RunActiveCycles main clone | 13193 | 10521 |
| PixFlush | 2513 | 1812 |
| RenderLine8 | 22275 | 4900 |
| FetchLineBackgrounds (separated) | — | 17419 |

The PPU total is about the same. The split targets instruction locality,
not a 78% reduction in total PPU work. Native EE baseline from the prior
CI: RunActiveCycles 13008 bytes, PixFlush 2224 bytes,
RenderLine8 19912 bytes, 1376-byte stack decrement.
No native EE toolchain or hardware was present for this patch; verify
the new assembly artifacts and diag1 on ARMSX2/physical PS2.

## Next native check

Use the **diag1**, regular settings, same Star Fox ROM and the same
route/inputs, with frameskip off. Record standing and moving, each at
least 15–30 seconds, and send the new emulog and Native-EE-diag1 report
(especially ee-hotpaths.txt). Compare core/GSU/PPU host ticks per frame,
GSU ticks per retired instruction, deadlines and direction-conditioned
windows, not just displayed FPS. Do not mix diag1 and diag2 measurements.

There is no hardware-validated native speedup claim yet. A full JIT and
a VU/MMI replacement require separate native validation; enabling them
without evidence could damage cycle/bus correctness or make things slower.
