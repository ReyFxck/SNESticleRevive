# SA-1 ROM polling, credits and Batman prototype — 2026-12-20

Base: `1942f6522e546f8bcf3ec65c1954a918ef0617e5`. No frameskip,
clock changes, DSP-4 edits, RF-AUDS2 changes, or PPU changes. All game
images, BIOS, input captures, memory cards and saves remained private.

## SA-1 workload

A portable interpreter census of a saved Super Mario RPG scene found
853,089 dispatches each of a ROM direct-page LDA and a conditional
branch (180 frames); another wait uses a shared I-RAM load and branch.
The former reads a private S-CPU WRAM flag, which SA-1 cannot change.
Retire that narrow, live-decoded pair in one span with exact per-byte
ROM-bus events, cycle and machine-clock accounting, flags, accumulator,
open bus, and final partial-instruction phase. Require native M=8,
aligned direct page, a physical ROM program, private physical WRAM,
stable branch and a signal-free bounded scheduler slice. The shared
I-RAM poll path and ordinary interpreter remain unchanged. Do not
discard bus history even when SA-1 is currently sleeping.

Five differential fixtures compare complete portable states, machine
cycles, open bus and SA-1 contention: both loop entry phases, BEQ/BNE,
FastROM, and rejection of shared I-RAM. The existing active/shared
poll fixtures and integrated ROM Lab self-test pass. A separate
480-frame replay from the same private state passes with identical
per-frame reference hashes using `ROMLAB_SA1_ROM_POLL=1`.
That is a correctness test, **not** a PS2 benchmark.

## Strict PCSX2 2.8.2 Diag1 observations

Common frame windows 960–1560, same wall-timed controller schedule.
The scene is visually comparable; sampled CPU/APU states are not
exactly matched across those native runs. Exact replay validation is
separate as above. Budget is 16.67 ms; displayed FPS is measured
guest cadence, not 1000 / core milliseconds.

| Super Mario RPG | Previous | First span | Full slice selected |
|---|---:|---:|---:|
| Core ms/frame | 22.007 | 18.686 | 17.629 |
| S-CPU inclusive ms/frame | 11.006 | 6.821 | 5.828 |
| Displayed FPS | 29.97 | 29.97 | 29.97 |
| Core capacity (1000 / core ms) | 45.44 | 53.52 | 56.72 |
| Raster mismatches | 0 | 0 | 0 |
| Skipped frames | 0 | 0 | 0 |

The selected path reduces average core time by 19.9%, S-CPU by 47.0%.
Approximately 666,000 private-wait iterations are batched per 120
frames in this heavy section. The measured capacity is not stable
60 FPS; peaks still exceed one field deadline. An experimental
pair-packed event representation was also tested but discarded:
its additional improvement was only ~0.1%, within run variation.
Next focus: active SA-1/host synchronization and immutable-ROM
execution while the coprocessor is working, with precise bus timing.

## UI and Batman

- Five L1/R1 tabs: Browser, State, Network, Credits, Settings. The
  standalone message-log stop is gone; the original boot log remains.
  Square within Credits can still toggle the log on demand.
- Exact requested credits, including both Mesen references and two
  accented glyphs; enlarged project-owned IIF1 logo (96 KiB additional
  texture data) with linear sampling only for the logo. Reproducible
  with `python tools/regenerate_ui_logo.py` (Pillow).
- Top HUD moved inward by 18 logical pixels, bottom corners unchanged.
  Headless GS capture confirms full red top-right profiler panel.
  Physical analog overscan and the user's mobile emulator are untested.
- The submitted Batman prototype originally stalled black at boot:
  matching 1 MiB title/header advertises HiROM although its LoROM
  reset vector/program are valid. Restrict mapper correction to
  the identified layout, keep metadata and ROM bytes unchanged.
  Four synthetic mapper cases pass. Portable boot progressed for
  1,600 frames; native Diag1 reached the animated introduction and
  later displayed approximately 59.94 FPS, with ~13.2 ms core in
  late windows. Full gameplay/completion has not been tested.
- Credits navigation, scroll and Square toggling visually checked.
- Secret of Mana's hi-res menu and mixed Mode 7 jitter remain open;
  Trials of Mana untouched as requested. Audible crackle remains
  unverified and no audio changes were made in this batch.

## Additional post-build observations

The heavy f=960–1560 window above is the **save-slot selection screen**,
not a battle or overworld. A longer 67-second native run with A-button
inputs advanced both builds to the Peach opening after New Game. The
guest timelines are not state-matched (wall-timed input); these samples
describe observed workloads, not a controlled per-frame speedup.

| Native opening window | Selected build core ms | Display FPS | SA-1 inclusive % |
|---:|---:|---:|---:|
| 1680 | 26.60 | 29.97 | 38 |
| 1800 | 30.11 | 26.25 | 43 |
| 1920 | 39.02 | 20.73 | 51 |
| 2040 | 28.12 | 29.97 | 40 |
| 2160 | 28.86 | 29.85 | 40 |
| 2280 | 29.59 | 29.85 | 39 |

The comparable late intro windows in the earlier build were 31.69 and
32.53 ms at f=2040 and 2160 (27.77 and 27.67 displayed FPS); do not
treat the unmatched timestamps as exact scene-aligned A/B. The active
coprocessor is the major remaining cost here (unlike the menu).
A standalone R5900 SA-1 interpreter specialization was also built and
tested privately: 17.31 ms versus 17.61 ms for the shared interpreter
in seven common menu windows, ~1.7% gain. Kept the shared interpreter
because the dedicated version needs broader native accuracy testing
and did not reach 60 FPS.

The published packed Release ELF from CI run 50680118014 booted
Super Mario RPG through the opening/title to the save menu.
No detailed performance counters are present in that Release build.
The longer Batman Diag1 test reached Stage 1 gameplay; three final
windows measured 11.67 ms core average, 59.94 displayed FPS and zero
skipped frames. Full-game completion still not tested.
