# Native cached polling: direct contended prefix — 2026-12-21

Base main: `ac6146cfeb2821513df6e03994b529bf68bd30be`.

Extend the bounded direct-row executor beyond short slices: while
contention remains, read the exact ROM and I-RAM penalty rows without
per-byte high-water tests. Constrain the entire slice budget to
leave 96 units of headroom for the final instruction's overshoot.
When contention ends and budget remains, enter the existing full
repetition fold, preserving the current phase, PC, flags, bus, base
cycles and already accumulated conflict units. Fall back to the
general bounds-checked executor outside the admitted clock range.

## Measured performance

Same native EE Diag1 strict headless PCSX2 Kirby Super Star opening,
neutral input, 480 source frames, no timing setting changes.

| Source frame | Prior main | Direct prefix |
|---:|---:|---:|
| 120 | 38.524 | 38.432 |
| 240 | 53.889 | 52.327 |
| 360 | 59.721 | 58.566 |
| 480 | 56.904 | 55.742 |
| All 480 | 52.259 | 51.267 |

0.992 ms/frame lower core time (1.90%). Observed guest cadence
16.395 → 16.593 FPS; core-only mean capacity ~19.51 FPS. Cumulative
performance from the first baseline of 63.400 ms / 13.559 FPS:
12.133 ms less core work (19.14%), ~22.38% more observed FPS.
The weighted rounded SA-1 time estimate is 28.94 ms/frame, down
from 37.26 ms/frame at the original baseline. This is an inclusive
nested diagnostic, not a separate additive CPU budget.

Native sampled core state, SA-1 registers, slice counts, scheduled
and executed ticks, poll retirement counts, IRQ, DMA, exact
contention counts, S-CPU direct-poll admission, PPU, GS pixel audit
and rendered/skipped counters match across the 480 source frames.
No dropped bus events. No frameskip.

## Validation

* Native word-poll differential: 5,480 cases, all admitted,
  100,651 base retired ticks, zero differences. Added boundary
  cases for the direct-row headroom and tested the long-to-clear tail.
* Main native differential: 5,808 cases, zero failures.
* Native host recorder differential: 4,860 cases, zero failures.
* Release compiled and booted with 104 distinct screen samples
  (observation only, not diagnostic FPS).
* Host SA-1 tests, ROM Lab self-test and 480-frame replay PASS.
* No DSP-4, RF-AUDS2, S-DSP, PPU, GSU, guest-rate, overclock or
  frameskip changes. This is not a completed dynarec, not physical
  PS2 validation, not full gameplay/PCM validation and not 60 FPS.
  ROMs, BIOS and private captures remain outside Git.
