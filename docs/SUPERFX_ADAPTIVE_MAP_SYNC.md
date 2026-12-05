# Super FX: adaptive map admission and sync visibility

Incremental update on top of SuperFX-Blend-Map-Hotpaths. The Super FX
restoration continues to credit @yan00png for the working older Star Fox
reference supplied by the project owner.

## Changes

- Mode 2 OPT map reuse now observes 1024 actual map requests per BG. Only
  an entirely zero-hit window enables a bypass (256, 512, up to 1024 requests).
  A productive window resets backoff. Bypassed requests fetch into normal
  scratch; cached descriptors remain guarded by exact keys and VRAM epochs.
  Epoch wrap clears all map entries and policy. Pixel-line cache is unchanged.
- For 8x8 dual-stream OPT, resolve both default-Y tilemap row pointers once
  per scanline. Horizontally offset cells without a vertical override use
  those pointers. Cells with vertical override keep the general fetch path.
  No changes to scroll wrapping, tile selection, palette or flip bits.
- Cold transparent 2/4bpp CHR rows skip plane lookup, opacity lookup and
  horizontal flip. Physical cache still marks the row valid with a zero
  mask but does not write the unused pixel payload. A later nontransparent
  row writes its payload normally. OBJ shares the same 4bpp cache contract.
- Diagnostic builds retain the existing timers and add aggregate
  [snes-gsu-sync] active/idle/batch call counts and host ticks, classified
  at entry. The three tick totals use the same timer intervals as GSU time,
  no extra per-instruction timer. [snes-opt-map] adds bypass count.
- No interpreter, GSU clock, HDMA timing, GS field/presentation, mixer,
  savestate layout or VU assembly changes.

## Verification (host)

- ROM Lab self-test and synthetic Super FX ownership/STOP/SRAM/VRAM DMA
  pass in diagnostic levels 0, 1, 2.
- 270,336 offset tile descriptors match an independent scalar pixel-coordinate
  formula over map layouts, both BG enable bits, H-only and mixed H/V offsets.
- 86,016 warm/cold/disabled raster lines match exactly. Map policy exercises
  bounded retry and warm recovery; 9,200 map hits, 15,360 bypasses, versus
  10,063 map hits before. Pixel-line hits/stores unchanged.
- CHR overwrite-to-blank and blank-to-visible regression cases in 2/4bpp,
  4,096 exact cache invalidation ranges, PPU/HDMA hardware accuracy suite,
  mixer feedback tests and 100,000 exact GO batch state comparisons pass.
- 1,536 native GO polling, 120 timer IRQ/NMI, 32 synthetic Super FX and 160
  CPU/HDMA raster frame checkpoints match. 128 beam-poll phases pass.
- VU0 portable shadow model: 67,504 pixel/priority comparisons; not EE/VU
  machine code validation. No experimental VU code included.
- New GSU sync log checked with 240-frame synthetic ROM, including idle
  windows. Idle means GO clear at entry; any pending buffer completion
  still runs on the existing path.

## Host performance

Interleaved 11 runs per build, medians for mixed Mode 2 rendering:
cache on 91.083 -> 89.419 ms (1.83% less time); disabled 71.513 -> 72.045 ms
(0.74% more time). Host timing variability is appreciable; these are not
PS2 performance claims. The first, more aggressive 256-request policy
discarded too many useful map hits and was removed.

Three GSU candidates (early prefix dispatch, smaller RAM/address changes,
and idle interpreter-entry guard) matched state but regressed or lacked
consistent speedup in host workloads. All were reverted; sngsu.cpp is
byte-identical to the previous patch. A 4-8% faster host interpreter is
not claimed. Do not trade emulated timing for FPS.

## On hardware

Use diag1 and capture the same Star Fox opening, title and gameplay.
Compare GSU active/idle/batch ticks and calls, BG map ticks, reused/bypass,
CHR blank and cache counters, capacity, raster errors and audio underruns.
A zero-hit opening should bypass periodically; warm scenes should still
reuse maps. Do not infer audio fidelity from improved visual performance.
EE cross compiler and actual PS2 were unavailable in this workspace.
