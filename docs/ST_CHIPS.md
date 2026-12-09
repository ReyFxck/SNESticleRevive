# SETA special chips

Built on the restored stable PS2 core. No other emulator code,
firmware, or commercial cartridge ROM is included. No PPU or audio changes.

| Chip | Cartridge | Current backend |
| --- | --- | --- |
| ST010 | F1 ROC II / Exhaust Heat II | All eight commands implemented (HLE) |
| ST011 | Hayazashi Nidan Morita Shogi | NEC firmware interpreter (experimental) |
| ST018 | Hayazashi Nidan Morita Shogi 2 | ARM firmware interpreter (experimental) |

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

## ST011 and ST018

The shogi engines are firmware-driven, unlike the eight-command ST010.
The Revive includes original instruction interpreters written from the
public CPU specification and direct firmware traces. Neither interpreter
contains or ships any original firmware or other emulator source code.

Put the corresponding **little-endian raw combined** firmware beside the
Revive ELF (not inside a game ZIP). An incorrect size or missing file produces
a load error instead of silently starting a nonfunctional cartridge.

| File | Bytes | Reference SHA-256 |
| --- | ---: | --- |
| `st011.rom` | 53248 | `8b2b3f3f3e6e29f4d21d8bc736b400bc988b7d2214ebee15643f01c1fee2f364` |
| `st018.rom` | 163840 | `6df209ab5d2524d1839c038be400ae5eb20dafc14a3771a3239cd9e8acd53806` |

ST011 implements the NEC uPD96050 ALU, load, multiply, jump/call/return,
shared 4 KiB RAM, and 8/16-bit DR/SR transfers. Firmware runs in bounded
scanline slices with immediate host I/O and idle wait-loop termination.

ST018 implements the ARMv3 integer instruction families used during
observed firmware boot and diagnostic/board-upload commands (conditional
execution, barrel shifter, ALU, PSR access, multiply, SWP, branches,
single/block transfers), a 16 KiB internal RAM, program/data ROM, and
the $3800/$3802/$3804 byte mailbox. Idle loops are skipped only for the
verified reference firmware. Unsupported instructions stop the chip and
are logged on diagnostic builds. Exception modes, interrupt handling,
serial pins and exact timer/mailbox timing are not fully modeled.

Both cores save pointer-free execution state and pending transfers inside
reserved space in the existing state payload; they validate firmware
identity on restore without changing the global state size. Ordinary
cartridges and DSP-4 keep their previous state layout. Firmware is allocated
only when that cartridge is loaded and freed on unload.

Validation with reference firmware (not retail games):

- ST011 initial ready handshake, commands 01/04/05/06/07/0E, and transfer
  of all 128 synthetic board bytes.
- ST018 F1/F2 firmware memory self-tests complete successfully in sequence;
  F3/F4 reproduce all 163840 reference bytes; AA uploads 97 synthetic
  board bytes with the correct countdown acknowledgments.
- Both chips have ROM-free synthetic tests for ports, reset, save/restore
  and isolated S-CPU bus mapping. These are included in CI.

This is an experimental playable-backend milestone, not a claim of retail
game compatibility, cycle accuracy or real PS2 frame-rate validation.
Use DIAG1 with the two shogi cartridges and report the actual behavior.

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

- [ARM60 datasheet](https://3dodev.com/_media/documentation/hardware/arm60_datasheet_-_zarlink_semiconductor.pdf) — ARM instruction encoding and execution semantics.

## Regression tests

`bash tools/st010test/test.sh` exercises commands, integer edge cases, bounds
and handshake. It includes 80 synthetic firmware-oracle cases covering
all eight commands, comparing a 64-bit FNV-1a hash of the entire 4 KiB
RAM after each operation, with no reference ROM required. The original
host-side model was additionally used to compare 2,250 generated inputs.
ROM Lab self-test exercises cartridge detection, mapped bank mirrors,
commands 04/05/06 over the S-CPU bus and save/restore.

Run `bash tools/setatest/test.sh` (no firmware needed). With personally supplied
reference firmware, run `bash tools/setatest/test.sh /path/to/st011.rom /path/to/st018.rom`.
