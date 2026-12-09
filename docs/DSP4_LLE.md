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
- DSP-4 save states now include the versioned HLE chip blob; the system-wide
  payload size and other cartridges' state layout are unchanged.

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

## Raster IRQ / palette DMA correction

Top Gear 3000 reprograms the H/V IRQ timer within its raster handler and
uses WAI to synchronize palette transfers. With the static line-start timer
scheduler, a later H compare on the same scanline was missed. In racing
scenes the following DMA requests could have DAS=0000 (65536 bytes, as on
hardware) instead of the intended small palette transfer. The result was
severe CGRAM corruption, horizontal colour bands and wasted emulated DMA
cycles. DSP-4 command math was not the cause of this particular failure.

DSP-4 carts now use the existing dynamically rescheduled H/V timer path
(the same path used by Pilotwings). This is a scheduler selection, not a
ROM patch, CGRAM filter, zero-length DMA suppression or DSP-4 arithmetic
change. Other cartridge scheduling is unchanged; a blanket enable needs
broader timing and EE profiling before adoption.

ROM Lab supports reset, optional battery SRAM, and complete DSP-4
checkpoints and restores. Legacy incomplete DSP-4 snapshots remain
unrestorable (missing chip marker); image and opcode dumps remain usable.

Validation: the synthetic same-line H+V IRQ/WAI test fails with the old
scheduler and passes with this change. The host ROM Lab reproduced the
reported corruption with a privately supplied cartridge dump, then ran
7200 frames (including a race) twice with identical recorded checkpoints
and zero oversized CGRAM DMA reports. The ordinary CPU/HDMA raster A/B
suite matched all 160 checkpoints. No cartridge data is included here.
PS2/EE and physical-console performance and all DSP-4 geometry edge cases
still require testing; host FPS is not PS2 FPS.


## Vehicle clipping follow-up

A report of distant cars flickering and showing incorrect fragments on
hills matches the upstream command 09 limitation. Within the existing
HLE implementation, road objects retain the highest projected road row
seen so far, but the vehicle view used only the last row. Retain that
same running minimum for vehicle clipping, so a later lower segment
cannot reveal a car behind an earlier crest. This is a targeted
geometric correction, not a complete reproduction of the chip's clipping
rules. Scanline sprite limits, OAM format and PPU rendering are unchanged.

Synthetic command 09 tests cover flat road, a fully occluded vehicle and
a partially visible masked vehicle, including the command 06 high table.
ROM Lab replay of 7200 frames with the same privately supplied cartridge
and controller movie was deterministic across two runs. Compared with
the previous renderer, OAM changed in 66 frames, starting at frame
7130; video changed in 38 frames, and CGRAM was identical throughout.
There were 39 raised vehicle clipping limits in the replay. This
confirms the affected path is exercised, but is not an independent DSP-4
hardware oracle or proof that every flickering vehicle is corrected.

Diag1/2 adds `[snes-dsp4-sprites]`: raised vehicle clip limits, candidate
mask sprites, entries rejected by the existing tile budget and entries
hidden by the clip. No counters in release. The counters help distinguish
projection/occlusion from sprite overflow in subsequent target reports.


## Complete DSP-4 save states and sprite budget correction

The v1 DSP4 blob is 4721 bytes, including command/resume label, both
byte phases, data register, road interpolation, output packet, high OAM
table and scanline counters. Store it inside the last 8192 bytes of the
legacy SRAM snapshot, which is reserved for DSP4 only after checking that
no addressable cartridge SRAM overlaps. Never copy the reserved tail into
live SRAM or battery saves. The PS2 bank header, CRC, compression and
payload size are unchanged; other cartridges' saved bytes are unchanged.
Reject missing/invalid chip data before changing CPU or other core state.
The existing audio mixer legacy-state limitations remain.

Command 09 used to check a mask and its overlapping vehicle sprite
individually against the same old line count. Both could pass but jointly
exceed the 33-tile HLE budget. Check the combined interval before emitting
either sprite, without raising/removing SNES limits, changing the hill
clip rule or patching the ROM. Synthetic tests fill an overlap to 32
tiles then reject an additional mask+sprite pair of two 8px entries;
the old check admitted both. The 9000-frame private-cart replay showed
PPU range/time counts changing from 5500/330 to 5016/0. Counts are
scanline diagnostics, not unique frames or cars. The observed overflow
is fixed; the user's distant-vehicle flicker and ramp behavior still
need target visual confirmation.

## Vehicle vertical projection and backdrop diagnostics

The previous command 09 view parser consumed a zero lift word as a group
separator. A nonzero signed lift instead looked like a tile header and
could consume the following attribute and entry words incorrectly. Read
the lift and attribute explicitly after the projection reply. Include
the vertical component of the impact displacement in the projected Y;
retain the existing crest clipping and line budgets. The DSP4 v1 state
size remains unchanged; resume labels 21 and 22 describe the new input
phases. Regression vectors cover nonzero lift, impact, the output
packet/high table, and restoring at both new phases. For the projection
sequence, compare Snes9x DSP4_OP09 (dsp4.cpp, vehicle branch);
the StackBlender HLE is otherwise retained.

The admission update loop now clips its range once per sprite, instead
of checking the bounds on every line. This changes no tile counts.
Diagnostic builds distinguish vehicle entries rejected by the budget
from those rejected by clipping, and report nonzero lift words. In the
9000-frame private-cart replay there were 44,699 vehicle entries,
2,239 rejected by the budget and 241 by clipping; those are entries,
not cars or frames. The replay did not send a nonzero lift, so the
ramp fix is validated synthetically and still needs target gameplay.
Zero PPU time-over events were observed; range-over remains possible.

The [snes-backdrop] diagnostic records raw CGRAM[0], fixed color, changed
writes to the backdrop (direct versus redirected), and the requested
palette index and beam position of the last change. No palette writes
are suppressed and no color is forced. The first track description
showed black in the private-cart host replay; the second-track blue
report still needs a corresponding save state / target capture.

## Viewport admission and missing palette-bus data

OP09 now tests the supplied viewport before allocating OAM entries,
including rejecting the entirely invisible X=256 position. Partially
visible sprites and clip masks remain valid. The 128-entry OAM and
33-tile HLE budgets are retained. A synthetic test checks both screen
edges and the high-table slot count; the chip state format is unchanged.

In a 9000-frame private-cart replay, vehicle entry/budget-rejected counts
changed from 44699/2239 to 44612/2135; PPU range/time-over scanline counts
changed from 5130/0 to 5091/0. The race state diverges after OAM changes,
so these are diagnostic counts, not matched visual proof of flicker removal.

A renderer can return an unknown CGRAM bus address instead of a fabricated
palette index zero when a scanline was not composed (black or cached line)
or its indices were replaced by the pseudo-hires transient CLUT. In that
case the timed port falls back to CGADD; this is an approximation, not
cycle-exact bus emulation. A genuinely rendered index zero still redirects.
Low-byte writes never need to resolve the bus address, since they only
latch a byte. Tests cover unknown and known-zero cases. The GS diagnostic
also counts dark blue backdrop samples separately from bright blue; neither
count alone proves a rendering fault.

The fourth-planet grass and the post-race planet screen still need a
matching reproduction on the target; do not claim that either is fixed.
