# DSP-3 (SD Gundam GX)

This experimental high-level backend is independent of external firmware.
It executes command-level integer routines directly, not NEC instructions
on the PS2. No executable DSP firmware or other emulator code is included.
The chip's measured 1024-word lookup table is from the published hardware
documentation by The Dumper and Overload, whose research page permits
redistribution with credit. It is not a separate ROM file.

| Command | Function | Status |
| --- | --- | --- |
| 03 | Cell offset | Implemented |
| 06 | Grid dimensions | Implemented |
| 07 | Adjacent cell (hex-grid wrap) | Implemented |
| 18 | Bitmap to bitplane | Implemented |
| 38 | Shannon-Fano/LZ stream | Implemented |
| 3E | Start cell | Implemented |
| 0F | RAM self-test response | Implemented |
| 1F | Data-table transfer | Implemented |
| 2F | Hardware version | Implemented |
| 02 | Coordinate list / clipping protocol | Tested for four list slots |
| 10 | Coordinate-list initialization | Implemented |
| 1E | Hexagonal pathfinding | Implemented, including incremental searches |

Unknown commands or malformed compressed streams return to the command
boundary and are reported by diagnostic builds. The backend is **not**
a claim of full game compatibility yet. All documented commands now have
a functional HLE path; no retail cartridge or physical PS2 was tested.
The pathfinder uses six triangular local sectors and the original ordered
relaxation (not Dijkstra). Supports radii up to 11, the capacity of the
physical packed map. Radius 1 or 2 is bounded in HLE but not verified against
firmware, which did not complete in the oracle instruction budget. Larger or
invalid ranges are rejected instead of corrupting adjacent DSP state.

The mapped DR/SR windows are banks 20–3F and A0–BF at 8000–BFFF and
C000–FFFF respectively, as documented for the SHVC-1B3B-01 board.
The USF1 request bit and low/high byte transfer state are preserved.
The streaming decoder holds bounded tables and a small bit reservoir,
and produces one response at a time rather than allocating a
decompressed buffer. Save states include the partially received word,
decoder tables, path costs, terrain flags, sector origins, remaining symbols and pending output in unused SRAM
payload space; ordinary games keep their existing state layout.

## Tests

`bash tools/dsp3test/test.sh` needs no firmware. Tests geometry, bitplane
conversion, literal and 8/12-bit LZ output, status, complete lookup table
transfer and continuation from mid-word save state. ROM Lab checks cartridge
recognition, DR/SR mirrors, regular ROM outside the DSP window and save/load.

An optional independent functional comparison runs a host NEC instruction
model on a personally supplied raw little-endian DSP-3 microcode file
(8192 bytes; reference SHA-256
`0971b08f396c32e61989d1067dddf8e4b14649d548b2188f7c541b03d7c69e4e`).
Run `bash tools/dsp3test/test.sh /path/to/dsp3.rom` on a development host.
This is solely a test oracle, not a runtime requirement.
The comparison passed 300 cell/start/neighbor commands, 200 bitmap
blocks, all 1024 published table words, identification/self-test and 120
generated valid Shannon-Fano/LZ streams, checking every data and status byte.
The additional coordinate-list protocol was derived from the original instruction
trace, with 200 randomized origin/coordinate/list-slot cases, including rejected
coordinates, initialization and the end marker. Full retail gameplay remains
unverified; out-of-range list indices are rejected rather than emulating RAM corruption.
Pathfinding passed 120 randomized complete maps (radii 3–11),
240 incremental maps with independent input/output ranges, randomized
terrain/cost bytes and wrapped board edges, checking every data/status byte.
A firmware-free regression fixture compares both path streams to recorded
hashes and resumes a partial cell from a save state.

## Sources

- [Overload and The Dumper: DSP3 hardware research](https://www.crazysmart.net.au/dsp/dsp3.html)
- [Fullsnes hardware specifications](https://patrickjohnston.org/ASM/ROM%20data/snestek.htm)
- [Caitsith2 DSP hardware research](https://www.caitsith2.com/snes/dsp/)
