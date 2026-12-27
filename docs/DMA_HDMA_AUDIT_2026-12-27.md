# DMA / HDMA audit (2026-12-27)

Base: `67e96de6fd3182b7c2f799e9208a82e0ce16435a`.
No frameskip, audio-library, DSP-4, S-DD1 decoder, SA-1 conversion,
renderer output, or save-state format change.

## Implemented

* Ordinary increasing mapped MDMA bursts can borrow source memory for
  OAM, CGRAM, single VRAM ports and modes 1/5 VRAM pairs, when their
  existing blanking/access guards allow it. There is no extra 256-byte
  staging copy in these cases. Nonlinear, blocked or active-display
  paths retain their timed PPU handlers; Super FX's shared-memory
  borrow callback is still restricted to the VRAM data pair and its own
  synchronization checks.
* Modes 0/2/6 use the same fixed-port dispatch, modes 1/5 the same
  alternating VRAM pair. CGRAM complete colors commit inside one bulk
  call, with exact odd phase, latch, mask, address wrap, unchanged-color
  filtering and renderer notification.
* Resolve transfer mode/bank/direction once per MDMA channel invocation.
  Verify the entire A-bus range before staging; a 256-byte burst can
  cross one CPU page or the 16-bit bank boundary. Mapped source copies
  use the already-resolved pointer. Trapped, forbidden or peripheral
  accesses are ordered one byte at a time. In particular APU/WRAM bus
  callbacks no longer all see the final clock of a staged burst. The
  existing exact byte path's timing convention is retained; this does
  not claim sub-cycle bus accuracy. SA-1 conversion and S-DD1 special
  transfer paths remain as before.
* HDMA matrix/window groups may be applied directly when the canonical
  B-bus handler, HBlank range, mapped source and already-synchronized
  PPU prove that no older queued write or unfinished scanline can be
  overtaken. Use the original PPU register handler for every byte so
  Mode 7 and scroll latches and window dirty flags are preserved.
* Retire ended HDMA channels from the enabled-channel list. Rebuild on
  enable changes, frame restart, table termination and state restore.
  Do not remove the mandatory table read on each active scanline; keep
  two-phase order and MDMA arbitration. The staggered eight-channel
  oracle verifies list slots fall from 8 to 7, then to 0 in seven lines,
  and are restored correctly in the next frame.
* Keep the existing diagnostic `direct-vram-bytes` field semantically
  unchanged; add `direct-oam-cgram-bytes` and
  `matrix-window-direct` counters.

## Reproducible work counts

Portable diagnostic build, identical input and settings, complete
30-frame log windows. Counts are not EE cycles or physical PS2 FPS.

| Scenario | Direct VRAM before | Direct VRAM after | Additional direct OAM/CGRAM bytes |
|---|---:|---:|---:|
| SMW (2,190 logged frames) | 1,599,548 | 1,663,568 | 991,232 |
| Trials of Mana (6,000 frames) | 603,646 | 738,330 | 3,309,746 |

The new original eight-channel raster test (600 frames) applies
1,074,408 matrix/window bytes directly rather than through the queue.
The synthetic diagnostic's inclusive HDMA ticks were approximately
unchanged; residual HDMA ticks increased because writes are now
performed immediately rather than accounted under later SyncPPU.
Do not interpret the count reduction alone as a native speedup.

## Host-only performance

Five alternating before/after pairs (same ROM Lab release configuration,
same input, no trace recording in the timing runs). Median of each run's
frame p50/p95. Units are **host milliseconds**, not PS2 timings.

| Scene | p50 before / after | p95 before / after |
|---|---:|---:|
| Eight-channel synthetic raster | 0.280 / 0.281 | 0.365 / 0.354 |
| SMW (2,200 frames) | 0.222 / 0.223 | 0.337 / 0.338 |
| Trials (6,000 frames, real PCM mixer) | 0.362 / 0.356 | 0.451 / 0.460 |
| Star Fox (600 frames from Corneria checkpoint) | 0.647 / 0.641 | 0.845 / 0.856 |

These differences are small and mixed. No meaningful whole-core
speedup on the host or native FPS gain is claimed. The avoided copies
and queue entries are deterministic.

## Regression evidence

* Existing hardware tests pass with both HDMA active-list settings.
  New CGRAM bulk equivalence: 3,584 cases, direct register groups:
  1,792 cases per configuration. Staggered channel retirement and
  restart pass, including reprogramming enable bits. AddressSanitizer
  and UBSan pass (LeakSanitizer unavailable under this runner).
* Integrated ROM Lab: 504 existing mapped/trapped VRAM cases, 1,280
  mapped/trapped OAM/CGRAM/VRAM cases, 192 ordered A/B trap cases,
  and 13 trapped PPU source/zero-count (64 KiB) cases.
  The baseline fails the new ordered bus oracle; the candidate passes.
* 240 matching raster checkpoints across 30 generated cartridges with
  IRQ compares near HBlank, HDMA palette/scroll/matrix/window effects.
* Real-input replay comparison against the base: SMW 2,200 frames,
  Trials 12,000 frames, Star Fox 600 frames. Exact frame checkpoint
  matches including memory, framebuffer and sampled CPU state.
  Trials native PCM audit hash stayed identical (6,400,000 stereo
  samples). No commercial ROM, BIOS, captured PCM or state is committed.

## Remaining validation

The current machine does not have an executable PCSX2 installation or
physical PS2. Native ELF builds are necessary but not runtime validation.
The existing MDMA scheduler still rounds intermediate transfer budgets
to four-byte pattern boundaries. S-DD1 special transfer scheduling,
HDMA terminal quirks and unusual peripheral timing need hardware
oracle coverage before further accuracy claims. The DSP audio fixes
from the previous commit are not changed here.

References: https://snes.nesdev.org/wiki/DMA_registers and
https://snes.nesdev.org/wiki/HDMA_examples (bus restrictions, shared
register latches and HDMA table/scanline behavior).
