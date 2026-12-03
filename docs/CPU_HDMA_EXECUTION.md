# CPU raster scheduling and HDMA data transfers

Incremental changes against the supplied SNESticle Revive 1.1.1 source
(including the previous CPU dispatch changes). No renderer, graphics cache,
audio, VU, cartridge mapper, native interpreter ABI or save-state layout changes.

## Correctness

- HDMA initialization and each active HDMA scanline cancel overlapping
  MDMA channel bits before touching their shared register state. This includes
  a counter-only scanline, not just a data transfer. An ended HDMA channel
  does not cancel MDMA. Unrelated channels remain available to resume.
- When the last MDMA channel is cancelled, release the CPU DMA signal
  without disturbing other pending signals and finish the ongoing DMA timing
  session after HDMA. Do not start a second timing session in the middle
  of an unrelated active MDMA.
- Clear an unfinished deep OAM DMA capture if its channel is cancelled;
  otherwise it could be mistaken for a completed transfer.
- Preserve the existing two-phase HDMA data/table order and existing
  timing model; this is not a new cycle-exact DMA scheduler.

References:
- https://snes.nesdev.org/wiki/VBlank_routine
- https://wiki.superfamicom.org/timing
- https://snes.nesdev.org/wiki/DMA_registers
- https://forums.nesdev.org/viewtopic.php?start=75&t=18658

## Hot paths

- Plain cartridge CPU scheduler: the software 256-pixel boundary
  (1024 master clocks) has no CPU-visible event. Join its slice to the
  following 72 clocks before real HBlank (1096). Keep the HBlank/HDMA
  1104 boundary, timer and light-gun splits, and all SA-1/dynamic IRQ
  slice boundaries. Remove one execution-slice entry per raster line
  on ordinary cartridges and its extra profiling pair in diagnostics.
- HDMA: select source bank, direct/indirect offset and transfer direction
  once for the generic pattern. Retain separate per-byte bus accesses,
  address wrapping, ordered side effects, WRAM conflict behavior, and
  cycle debits, including forbidden A-bus addresses.
- HDMA B-bus slow/CGDATA path: inline the same mapped write semantics
  as SNCPUWrite8 using the known 8 KiB page. The current write trap is
  still called when applicable, including the timed CGRAM/PPU
  synchronization barrier. No speculative writes or bypass of PPU latches.
- The transfer-pattern tables are immutable. Existing fixed scroll,
  matrix and CGRAM two-write paths are retained.

## Validation

- Host hardware-accuracy suite: PASS. 480 CGRAM and 200 scroll/matrix
  equivalence cases, 568 new mode/direction/wrap/forbidden bus and WRAM
  conflict cases, full-queue fallback plus synthetic mapped B-bus write,
  18 channel arbitration cases. Existing OAM, VRAM, SPC, ALU, DMA A-bus
  and OBC1 tests pass. Tests also pass with HDMA active-list disabled.
- The new arbitration oracle fails on the original source (remaining MDMA
  bit, signal, timing owner and clock count), then passes on this patch.
- Portable CPU build and built-in open-bus, bus-wrap, IRQ, interruptible
  MVN and 72 block-move boundary cases pass. No external opcode JSON
  corpus was present.
- ROM Lab normal and deep diagnostic builds: self-test PASS.
- ROM Lab A/B: 80 matching frame checkpoints across 10 synthetic ROMs
  with HIRQ compares near the old 1024 split, HBlank and HDMA boundaries,
  plus three HDMA channels (CGADD, CGDATA and scroll). Reproduce using
  `python3 tools/romlab/test_cpu_hdma_raster.py OLD_ROMLAB NEW_ROMLAB`.
  This comparison intentionally uses non-conflicting DMA, since the
  corrected conflict behavior must differ from the old source.

## Limits and measurements

No PS2DEV/R5900 toolchain or physical PS2 runtime was available locally.
The native CI and identical-input NetherSX2/physical PS2 tests remain
necessary. No FPS gains are claimed. HDMA timings in the diagnostic log
are inclusive and can contain PPU render and synchronization time; a
reduction of HDMA dispatch overhead does not eliminate that nested cost.

Compare the same Top Gear 2 racing scene on prior and new release/diag2
builds, same frameskip and video settings. Compare `[snes-frame]`,
`[snes-hot-cyc]`, `[snes-perf]`, `[ps2-cadence]` and
`[ps2-late-work]` for matching frame windows. Check HDMA scroll/palette
appearance and long DMA interactions on hardware. Do not infer real FPS
from EE Count alone.
