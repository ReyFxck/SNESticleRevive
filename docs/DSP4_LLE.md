# DSP-4: firmware-free HLE backend

Despite this historical document filename, the PS2 executable now uses the
self-contained DSP-4 high-level implementation from StackBlender/snes-dsp4
(revision 3155961302d89b7af215d23f0089574ed1de896e, GPL-3.0-or-later).
It replaces the earlier external-firmware NEC LLE backend. The firmware of
the original chip is neither embedded, required at build time, nor opened at
runtime.

## Playing

Open Top Gear 3000 as any other cartridge (including ZIP). No extra file, no
HostFS path adjustment and no build secret is needed. The log identifies the
selected backend as `[dsp4-load] backend=hle firmware=none`.

## Integration

- Same dedicated LoROM mapping and byte-oriented DR/SR interface.
- Immediate command execution; no cycle-by-cycle NEC interpreter or
  per-scanline DSP synchronization.
- Commands 00 (multiplication), 01/07/08 (road projection),
  03/06/09/0B (sprites/high table), 0A/11 (arithmetic), and measured
  14 (identification, 0400 followed by FFFF).
- Shift-based signed fixed-point arithmetic avoids 64-bit division by
  powers of two on the EE. The reciprocal division by a variable line count
  remains unchanged.
- Per-instance state is reset when changing cartridges or resetting.
- No DSP4 execution in other cartridges; SuperFX, PPU, audio and HDMA
  implementations are unchanged.
- Diagnostic builds sample one in 64 DR byte transfers and report count,
  sampled ticks and estimated ticks per frame. This is an estimate and is
  included in existing CPU/HDMA timing, not an additional exclusive category.
- DSP-4 save states remain disabled at the system/UI layer until a
  compatible, versioned integration is implemented. The existing system-wide
  state format is unchanged.

## Accuracy and validation

Upstream reports the following agreement with real game traffic using its
LLE oracle. These are upstream results, not a new PS2 gameplay benchmark:

| Capture | Matching reads |
|---|---:|
| 600 frames stationary on flat road | 100% |
| 3000 frames through menus into a race | 99.6% |
| 6300 frames driving and steering | 96.1% |

Known upstream limitations concern clipping certain sprites on hills,
interpolation of road offsets in command 08, and unmeasured/unused
commands. Commands execute immediately rather than reproducing DSP clock
latency. Do not claim 100% accuracy or guaranteed 60 FPS.

Run `bash tools/dsp4test/test.sh` for the bus adapter, upstream state/road/
sprite vectors and dedicated map checks. ROM Lab self-test checks chip
detection, mirrored DR/SR, command results and reset with no firmware.
CI runs both suites.

Credit: StackBlender LLC. Original source:
https://github.com/StackBlender/snes-dsp4/tree/3155961302d89b7af215d23f0089574ed1de896e
Original GPL-3.0-or-later notices retained in the source. No commercial
microcode or game ROM is included.
