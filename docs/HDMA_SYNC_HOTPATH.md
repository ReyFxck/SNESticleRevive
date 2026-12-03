# HDMA raster queue hot paths

## Measured workload

The 6,900-frame Top Gear 2 diag2 capture after CPU_HDMA_TIMING shows that
56.8% of inclusive HDMA time and 25.8% of CPU time overlap SyncPPU. At
frame 6900, the 30-frame window has 25,675 sync calls and 6,720 rendered
lines. The same window contains 44,312 HDMA CGRAM data bytes and 44,312
other HDMA bytes, with CGADD the dominant control write. The measured
GS blender EE-side sync/copy/kick costs over the full capture average
22,073/102,641/1,061 Count ticks per frame. These are **not** GS silicon
occupancy or the Android emulator's GS thread/GPU usage.

## Changes

- For HBlank HDMA CGADD writes with the canonical S-CPU PPU mapping,
  apply the address and reset the byte phase directly only if the line
  has been rendered (or VBlank is active) and the write queue is empty.
  Otherwise use the existing queue. No write can pass an older queued
  write or an unfinished scanline. Deep diagnostics retain the original
  register write trace.
- Mapped two/four-byte scroll/matrix/window groups use all-or-nothing
  queue admission, retaining separate entries, in original port order.
  The source range must be inside one CPU page and entirely allowed on
  the A bus. Trapped, forbidden, wrap, and full queue cases preserve
  the byte path. Timed memory ports are excluded. Final open bus,
  offsets and aggregate master clocks are unchanged.
- Add optional fields to [snes-perf-split]: cgadd-fast, group-bytes,
  queue-only-syncs and queue-only-avg (average Count ticks per frame).
  The existing split timing remains inclusive except where documented.
  The analyzer now reports the existing [snes-gs] EE-side counters as
  weighted ticks per frame, not a percentage of physical GPU utilization.

## Validation

Host tests: 24 CGADD guard cases, 160 multi-palette sequences, 270 mapped
group/queue-capacity/page-wrap cases per HDMA active-list configuration;
the prior hardware tests and queue wrap/overflow tests also pass.
The generated raster ROM now also tests six channels, with two mixed
CGADD/CGDATA groups and multi-register scroll. All 160 frame checkpoints
match the preceding portable core at ten IRQ clock positions.

A 120-frame synthetic six-channel diag2 run reduced steady-state SyncPPU
calls from 20,190 to 13,470 per 30 frames (same 6,720 rendered lines);
53,564 CGADD writes applied directly and 107,124 bytes grouped over four
windows. CGRAM fast bytes increased from 80,346/160,692 to
107,128/160,692. The counts are deterministic, but host timing is not a
native PS2 benchmark. Repeat the same race and settings with the built ELF.

No renderer, framebuffer/GS drawing path, audio, CPU interpreter or
save-state layout change is included in this update.

Reference: https://snes.nesdev.org/wiki/PPU_registers#CGADD_-_CGRAM_word_address_($2121_write)
