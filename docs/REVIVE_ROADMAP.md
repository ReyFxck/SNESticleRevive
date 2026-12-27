# SNESticle Revive — ongoing compatibility and performance backlog

Living checklist, not a claim that every game can eventually run at 60 FPS
on the original PS2. Priorities can change as evidence arrives. Work on
main in small independently testable commits. Preserve SNES timing, PCM
and raster output; do not use ROM-specific shortcuts to hide core bugs.
Never commit retail ROMs, user logs or private saves.

## Current priorities — 2026-12-26

The older checklist below is retained for historical context. Do not treat
an unchecked implementation item from October as an absent feature today.

| Priority | Area | Remaining work / exit criterion |
| --- | --- | --- |
| P0 | Physical PS2 / ordinary games | Reproduce the SMW scrolling cadence drop under identical settings and ELF; record core, frontend, GS submission/flip and frame intervals. Compare release and diagnostic variants without frameskip. |
| P0 | Super FX / GSU | Exact kernels, cache and scheduler improvements landed; verify Star Fox gameplay and heavy GSU scenes at native cadence, and retain correctness on Yoshi's Island and other boards. |
| P0 | SA-1 | Implemented with native CPU, shared-bus event scheduling and exact polling shortcuts. Measure dense SMRPG gameplay and a second demanding SA-1 workload; optimize the measured dominant path, not a chip-specific clock shortcut. |
| P1 | PPU / DMA / HDMA | Verify Secret of Mana Mode 5 text and Mode 7 shake, Tales star/shadow scenes and EarthBound intro on current PS2 ELF; continue general BG/OBJ/color math and transfer optimization while preserving raster timing and native hires accuracy. Latest DMA/HDMA work and exact-replay validation: [DMA/HDMA audit](DMA_HDMA_AUDIT_2026-12-27.md). |
| P1 | Audio | [Six DSP/PCM discontinuity mechanisms corrected and verified in synthetic fixtures](AUDIO-DISCONTINUITIES-2026-12-27.md); Trials replay confirms end-block and echo saturation cases. Verify remaining audible clicks on the current PS2 ELF at full/reduced FPS, differentiate guest PCM from transport and preserve RF-AUDS2. |
| P1 | CX4 | HLE arithmetic, command bounds, header detection and versioned state reviewed; synthetic vectors and bus tests pass. Still verify real X2/X3 gameplay, sprite priority and DMA/busy timing on hardware. See [CX4 audit](CX4_AUDIT_2026-12-26.md). |
| P2 | Other cartridge hardware | DSP-3, ST010/ST011/ST018, SPC7110 and Sufami Turbo now have host integration coverage; verify actual hardware/game behavior. Review DSP-1/2, OBC1, S-DD1, S-RTC and any remaining unsupported hardware. DSP-4 is out of scope for optimization. |
| P2 | Peripherals | Standard pads, multitap, Mouse on both ports, Scope, Justifier, NTT and experimental Twin Tap exist; inventory edge-case/specific-game protocols and verify on target. |
| P2 | Saves and credits | HostFS opt-in SRAM/state routing implemented; verify HostFS write/load using compatible emulator/ps2link. Supplied Mesen and Eclipse Blade Studio wordmarks are packed into the existing IIF1 credits atlas; verify display on physical PS2. |
| P2 | Release closure | Restore the private headless PCSX2 executable when unavailable, verify physical console with matched captures; preserve checks and incremental CI cache. No ROMs/BIOS in Git. |

There is no evidence-based universal completion percentage or guarantee of
60 FPS on all titles. Host throughput and instruction counts are not
physical PS2 frame timing; use the per-game cadence, p95 and worst frame
intervals to close each issue. The reported Batman issue was subsequently
reported working by the user, and Trials of Mana gameplay was reported
stable except for the independent audio-click report.

## Audio and presentation

- [x] Diagnose the Top Gear 3000 transport starvation in diag1.
- [x] Implement a gameplay-only recovery buffer after confirmed starvation;
      test its FIFO and pause/resume behavior on host.
- [ ] Validate the recovery on ARMSX2 and physical PS2, measure silence,
      underruns, rebuffer count, latency and any audible discontinuity.
- [ ] Investigate steady-state cadence drift separately from slow EE frames
      and frontend/VBlank stalls; compare source vs actual output rate.
- [ ] Audit SPC700 cycle clocks, timer/ports and S-DSP voices, BRR, envelope,
      interpolation, echo, mute and output against independent references.
- [ ] Profile mixer, resampler and transport separately. Test NTSC/PAL,
      menu music, pause, transitions and multiple game loads; avoid dropping
      samples or changing emulated audio clocks to hide slow frames.

## Cartridge chips and mapping

- [ ] DSP-1/1B: audit commands, maps and timing; Pilotwings / Mario Kart.
- [ ] DSP-2: audit commands and timing; Dungeon Master.
- [ ] DSP-3: implement, not the current inert mapping; SD Gundam GX.
- [ ] DSP-4: retain the working raster IRQ fix; audit command protocol,
      arithmetic and race/track/split-screen coverage. DSP-4 serialization
      implemented and host replay tested; PS2 slot validation pending.
