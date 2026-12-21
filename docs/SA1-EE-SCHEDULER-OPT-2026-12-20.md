# Targeted EE scheduler compilation

Base main: `5c15212785ed67ca9bfb3b17b495352027c00519`.

Use GCC -O3 only for `snsa1.cpp`, `snes.cpp` and `sncpu.c`.
All other C/C++/ASM flags remain unchanged, including the existing
audio-specific -O1 rule. No change to emulated timing, architecture,
rendering, frameskip, DSP-4 or RF-AUDS2. The larger code image may cost
instruction-cache space; measure on the native EE target, not host x86.

## Native exact replay

Strict headless PCSX2 2.8.2, same private Super Mario RPG checkpoint,
Diag1, 120-frame matched windows. Times from the emulated EE counter
(294.912 MHz) and guest display cadence are separate measurements.

| Frames | Base ms | New ms | Base displayed FPS | New displayed FPS |
|---|---:|---:|---:|---:|
| 1–120 | 31.067 | 30.457 | 26.25 | 26.35 |
| 121–240 | 25.076 | 24.625 | 29.97 | 29.97 |
| 241–360 | 25.924 | 25.467 | 29.97 | 29.97 |
| 361–480 | 26.742 | 26.296 | 29.97 | 29.97 |
| 481–600 | 21.900 | 21.586 | 29.97 | 29.97 |
| 601–720 | 15.034 | 14.948 | 56.20 | 56.20 |
| 721–840 | 14.386 | 14.296 | 59.44 | 59.94 |
| 841–960 | 15.605 | 15.499 | 45.81 | 45.81 |
| 961–1080 | 19.415 | 19.126 | 29.97 | 29.97 |

Opening frames 1–600: 26.142 → 25.686 ms (-1.74%).
Across the nine windows: 21.683 → 21.367 ms (-1.46%).
All nine sampled CPU/SPC states, SA-1 register, timing, IRQ, contention,
idle diagnostics, rendered/skipped counts and GS pixel counters match.
Zero skipped frames. Checkpoint injection was removed from both
production builds. No private assets are included.

Clean production startup through eight windows (normal boot, not
the checkpoint) also matches sampled architecture and pixel diagnostics:
18.230 → 17.885 ms on average. Native synthetic differential on the
clean new EE objects: 2,688 cartridge CPU and 2,730 host recorder
cases, zero failures.

## Additional native startup comparisons

Same normal boot for both builds, no injected state or input.

| Workload | Matched frames | Base avg ms | New avg ms |
|---|---:|---:|---:|
| Batman: Revenge of the Joker | 960 | 11.469 | 11.432 |
| Secret of Mana | 960 | 8.711 | 8.686 |
| Trials of Mana | 960 | 10.734 | 10.691 |
| Yoshi's Island | 480 | 16.316 | 16.176 |

The sampled CPU/SPC states, GS pixel diagnostic counts and rendered/
skipped video counters match in each title, with identical guest display
cadence to two decimal places. Yoshi's Island still has slow intro
windows. This is startup coverage only, not a full playthrough or a
validation of the specific Secret of Mana Mode 7 regression. No
physical PS2 measurements or exhaustive PCM comparisons. The heavy
SA-1 opening still needs substantially more optimization to approach
16.67 ms.
