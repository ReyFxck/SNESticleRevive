# DSP-4: NEC uPD7725 low-level emulation

This replaces the placeholder left after the ZSNES-derived DSP-4 HLE was
removed. The executor is adapted from the ISC-licensed ares uPD96050/uPD7725
implementation at revision 99a40a48677075c4b6b120ef69c656fe48fbed98.
The original ISC notice is in sndsp4.cpp. No cartridge ROM or firmware is
included.

## PS2 / ARMSX2

Put your own compatible chip firmware dump **next to the game file**, not
inside its ZIP/archive and not next to the ELF unless the game is there too:

| Filename | Size | CRC32 |
|---|---:|---|
| dsp4.program.rom | 6144 | 14B77AE3 |
| dsp4.data.rom | 2048 | EFA8B9B2 |

Alternatively concatenate those two files in that order to produce
`dsp4.rom` (8192 bytes). Little-endian 24-bit program words and little-endian
16-bit data words. The PS2 loader checks both CRCs, including for a combined
file; it rejects incorrect, truncated, old byte-order or wrong-chip firmware.
No firmware download is performed. File I/O follows the same fileXio/hostfs
path as the game. Firmware appended to a game ROM is not supported; keep it
separate to avoid changing cartridge identity and mapping.

Termux verification of a separately obtained compatible dump:

```sh
cd /sdcard/PS2
wc -c dsp4.program.rom dsp4.data.rom
python -c 'import zlib; from pathlib import Path; print(*(f"{zlib.crc32(Path(p).read_bytes()):08X}" for p in ("dsp4.program.rom","dsp4.data.rom")))'
```

Expected output: 14B77AE3 EFA8B9B2. If Python is unavailable, the emulator
performs the same CRC verification at load.

## Timing and performance

- 2048 words of 24-bit program ROM, 1024 words of 16-bit data ROM,
  256 words of data RAM. PC/RP/DP/SP wrap at hardware widths.
- OP/RT/JP/LD decode, signed multiplier, accumulator flags, circular stack,
  data and status ports. Firmware performs the actual game-specific
  geometry and command sequencing.
- 7.6 MHz oscillator, fractional integer PAL/NTSC master-clock conversion.
  Runs to the current S-CPU total counter before each DSP read/write and
  at the scanline boundary. No arbitrary command budget or ready flag forcing.
- Only a taken, side-effect-free self-branch is elided. All elapsed DSP
  instructions remain accounted for; calls are excluded from this shortcut.
- ROM changes discard the previous chip firmware. No DSP-4 executor runs in
  games that do not select it; no changes to SuperFX, PPU, HDMA or audio.
- Save states remain disabled for DSP-4, including direct core restore, until
  a versioned snapshot can serialize its RAM, registers, DR phase and clock.
  Legacy state file size remains unchanged.
- Serial peripheral pins/interrupt details follow the reference executor's
  limitations; not a claim of complete electrical or cycle-level accuracy.

## Validation and diagnostics

`bash tools/dsp4test/test.sh` exercises synthetic microcode (RQM/DRS,
8/16-bit ports, signed multiplier, ALU, call/return, timing and address
mapping). ROM Lab self-test additionally uses a synthetic SNES cartridge to
check the live CPU map, mirrors, timing and firmware unload. Both checks are
wired into CI. For an optional real-firmware smoke test, pass the path of a
canonical combined dump: `bash tools/dsp4test/test.sh /path/to/dsp4.rom`.
This checks firmware identification (command 0014), terminator and five
signed products (command 0000). Neither suite substitutes for racing
gameplay on PS2.

Diagnostic builds log `[dsp4-load]` and `[snes-dsp4]`. The latter reports
firmware CRC, executed and idle-skipped instructions, status, syncs and
average host profiling ticks/percent of total time (overlap with the
existing CPU/HDMA timing categories, not an additional exclusive category).
Collect logs from splash, menus, race start, turns, elevation changes,
branching tracks and split-screen. Do not estimate EE FPS from host timings.

References:
- https://github.com/ares-emulator/ares/tree/99a40a48677075c4b6b120ef69c656fe48fbed98/ares/component/processor/upd96050
- https://github.com/libretro/libretro-database/blob/master/dat/System.dat (firmware metadata)
- https://snescentral.com/article.php?id=0725 (cartridge identity)