- [ ] ST010, ST011, ST018: identify board mapping, firmware requirements
      and reference vectors; implement separately and test per chip.
- [ ] Audit SA-1, Super FX, CX4, OBC1, S-DD1, S-RTC. Measure representative
      scenes; verify save states before enabling per-chip support.
- [ ] Inventory remaining unsupported enhancement hardware and cartridges;
      do not silently classify an unsupported chip as ordinary LoROM.

## PPU mode and hardware coverage

For each Mode 0–7, compare independent reference pixel output and registers,
then measure cold/warm cache and target EE cycles per line. Include legal
variants of tile size, scroll and map wrap, priorities/OBJ, transparency,
windows, color math, fixed color, direct color, mosaic, raster writes,
forced blank, HDMA and hires/interlace/EXTBG as applicable.

| Mode | Specific focus | Status |
| --- | --- | --- |
| 0 | Four 2bpp backgrounds, palette offsets and priority | Audit pending |
| 1 | Common 2/4bpp backgrounds, 16x16 tiles, per-line scroll | Audit pending |
| 2 | Offset-per-tile scroll and dependencies | Audit pending |
| 3 | 8bpp BG, direct color, priority | Audit pending |
| 4 | 8bpp with offset-per-tile | Audit pending |
| 5 | Native hires, mosaic, interlace | Audit pending |
| 6 | Hires and offset-per-tile | Audit pending |
| 7 | Affine rounding, wrapping, outside-screen modes, EXTBG | Existing tests; expansion pending |

- [ ] Audit CPU 65C816 (native/emulation, interrupts, WAI, DMA bus timing,
      memory maps), HDMA scheduling and render synchronization.
- [ ] Add comparable per-mode synthetic benchmarks and target timing output
      so static instruction counts are not mistaken for measured speed.
- [ ] Review instruction/cache footprints from Native-EE, especially
      FetchLineBackgrounds, RenderLine8, and the Super FX execution path.
- [ ] Optimize common paths without removing timing or pixel correctness.
- [ ] Audit GS transfers, CPU/VU utilization, IOP memory and frontend cost.

## Game tracking (reported, not all freshly reproduced)

| Game | Symptom / workload | Next verification |
| --- | --- | --- |
| Top Gear 3000 | Raster corruption fixed and confirmed; frame drops and distant vehicles flickering on hills | Re-test early-cache rollback and command 09 vehicle clip correction; match same track/input, audio and frame cadence |
| Top Gear 2 | Comparison workload | Intro, selection, race |
| Super Mario Kart | Starts set to player 2 instead of player 1 | Cold boot, controller 1/2, manual/automatic joypad reads, saved settings; no game-specific input swap |
| Star Fox / Yoshi's Island | Super FX performance/compatibility | Representative boot and gameplay; separate release/diag1 |
| Super Mario RPG / Kirby Super Star | SA-1 performance/compatibility | Boot and heavy scenes |
| Final Fight 2 | Previously reported rendering issue | Re-test scene after existing OBJ/DMA/CPU fixes |
| Final Fight 3 / First Samurai | Previously reported rendering issue | Re-test scene after existing scroll/VRAM ordering fixes |
| Wild Guns | Previously reported flicker after selection | Re-test NMI/HDMA timing |
| Trials of Mana | Previously reported post-intro wait | Re-test ExHiROM fix, performance |
| SD Gundam GX | DSP-3 missing | Implement chip and test boot/gameplay |
| Other known broken/heavy games | User to add names and symptoms as recalled | Capture ROM identity and reproducible scenario |

## Acceptance per change

1. Baseline commit, ROM identity (CRC, not ROM contents), display/region,
   input/movie, scene and diagnostics variant.
2. Host unit tests and deterministic video/PCM/state comparison when the
   change is intended to be equivalent. Use independent references for
   accuracy corrections; a previous bug is not the oracle.
3. PS2 build passes. Repeat target test, compare median and p95/worst frame
   cost, missed VBlanks, audio starvation, visible output and controls.
4. Mark verified only with evidence and keep remaining limitations explicit.
   Aim for stable native NTSC/PAL speed, no sustained underruns and no
   forced frameskip. Hardware limitations and untested titles remain open.

## 2026-12-08 capture notes

Comparison of two diag1 Top Gear 3000 logs (same cartridge CRC, but no
controlled input replay): median core capacity over windows ending at
frames 600–1680 increased from 65.1 to 72.45 FPS (~11%). In windows ending
7200–9960 it changed from 65.4 to 64.6 FPS; no racing gain demonstrated.
The newer log reached 1,538 underruns and 407,811 silent stereo frames
(~8.5 s at 48 kHz), with no missed IOP refills and zero/partial RPC
admissions. In its last window 7,968,795 submitted frames were accepted.
A slow producer, not an identified RPC data loss, starves the IOP queue.
Native-EE static disassembly counts are clues to code shape, not CPU time.
