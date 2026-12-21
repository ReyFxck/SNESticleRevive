# SA-1 bus occupancy without duplicated ROM/I-RAM bitsets

Base main: `5a9bfc250e086fd5d1511933f98b9657efb19c85`.

The pre-expanded SA-1 penalty rows already describe the exact occupied
ROM and I-RAM ticks, including the stronger fast I-RAM penalty. Stop
maintaining redundant bitsets for those devices on every host bus event.
Keep a separate **true occupancy** bitmap for BW-RAM, whose CPU penalty
row also marks the preceding tick to account for a two-tick access.
The portable CPU and DMA consumers use the same true-occupancy semantics
as before; keep line boundaries, counter accounting, and fast/slow
overlap rules. No emulated clock change or frame skipping.

## Exact native EE replay (Super Mario RPG only)

Strict headless PCSX2 2.8.2, Diag1, identical private opening checkpoint.
Core time uses the EE cycle counter (294.912 MHz); displayed FPS is
measured guest cadence and is not the reciprocal of core time.

| Frames | Base ms | New ms | Base displayed FPS | New displayed FPS |
|---|---:|---:|---:|---:|
| 1–120 | 30.457 | 29.704 | 26.35 | 26.35 |
| 121–240 | 24.625 | 24.048 | 29.97 | 29.97 |
| 241–360 | 25.467 | 24.887 | 29.97 | 29.97 |
| 361–480 | 26.296 | 25.726 | 29.97 | 29.97 |
| 481–600 | 21.586 | 21.154 | 29.97 | 29.97 |
| 601–720 | 14.948 | 14.875 | 56.21 | 56.65 |
| 721–840 | 14.296 | 14.284 | 59.95 | 59.46 |
| 841–960 | 15.499 | 15.335 | 45.82 | 45.82 |
| 961–1080 | 19.126 | 18.718 | 29.97 | 29.97 |

Opening (600 frames): 25.686 → 25.104 ms (-2.27%).
Across 1,080 frames: 21.367 → 20.970 ms (-1.86%).
All nine sampled CPU/SPC states, SA-1 state/timing/IRQ and bus-conflict
counters, idle diagnostics, GS pixel counters and video counts match.
Zero rendered frames skipped. In the heaviest opening window, SA-1 is
about 45% of baseline total core time (13.7 ms); the remainder is already
about 16.75 ms. Eliminating only SA-1 work cannot be assumed to make that
whole window reach 60 FPS. The actual displayed FPS still needs work.

Tested alternative R5900 width-only/operand paths, a cached line-clock
register, fused direct-page handlers, and localized LTO. The alternatives
did not consistently improve the matched replay, so none are included.
This commit retains the prior native assembly unchanged.

## Tests

- Portable SA-1 suite: 80,000 timer cases, all 16,777,216 host addresses,
  85,000 packed bus events, 4,900 deferred-bus slices per path and 4,096
  VBR mappings. Expanded independent occupancy oracle checks all
  sub-tick phases, one/two/three-tick CPU accesses, all DMA source and
  destination combinations, and exact conflict counter increments.
- Native synthetic differential suite expanded to 3,176 cartridge CPU
  cases (including REP/SEP masks, emulation mode, IRQ, nonzero direct
  page, mapped spans near penalty-row boundaries and variable speeds),
  plus 2,730 host recorder cases.
- Only Super Mario RPG was used for commercial-game measurements.
  No physical PS2 measurement, full playthrough or exhaustive waveform
  comparison has been performed. No checkpoint injection, private ROM,
  BIOS, card, screenshots or saves are included.
- No DSP-4, Super FX, PPU, frontend or RF-AUDS2 changes.
