# PS2 runtime hot paths and diagnostics

## Why this change
A Top Gear 2 diagnostic recording showed a large GS/GPU utilization spike
when entering the race. Nearby 30-frame windows reported 6,720 forced-blank
scanlines and no active HDMA. The old GS blend Clear() still executed a full
scanline colour-math pipeline. A black picture is not inherently a cheap
picture when generated through that path.

These are observations and hypotheses, not a measured speedup on a retail PS2.
ARMSX2 GS/GPU utilization is emulator-side data and is not a direct hardware
GS counter.

## GS
- Group contiguous forced-blank rows into one untextured, unblended black
  sprite on the 512x256 PSMCT16 carrier. Noncontiguous lines split runs.
  Flush before direct, colour-math and hires output and before End().
  Keep packet lifetime protected by GIF DMA synchronization.
- Program the carrier scissor independently from the physical screen scissor.
  Restore the screen scissor along with FRAME and XYOFFSET for subsequent
  presentation and UI, including the gsKit queue.
- Keep the previous video-field test: normal presentation as default,
  optional exact 480i and 480i FRAME test modes. These are experimental
  comparisons, not a verified fix for old missing scanlines in 480i.
- Log the number of black rows and spans. A completely blank 224-line frame
  should produce one span rather than 224 full blend submissions.

## CPU and HDMA
- Retain the earlier interrupt, cycle, bus and HDMA queue fixes. Direct
  untimed CPU word/long accesses resolve a mapped page once, preserving last
  open-bus byte; page boundaries, wraps and traps use byte accesses.
- Decode CPU APU/PPU reads before disjoint cartridge I/O ranges; no change
  to SPC/PPU synchronization or live beam behavior.
- Resolve mapped A-bus CGRAM HDMA mode 2/6 source pairs once, only with the
  canonical B-bus trap, mapping, page and A-bus guards. Preserve each
  transfer's order, bus value and master-clock debit.
- These changes are not a claim that the R5900 assembly interpreter has
  been benchmarked faster or that scanline timing is completely accurate.

## Diagnostics and audio
- PS2 summary period: 120 frames, host ROM Lab: 30. Automatic deep capture
  every 180 frames, event cooldown 120 frames. Manual capture remains
  available. This mitigates synchronous SIO reporting interference.
- Exact GS sync/copy/kick totals are reported, so the offline analyzer no
  longer estimates sync totals by multiplying mean wait by row count.
- RF-AUDSRV IOP ring limit 4096 frames (85 ms), start prebuffer 3584 frames
  rather than 2560. This adds about 21 ms of reserve at 48 kHz without
  changing emulated DSP timing. It cannot repair sustained slowdown.
- OBJ event logs include previous candidate count; do not change object
  selection based on an isolated count drop during a scene transition.

## Verification and follow-up
Portable CPU built-in regressions, PPU accuracy/hotpath, audio adapter,
DSP feedback, SPC/BRR and synthetic ROM Lab checks were run locally. Native
PS2 ELF build and visual/audio verification require CI and hardware.
Compare normal mode first; use exact/FRAME modes separately. Test Top Gear
2 start, MMX menu text, SMW Star Road, Chrono Trigger load/save, Spawn audio.
For comparisons normalize log totals per emulated frame, and distinguish
late cadence, core slow frames, and audio underruns. Do not interpret one
GS utilization sample as a physical GS performance measurement.
