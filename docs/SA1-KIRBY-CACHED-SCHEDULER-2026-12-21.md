# Native SA-1 cached polling scheduler entry — 2026-12-21

> **Historical record:** the standalone SA-1 synthetic test/benchmark directory (`tools/sa1test`) and its CI steps have been retired at the maintainer's request. Commands and synthetic results below describe past revisions only. Future SA-1 performance work should prioritize matched commercial-game scenes with native PS2 Release/Diag1 ELFs under the headless PCSX2 lab, with physical PS2 confirmation when available. Do not treat synthetic or portable-core timings as PS2 FPS or restore the retired suite.

Base main: `0ea735d3ce855df05ad028e2b1e73356320ff2a4`.

After normal master clock/timer updates, credit the already decoded
trap-free BIT loop directly in the scheduler when there is no DMA,
idle sleep, STP, pending signal, pending arithmetic, timer match,
abort or NMI, native M=0, and the PC lies in the cached region.
The existing decoder still checks the actual ROM mapping and data bank.
Deep instruction tracing retains the generic path. The bus is
finalized at the original clock; CPU counters and executed/scheduled
slice totals are credited once. If the poll executor leaves positive
budget, the extracted generic CPU loop resumes without adding time
a second time. No emulated clock, memory operation or frame is skipped.

## Native benchmark (strict headless PCSX2, same Kirby cold opening)

EE Count-derived core milliseconds, four equal 120-source-frame
windows with neutral input:

| Source frame | Prior main | Direct scheduler |
|---:|---:|---:|
| 120 | 38.590 | 38.524 |
| 240 | 55.624 | 53.889 |
| 360 | 61.084 | 59.721 |
| 480 | 58.345 | 56.904 |
| All 480 | 53.411 | 52.259 |

1.152 ms/frame reduction (2.16%) relative to the previous lot; 11.141
ms/frame (17.57%) vs 63.400 ms at the beginning of this series.
Observed guest presentation cadence 16.293 → 16.395 FPS
(13.558 FPS at the beginning). The mean core-only capacity is about
19.14 FPS, **not** a 60 FPS result. The heavy windows still spend
roughly 57–58% of core EE time in SA-1 elapsed-step work.

All four windows match sampled core state, SA-1 register state,
scheduled and executed cycles, slice counts, actual cached poll
retirement counts, bus conflicts, CPU direct polling read counts,
DMA/IRQ, PPU state, GS pixel audit, and rendered/skipped counters.
No bus event drops; no frameskip.

## Reproducible synthetic scheduler comparison

`tools/sa1test/build_ps2_scheduler.sh <release-object-dir> <output.elf>`
links the synthetic test with the existing native Release objects.
Run it with the strict native lab, compare the lines starting
`SA1 cached scheduler fixture` between two revisions. The fixture
hashes the zero-initialized architectural save state, machine-cycle
count, and bus conflict count after every slice.

12 scenarios, 7,022 slices: changing words, taken/untaken branch
phases, different ROM/I-RAM contention patterns, variable/odd slice
budgets and periodic save/restore invalidation. The reference and
candidate native implementations generated identical digests for all
12 scenarios. These results complement the 480-frame native workload,
not a proof across all cartridge programs.

Release compiled and booted with 102 distinct screen samples (observation
only, not FPS). Host SA-1 tests and integrated ROM Lab self-test passed; the 480-frame
portable replay matched the same reference. No physical PS2,
later gameplay, full PCM comparison or other commercial game
validation. No new GSU/PPU/S-DSP changes, no DSP-4 or RF-AUDS2 changes,
no overclock and no rate changes. ROMs and BIOS remain private.
