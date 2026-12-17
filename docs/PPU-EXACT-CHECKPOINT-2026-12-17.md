# Exact scene checkpoints and fixed-color MMI

The PCSX2 folder-card metadata permits loading SNRSTATE v1 states written
by the portable lab into an otherwise stock PS2 ELF. Both formats were
verified using an actual native save. The private cards, ROMs, BIOS,
states and screenshots are not in this repository.

Baseline 28debf2 and experiment 1aa8889, strict PCSX2 2.8.2 Diag1.
Same private checkpoint per scene, post-load f240 and later. Quickload
is wall-timed, so the Tales Mode 7 camera phase differed by one guest
frame at report boundaries; the result is near-matched, not bit-identical.

| Scene | Baseline core median ms | First experiment | Result |
|---|---:|---:|---|
| Tales star after name, f240–720 | 19.044 | 18.601 | -2.33%, GS copy 6176 -> 5596 ticks/line |
| EarthBound intro, f240–720 | 18.105 | 18.631 | +2.91%, reject shared broadcast |
| Tales tree by bridge, movement, f240–1080 | 13.965 | 13.994 | +0.20%, effectively unchanged |

The tree and shadow are visually reproduced; moving through the shadow
with left/right inputs gave 5 long refresh intervals in 960 baseline
intervals, not a sustained 30 Hz lock in the lab. This does not invalidate
a physical-console report. The Mode 7 intro still misses the 16.67 ms
deadline and presents around 30 Hz. The new MMI boot self-test passed
and sampled RGB mismatches were zero.

The first experiment reused the broadcast for both fixed color and real
subscreen uniform cells. The follow-up restricts it to fixed-screen
color math, restoring the original dual-screen native kernel. A 512-byte
copier header is excluded from the lab's ROM identity calculation,
matching the guest's cartridge loader. Native remeasurement of the
narrowed change is required; no Super FX, audio, RF-AUDS2, DSP-4,
frameskip or clock-rate changes.
