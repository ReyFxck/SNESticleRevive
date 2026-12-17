# Fixed/subscreen color reuse and timed GSU reads

Baseline: 1d4a846. PCSX2 2.8.2, strict VBlank, Diag1 for timing,
Diag2 only to examine Super FX opcode coverage. No ROM data or BIOS in
the repository.

A separate input route confirms Tales of Phantasia's name entry with
the SNES A button, then reaches a Mode 7 sequence. Baseline reports
2640–3360 show mean core capacity 46.9–51.1 FPS (presentation can lock
to 30 FPS), Mode 7 and GS fixed-color blending dominate. At frame
2640 the core used 6,017,824 EE Count ticks/frame; GS copy averaged
6,748 ticks per line, while the Mode 7 stage was 23% of core time.
The exact tree-shadow gameplay segment is not yet located.

EarthBound's Mode 3 intro has two active screens and real subscreen
math: at the full-brightness heavy frames GS copy averaged 7,312 ticks
per line, and the dim transition peaked at 14,766. Star Fox Diag2
reported 23,376,503 retired instructions over 960 frames; existing
exact loops covered 19.23%, and 4,415,939 outside-cache byte fetches.
The audio symptom is not treated as the cause of the Super FX slowdown.

## Changes

- Fixed-subscreen composition promotes a stable palette/effect to two
  complete 256-entry lookup rows after eight eligible lines. A changed
  source palette entry or effect revokes admission; index tags retain
  the existing exact fallback. Full-brightness partial masks can
  select between the normal and prepared palette without recomputing
  blend math or checking per-index epochs. Uniform groups preserve flat
  fills. No change to clipping, independent half math or alpha.
- Real subscreen math optionally reuses exact indexed pairs in a 512-slot
  4 KiB cache. Palette changes, backdrop repair, LUT rebuild, brightness,
  fixed color, subtract and carrier changes invalidate by generation.
  Generation wrap clears tags. High-miss workloads back off for 64
  lines; uniform flat groups and transparent zero-operand paths retain
  their existing fast paths. Diag1 reports lookups, misses and cooldown.
- GSU LMS/LM/LDW/LDB combine mapped RAM-only read latency and draining
  an existing write latch, retaining the byte/word/address semantics,
  odd-word swap, mirrors (including size one), exact pending state and
  diagnostic commits. Pending ROM events or unmapped RAM preserve the
  original two-stage path.

Validation before publication: portable PPU test (including 4,194,304
adaptive cache/dense LUT pixels with palette mutations, generation wrap,
independent masks and both native carriers), existing 4,161,536 partial
math pixels and 4,194,304 composed/direct pixels, full GSU differential
suite against the baseline in all three diagnostic modes; ROM Lab
self-test and 12,600 frame reference replays (three games plus Tales
name input). Portable tests do not establish native performance; rerun
the same PCSX2 routes with the CI ELF and compare intersecting reports.

Frame skipping, DSP-4, RF-AUDS2 and audio code are untouched.
