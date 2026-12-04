# PS2 raw compositor hot-path follow-up (2026-12-04)

Baseline: 6191708 (production raw compositor). Top Gear 2, diag1,
emulog 04:09:33: 74 slow frames of 8160, 94 late presentation intervals,
zero missing/duplicate submissions. The worst race window (f=1680) had
35 slow frames, 4.483M EE Count ticks/frame, 44% PPU, 23% blend, 49%
inclusive HDMA (15% exclusive and 34% nested PPU sync). These percentages
describe overlapping timing categories, not a disjoint breakdown.

## Changes
* Brightness uses two independent packed multiply lanes instead of three
  separate component multiplies. Direct dim pixels use a lazy, source-color
  keyed cache (including brightness and carrier), so CGRAM mutations never
  expose an old color. Mixed direct/unaffected mask bits use the same path.
* Eight constant pixels can be broadcast/stored with EE MMI; a fully
  opaque fine-scrolled background row uses aligned qword loads and QFSRV
  to reuse the adjacent input qword. Portable fallbacks preserve exact
  output. These new assembly paths still require a PS2 cross-build and
  target verification; the host tests do not execute R5900 instructions.
* Canonically mapped, side-effect-free source scroll groups can bypass
  the queue only in HBlank, when the current row is already rendered and
  the queue is empty. All scroll and matrix-latch side effects still go
  through Write8, in order. Other configurations retain the old path.
  Both fixed-port pairs and distinct-register groups are covered.
* CGDATA low-byte fast path skips redundant address decode when canonical
  HBlank access and synchronization have already been established. High
  bytes/odd phase still use the original implementation. Deep counters
  are preserved.
* RFAuds2: target 4000 vs 3584 initially queued 48-kHz frames (8.67 ms
  additional nominal startup headroom); cap to actual server capacity.
  Gameplay polls outstanding RPCs rather than starting fresh idle stats
  queries before/after mixing; submitted PCM refreshes the cached stats.
  Menu/BGM retains active stats queries. The pinned IRX, DSP, PCM
  generation, clock, and resampler are unchanged. This cannot eliminate
  starvation caused by sustained missed frame time.
* Diagnostics: scroll-direct added to the end of snes-perf-split, preserving
  existing parser fields; ps2-audio-queue reports actual IOP capacity/min/max.

## Validation
Host video tests include 2048 new dim-cache lines with changes to source
colors, brightness and carrier. Hardware-accuracy/hot-path tests add 672
scroll guard/latch comparisons, retaining 6048 CGRAM comparisons and
32768 HDMA scanlines. Audio adapter tests include the new prebuffer and
no gratuitous idle query at frame completion. Mixer feedback hashes and
portable romlab compilation pass, as do diagnostic parser tests.
No actual ELF cross-build or real PS2 run was available. Compare the next
diag1 log on the same race, frameskip off. Do not infer visual correctness
from submission counts alone.
