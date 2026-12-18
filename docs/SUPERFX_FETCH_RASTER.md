# SuperFX cache-range and texture-raster experiments

This round keeps the measured interpreter as the default; the two new
backends are independently opt-in (`SNGSU_FETCH_RANGE`, `SNGSU_TEXTURE_KERNEL`).
The changes do not affect DSP-4, RF-AUDS2, frameskip or the SNES CPU/PPU.

## Native comparison before this round

PCSX2, native PS2 Diag1 ELFs, same Star Fox startup source frames 121–1440,
59,583,592 retired GSU instructions, all 12 CPU/SPC checkpoints identical.
Times are Emotion Engine cycle counts / 294.912 MHz per source frame,
not the PC emulator's wall-clock FPS.

| Backend | Core ms/frame | GSU ms/frame |
| --- | ---: | ---: |
| Restored interpreter / O2 | 26.878 | 13.278 |
| Direct native traces | 27.872 | 14.224 |
| O3 compiler | 27.340 | 13.729 |
| Os compiler | 30.975 | 17.423 |
| Local prefix state | 28.321 | 14.755 |

The direct JIT, alternative optimization levels and local prefix state
are not selected by default. Their build commands remain available.

## Candidates

* A live fetch proof spans a fully valid 512-byte cache, a valid group of
  four lines, or an individual line. Uncached spans are bounded by the
  actual power-of-two mirror and excluded cache interval; CACHE/LJMP
  invalidate the proof. No stale copy of mutable RAM is retained.
* The raster kernel recognizes a cached generic texture-address,
  two-accumulator, GETC, LOOP/PLOT sequence, decodes register operands,
  rejects incompatible prefixes or cache lines, preserves the ROM
  latency and pixel writes, and leaves partial or final iterations to
  the reference decoder. It is not keyed to a game or guest address.
  Deep diagnostics keep the reference opcode implementation.
* Run `bash tools/superfxtest/test_raster_variants.sh`: default/range/
  texture/both, diagnostic levels 0/1/2, deterministic architectural
  state hashes, including 2,430 fetch boundary cases and 8,640 raster
  cases (two snapshots each). All 12 combinations matched locally.
* Private host-core replay: both candidates matched the default across
  8,700 frames with scripted input and 1,200 frames starting from a
  gameplay checkpoint. The raster backend executed 1,756,130 guest
  instructions in 28,162 entries in the latter run. Timings from this
  portable execution are not PS2 performance measurements.

Native variants: `diag1-gsu-range` and `diag1-gsu-texture`.
No commercial ROM, BIOS, save state or screenshot is included.

## Native candidate results, startup

Measured against the restored interpreter on 1,320 source frames.
Both retain 59,583,592 retired instructions and all 12 CPU/SPC checkpoints.

| Backend | Core ms/frame | GSU ms/frame |
| --- | ---: | ---: |
| Range | 27.275 | 13.640 |
| Texture | 26.888 | 13.301 |

The range candidate is slower on this workload; the texture kernel did
not execute in the startup window. Neither is promoted on this evidence.
The earlier result that appeared to be gameplay was actually startup:
the frontend explicitly refused SuperFX snapshots. Do not interpret
that as an in-stage EE measurement.

## SuperFX checkpoint support

The GSU now has a fixed 1 KiB versioned snapshot in the unused end of the
existing 256 KiB SRAM snapshot. Register state, status/ALT/operand latches,
cache and valid-bit mask, prefetch byte and cost, RGB indices and pixel
cache, buffered ROM/RAM events and clock debt are captured. Host
addresses, JIT code and diagnostics are not persisted. The existing
SnesStateT size and non-SuperFX state layout are unchanged. Live SRAM
is restored without copying the reserved bytes; if addressable cartridge
RAM would overlap the slot, the frontend refuses the save. Older
SuperFX checkpoints without the marker are rejected rather than resumed
with a reset coprocessor.

Restoration revokes S-CPU borrowed cartridge pages and rebuilds GSU
program-bank bindings, then refreshes the shared IRQ line. Snapshot
tests cover 512 cases and 4,608 continued master-clock slices, including
pixel and bus events and invalid marker rejection. All 12 A/B variants
passed. ROM Lab self-test passed. Tales of Phantasia and EarthBound
600-frame host comparisons were unchanged.

Private Star Fox checkpoint at frame 7500, 1,200 neutral resumed frames
vs uninterrupted execution: CPU, SPC, IO, DMA, PPU, SRAM, video and
all other reported non-timing fields except the DSP/whole-state hash
match. The legacy audio snapshot omits some DSP mixer transients;
DSP and whole-state hashes differed for 42 frames and then matched
exactly. Audio serialization was not modified in this GSU-only round.
The checkpoint must still be verified on the native PS2 build.
