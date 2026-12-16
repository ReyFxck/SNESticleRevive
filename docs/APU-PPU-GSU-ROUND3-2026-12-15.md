# APU, PPU and Super FX — round 3 (2026-12-15)

Base: the PCSX2 diagnostic game matrix on 0e087173 and lab updates on
80b83641. No frameskip, DSP-4 modifications or new audio-backend options.

## Accepted changes

- SPC700 `MOV1 mem.bit,C` (CA): six cycles, not five. Added a test of
  the instruction's cycle budget, memory update and PC progression.
- Physical BG CHR cache: decode and reuse canonical 8bpp rows as well as
  2bpp/4bpp. Palette and priority remain outside the cache. Horizontal
  flip, all four plane pairs, per-row invalidation and VRAM wrap are
  covered. Additional static cache storage: 74,752 bytes. This targets
  the Mode 3 EarthBound introduction; native speedup is not established.
- Super FX: make long complete-word stores eligible for aligned wide
  stores after a bounded scalar prefix. Never align down, include the
  pending final byte, or change the existing optional MMI build flag.
  This targets stream stores, not every Super FX instruction.

## Validation

- Independent SingleStepTests/spc700 vectors: 256,000 cases, 1,000 per
  opcode. Baseline 253,000 matching; after the MOV1 correction 254,000
  matching. The remaining 2,000 EF/FF cases differ in the emulator's
  deliberate repeating-halt representation and cycle budget; those
  semantics were not changed. The external vectors and ROMs are not
  included in this repository.
- SPC hotpath: 18,432 cases and 2,994 I/O events; BRR 131,072 blocks and
  overlapping cases; BRR cache and Gaussian quartet tests passed.
- PPU hotpath: 24,576 randomized 2/4/8bpp scanlines including normal,
  flipped, transparent, priority and guard cases. CHR range invalidation,
  DMA/HDMA and other existing PPU hotpath tests passed.
- GSU differential suite: identical architectural snapshots at
  diagnostics 0, 1 and 2. Packed word writes: 16,640 alignment and guard
  cases passed; plane packing tests also passed.
- Portable ROM Lab: 2,600 frames per game (Tales, Star Fox, EarthBound).
  All 7,800 deterministic checkpoints match the baseline. This
  preserves compatibility through the tested interval, including the
  pre-existing Tales stall; it is not a claim that the stall is fixed.
  Single host runs show only small timing differences and cannot establish
  a PS2 FPS improvement.

## Tales investigation — unresolved

The first demo stall reproduces in the portable core and PS2 guest.
At the start of the divergence an indirect SPC700 control transfer
reads an unexpected music command, jumps outside the normal program
and the CPU eventually waits for an APU response. Disabling WRAM poll
acceleration and plain-word shortcuts did not remove the stall.

Experimental changes moving SPC memory callbacks to their bus-cycle
positions allowed the game to pass the first demo stall but a later
APU/CPU stall reproduced by 6,000 frames. Shifting CPU/APU port timing
alone did not solve it. These experiments are intentionally not shipped:
a later stall means the root cause remains unproven. The known MOV1
cycle correction alone does not resolve this title. The next work is a
cycle-accurate CPU-to-SPC event/port and upload trace, including the
separate New Game/name-entry route.

No proprietary game data, BIOS, private traces or ROM images are included.
PCSX2/physical PS2 performance and the hardware-specific Star Fox release
report require fresh native testing with the new build.
