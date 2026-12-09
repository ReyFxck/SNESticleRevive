# MSU-1, Sufami Turbo and adaptive SNES peripherals

These are initial implementations, with synthetic host fixtures. Actual cartridge
software and PS2 device/filesystem performance still need verification. No game,
BIOS, music or other copyrighted media is shipped.

## MSU-1
Open a patched SNES game normally. Keep its uncompressed media beside it, e.g.:
- game.sfc (or game.zip)
- game.msu (can be empty for audio-only packs)
- game-1.pcm, game-2.pcm, ... (MSU1 header + 44.1 kHz signed 16-bit stereo)

The expansion registers are exposed only if the matching .msu file opens.
Data and PCM use separate 4 KiB read caches; track files are streamed rather
than loaded into RAM. The PCM is resampled and mixed with the existing SPC
audio, including the guest volume and looping. Save states include logical
stream position; keep the media attached when restoring. Busy flags currently
use synchronous file I/O, and audio command timing is frame/mixer-block based.
Throughput/seek latency and large-file limits depend on PS2 storage and drivers.
Ordinary cartridges do not execute the additional mixer path.

## Sufami Turbo
Place a legal dump of the 256 KiB BIOS named stbios.sfc beside a mini-cart,
e.g. game.st. Open the mini-cart, not the BIOS. An optional game.slotb.st
is loaded into slot B. Both slots have independent SRAM address spaces,
persisted in the same game save. Combined BIOS+cart images with 1 MiB
slot windows are also recognized. BIOS and mini-cart signatures and sizes
are checked; this does not embed or distribute a BIOS.

## Automatic input
The internal ROM title selects known mandatory/special controller games.
Other games retain standard pads and the existing connected-pad multitap.
Use System / Tools to manually cycle controller mode if recognition misses a
translation or if an optional peripheral is desired.

- Mouse: left stick moves, Cross/Circle click.
- Super Scope: stick/D-pad moves persistent aim; Cross fires, Square cursor,
  hold R1 for turbo, Triangle pause, L1 offscreen.
- Justifier: stick/D-pad aims, Cross shoots, Start starts. A second connected
  pad controls the second gun.
- NTT Data Keypad: ordinary pad normally; hold L3 and use Up/Right/Down/Left
  for 0/1/2/3, Triangle/Circle/Cross/Square for 4/5/6/7, L1/R1 for 8/9,
  Select/Start for */#. Hold R3 + Cross/Circle/Start for dot/clear/end.
  This implements the keypad, not the NTT communication modem.
- Twin Tap (experimental): Cross and Circle represent the two quiz buttons
  on each connected pad. The remaining undocumented bits are treated as
  ordinary controller bits; compatibility with real quiz games is unverified.

The Scope optical counter includes the sensor offset and follows the WRIO
latch enable. Non-turbo fire and pause are edge-sensitive. The scope menu
can also be switched manually. Scope brightness timing and real game
calibration remain to be verified.

Hardware protocol references (not emulator implementations):
- https://snes.nesdev.org/wiki/Super_Scope
- https://snes.nesdev.org/wiki/NTT_Data_Keypad
- https://snes.nesdev.org/wiki/Twin_Tap
- https://problemkaputt.de/fullsnes.htm
