# SETA special chips

First stage, built on the restored stable PS2 core. No other emulator code,
firmware, or commercial cartridge ROM is included. No PPU or audio changes.

| Chip | Cartridge | Current backend |
| --- | --- | --- |
| ST010 | F1 ROC II / Exhaust Heat II | Experimental partial command HLE |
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
06 (multiply), 07 (176-line raster matrix), 08 (rotation). Angle and scale
tables are documented device data; no floating point is used on the PS2.
04 (uncertain distance calculation) and 05 (opponent driver calculation)
remain unimplemented rather than guessing their results. These commands
leave output unchanged and clear the busy bit; diagnostic builds log the
first encounter as `[st010] unimplemented op=XX`.

This is **not** a claim that the racing game is playable yet. No retail
ROM or physical PS2 has been tested. The goal is to establish isolated
command and cartridge-bus behavior first.

## Sources

- [Super Famicom Development Wiki: ST010](https://wiki.superfamicom.org/st010) —
  published command layouts and measured lookup values (Overload, Dr.
  Decapitator, byuu, and other hardware-documentation contributors).
- [SNES Central: SHVC-1DS0B-20](https://snescentral.com/pcbboards.php?chip=SHVC-1DS0B-20)
  — cartridge PCB and address ranges.
- [Fullsnes](https://patrickjohnston.org/ASM/ROM%20data/snestek.htm) — cartridge
  header types, ST010 and ST018 hardware protocol.

## Regression tests

`bash tools/st010test/test.sh` exercises commands, integer edge cases, bounds
and handshake. ROM Lab self-test exercises cartridge detection, mapped
bank mirrors, command execution over the S-CPU bus and save/restore.
