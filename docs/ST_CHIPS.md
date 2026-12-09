# SETA special chips

First stage, built on the restored stable PS2 core. No other emulator code,
firmware, or commercial cartridge ROM is included. No PPU or audio changes.

| Chip | Cartridge | Current backend |
| --- | --- | --- |
| ST010 | F1 ROC II / Exhaust Heat II | All eight commands implemented (HLE) |
| ST011 | Hayazashi Nidan Morita Shogi | Header recognition only |
| ST018 | Hayazashi Nidan Morita Shogi 2 | Header recognition only |

## ST010

The board has an internal 4 KiB battery-backed RAM, mapped through
$68-$6F and $E8-$EF, lower 32 KiB of each bank. The raw processor port
window ($60-$67 and $E0-$E7:0000-3FFF) currently exposes an HLE-ready
response; individual NEC register transfers and execution timing are not
implemented. The SRAM handshake uses command byte $20 and execute bit
7 of byte $21. The HLE is synchronous; all command inputs/outputs and
guest state live in SRAM, so no incompatible savestate extension is needed.

Implemented: 01 (heading), 02 (driver ranking), 03 (coordinate scaling),
04 (fixed-point approximate distance), 05 (opponent steering, speed,
coordinates and waypoint updates), 06 (multiply), 07 (176-line raster
matrix), 08 (rotation). No floating point or firmware interpreter is used
on PS2. Supported commands clear both command and status bytes; unknown
commands leave outputs unchanged and clear busy.

The original ST010 microcode was independently analyzed using a host-side
NEC instruction model derived from hardware documentation, not another
emulator. Its reference dump SHA-256 is
`fa9bced838fedea11c6f6ace33d1878024bdd0d02cc9485899d0bdd4015ec24c`.
The distance calculation uses the actual integer coefficients; driver
updates, ranking limits, heading normalization and raster scratch writes
were also checked against the firmware. Extreme heading input -32768
is bounded in HLE instead of risking a nonterminating normalization.
No cycle-accurate NEC execution or raw register protocol is claimed.

This is **not** a claim that the racing game is playable yet. No retail
ROM or physical PS2 has been tested. The goal is to establish isolated
command and cartridge-bus behavior first.

## Sources

- [Super Famicom Development Wiki: ST010](https://wiki.superfamicom.org/st010) —
  published command layouts and measured lookup values (Overload, Dr.
  Decapitator, byuu, and other hardware-documentation contributors).
- [SNES Central: SHVC-1DS0B-20](https://snescentral.com/pcbboards.php?chip=SHVC-1DS0B-20)
  — cartridge PCB and address ranges.
- [Caitsith2 DSP research](https://www.caitsith2.com/snes/dsp/) — hardware
  microcode research and reference firmware identity. No firmware is distributed here.
- [Fullsnes](https://patrickjohnston.org/ASM/ROM%20data/snestek.htm) — cartridge
  header types, ST010 and ST018 hardware protocol.

## Regression tests

`bash tools/st010test/test.sh` exercises commands, integer edge cases, bounds
and handshake. It includes 80 synthetic firmware-oracle cases covering
all eight commands, comparing a 64-bit FNV-1a hash of the entire 4 KiB
RAM after each operation, with no reference ROM required. The original
host-side model was additionally used to compare 2,250 generated inputs.
ROM Lab self-test exercises cartridge detection, mapped bank mirrors,
commands 04/05/06 over the S-CPU bus and save/restore.
