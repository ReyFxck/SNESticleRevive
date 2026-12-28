# H/V raster timer reprogramming — Doom and RoboCop (2026-12-28)

Baseline: main `2d9907b5bfcca4bcbd9df49ccb78fe6b9ad41d4d`.
Native PS2 ELF in an isolated PCSX2 virtual display (nominal EE clock; no
speedhacks/frameskip) and independent portable ROM Lab replay. User-supplied
ROMs, BIOS, screenshots, and input traces are private and not committed.

## Root cause

The line-start timer scheduler retained a stale compare when software changed
HTIME/VTIME or H/V-enable bits inside the active scanline. Only existing
raster-sensitive chip profiles were admitted to the reschedulable scheduler.

- Doom changes HTIME from 96 to 248 on V=23 or V=199, waits for the
  second compare, then changes INIDISP and performs video DMA. In baseline
  traces that second event often arrived on the following field, causing
  forced-blank at unrelated scanlines. With rearming enabled it occurred
  on the original line (for example V=23, master clock 1044 for INIDISP).
- RoboCop uses V timer changes and toggles NMITIMEN's V-enable bit during
  raster work. The native baseline alternated dark/black and colored
  gameplay output; this also reproduced in the independent portable core.

Use the already implemented reschedulable H/V timer for all cartridges.
Retain the former plain-cart coalesced CPU slice and historical extra
slice boundaries. No forced-blank suppression, ROM-specific workaround,
DSP-4 chip modification, audio change, frameskip or GSU clock change.

## Reproducible validation before commit

Portable deterministic replay (not PS2 FPS). Count entirely zero-output
framebuffer hashes over matched emulated frame intervals, not sampled
host screen captures:

| Workload | Frames (inclusive) | Reference blank | Corrected blank |
|---|---:|---:|---:|
| Doom gameplay | 1200–3359 (2160) | 538 | 0 |
| RoboCop gameplay | 1920–3359 (1440) | 720 | 0 |

The final clean candidate's state/video hashes match the diagnostic
candidate on both replays. 600 frames each of Star Fox, Super Mario World,
Trials of Mana and Super Mario RPG retain identical full-state, CPU, PPU,
VRAM, CGRAM, OAM, SPC and video hashes with the timing change (2400 frames
total). These are boot/intro regressions, not full-game certification.

New ROM Lab self-test covers plain and Super FX cart headers, two later
H/V matches on the same scanline and V-only disable/re-enable. The original
scheduler fails the new plain-cart test; all four cases and the existing
ROM Lab self-test pass with the fix.

Native baseline observation, from Diag1 windows:
- Doom gameplay frames 1080 onward: median core 40.40 ms/frame and observed
  guest display cadence 21.04 FPS; GSU remains substantial.
- RoboCop gameplay frames 1440 onward: median core 10.05 ms/frame, observed
  guest display cadence 58.96 FPS. The defect occurred despite full speed.

The current correction addresses the confirmed flashing/blank-screen
cause. The final native ELF must be retested on both games; hardware
validation and any remaining color/HUD anomaly in Doom are separate.
