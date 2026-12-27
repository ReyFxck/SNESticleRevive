# Snes9x-PS2 architecture audit -- 2026-12-27

## Scope and provenance

Reference: MrSlopster/snes9x-ps2, branch ps2-port, pinned at
[f458d17cf2a0](https://github.com/MrSlopster/snes9x-ps2/commit/f458d17cf2a03a022d5b4ebc111e2c11dd02497b).
Compared against the upstream base 1bcc369: 118 commits, 126 changed paths
(74 under ps2/). The full recursive tree contained 1,039 entries. All 126
changed files and 13 additional relevant files were retrieved and checked
against their tree blob IDs. Architecture-wide inventory and targeted
source review of execution, rendering, audio, scheduling, DMA and profiling
were performed; this is not a line-by-line verification of every file.
Revive comparison point: 735b615759556187d0fb68c051a0aadfdf35c32a.

Reference code is subject to the Snes9x noncommercial license
([LICENSE L171-L184](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/LICENSE#L171-L184)); this document records independent findings,
not imported code. Any new implementation must be independent, retain
Revive's license and original core behavior, and not introduce frameskip,
DSP-4 changes or replacements to RF-AUDS2.

## 1. Where the PS2 resources actually run

| Resource | Observed role in reference port |
| --- | --- |
| EE/R5900 | 65816, SA-1, SPC700 and GSU execution; native scalar JIT paths and fallbacks; scheduling and graphics command setup |
| MMI | Tile conversion/transpose and S-DSP arithmetic in selected software paths |
| VU1 | Expand compact tile/sprite/offset-per-tile descriptors and Mode 7 strips into GS packets |
| VU0 | Historical documentation mentions it; no active VU0 instruction path was identified in the audited files at this revision |
| GS | Compose SNES backgrounds/sprites and display the result; fallback paths for incompatible cases |
| IOP/SPU2 | Optional faster audio backend using hardware voices, ADPCM conversion and hardware echo; accurate software audio is a separate mode |

VU1 source: [ps2/ps2_vu1_tiles.vsm L1-L24](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_vu1_tiles.vsm#L1-L24).
MMI examples: [tile.cpp L28-L65](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/tile.cpp#L28-L65), [apu/bapu/dsp/SPC_DSP.cpp L1180-L1225](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/apu/bapu/dsp/SPC_DSP.cpp#L1180-L1225).
No VU1 GSU geometry execution was found. In particular, the Star Fox
optimization in [ps2/ps2_gs.cpp L2378-L2395](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_gs.cpp#L2378-L2395) is for the PPU
Mode 2 offset-per-tile viewport, not an implementation of the game's
polygon renderer. The cartridge GSU still executes integer instructions,
RAM/ROM operations, branches, and PLOT semantics on the EE.

## 2. Super FX / GSU

- The native JIT has a 2 MiB code arena, 256 KiB first-level lookup
  (4096 sets, four ways), 2 KiB hot lookup, and blocks of up to 24 guest
  instructions. Prefixes can be folded into translation, and known blocks
  can be linked directly; guarded fast entries avoid repeated prologues.
  See [ps2/ps2_gsu_jit.cpp L106-L132](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_gsu_jit.cpp#L106-L132),
  [ps2/ps2_gsu_jit.cpp L1293-L1339](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_gsu_jit.cpp#L1293-L1339),
  [ps2/ps2_gsu_jit.cpp L2462-L2524](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_gsu_jit.cpp#L2462-L2524),
  [ps2/ps2_gsu_jit.cpp L2540-L2688](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_gsu_jit.cpp#L2540-L2688).
- Register state can remain live across scanlines. Native GSU fallback
  keeps hot execution state local. PLOT leaf code handles 2/4/8 bpp with
  assembly, including a specialized 4 bpp LOOP/PLOT span.
  See [fxemu.cpp L22-L65](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/fxemu.cpp#L22-L65),
  [fxinst.cpp L4024-L4060](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/fxinst.cpp#L4024-L4060),
  [fxinst.cpp L4866-L4933](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/fxinst.cpp#L4866-L4933),
  [ps2/ps2_gsu_jit_asm.S L325-L670](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_gsu_jit_asm.S#L325-L670).
- Not all code is recompilable: RAM program banks 70–73 are excluded by
  the native path. The reference directly decodes program ROM and has
  different RAM/pixel event and scanline timing organization.
  See [fxinst.cpp L4280-L4389](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/fxinst.cpp#L4280-L4389),
  [cpuexec.cpp L422-L430](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/cpuexec.cpp#L422-L430),
  [fxemu.cpp L211-L249](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/fxemu.cpp#L211-L249).
  Revive models pending ROM/RAM transfers, pixel caches and event/bus
  synchronization explicitly. The difference is not proof of a defect
  in either core; it makes unguarded transplantation and performance
  comparisons without state equivalence inappropriate.

### Existing Revive evidence (older target PCSX2 A/B)

The prior identical-work replay documented in
[SUPERFX_WIDE_JIT_PLOT.md](SUPERFX_WIDE_JIT_PLOT.md) retired 59,583,592
GSU instructions over frames 121–1440:

| Backend | GSU ms/frame | Core ms/frame |
| --- | ---: | ---: |
| Structural interpreter | 13.3917 | 26.9954 |
| Previous linked JIT | 13.6314 | 27.2085 |
| PLOT spans + MMI | 13.2776 | 26.8505 |
| Aggressive wide JIT + PLOT/MMI | 14.5447 | 28.1249 |

These are historical instrumented target PCSX2 measurements, not measured
physical PS2 FPS and not a benchmark of Slopster's fork. They establish
that more native coverage can cost more when dispatch and locality worsen.
Revive release keeps the experimental GSU JIT disabled until actual target
A/B demonstrates a gain at equal guest work and exact checkpoints.

## 3. PPU/VU1/GS and the best bounded offload candidate

The reference streams 16-byte tile/sprite descriptors through VIF1 UNPACK
and emits four packed GS registers per sprite with VU1 XGKICK (Path 1).
Batches support up to 80 tiles. Mode 7 uses 32-byte strip descriptors,
up to 48 per batch. VIF1 double-buffering and Path2 commands are coordinated
with the final Path3/video transfer.
See [ps2/ps2_vu1_tiles.vsm L1-L24](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_vu1_tiles.vsm#L1-L24),
[ps2/ps2_gs.cpp L35-L109](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_gs.cpp#L35-L109),
[ps2/ps2_gs.cpp L280-L358](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_gs.cpp#L280-L358),
[ps2/ps2_gs.cpp L2981-L2997](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_gs.cpp#L2981-L2997),
[ps2/ps2_video.cpp L545-L565](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_video.cpp#L545-L565).
Its GS eligibility and readback comparison paths cover more cases than
older README descriptions: [ps2/ps2_gs.cpp L3376-L3410](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_gs.cpp#L3376-L3410),
[ps2/ps2_gs.cpp L4212-L4250](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_gs.cpp#L4212-L4250).

**Correction (2026-12-27 integrated round):** the referenced quad
staging and snppu_gs.c/.h were present in a stale local source snapshot,
not in the actual main branch at the audited revision. The active renderer
finalizes raw carrier pixels on the EE and stages three rows in scratchpad
for GIF uploads in snppublend_gs.cpp. The 80-byte A+D versus 16-byte
descriptor comparison describes the historical removed quad tier, not
current Revive traffic. Do not resurrect that tier without revalidation.
The independent VU1 prototype now uses four prepacked 32-bit register values
per input descriptor and produces a 32-byte REGLIST payload (not the
reference port's packed 64-byte output), with no game-side XGKICK pending
native readback validation. See
[NATIVE_PARALLEL_PROBE_2026-12-27.md](NATIVE_PARALLEL_PROBE_2026-12-27.md).

## 4. Main CPU and SA-1

The reference 65816 JIT has a 2 MiB arena and 8192 four-way sets, short
blocks (up to ten guest instructions), direct jump paths and guarded RAM
accesses. The scratchpad holds the lower 8 KiB of WRAM plus JIT lookup/
opcode data. References: [ps2/ps2_jit.cpp L132-L140](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_jit.cpp#L132-L140),
[ps2/ps2_jit.cpp L614-L650](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_jit.cpp#L614-L650),
[ps2/ps2_spad.cpp L1-L12](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_spad.cpp#L1-L12),
[memmap.h L20-L95](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/memmap.h#L20-L95).
Revive instead uses hand-written EE interpreter assembly and already has
scratchpad allocations for SPC/renderer and lookup data. The scratchpad is
only 16 KiB; do not blindly reserve another 8 KiB or overwrite these users.

The SA-1 JIT has a separate 512 KiB code arena, 512 four-way cache, up to
24 guest operations, direct IRAM, BWRAM/bitmap and math-register handling,
and native links. Its scheduler considers available master cycles, idle
state, mapped PC, and IRQ/timer checks. See
[ps2/ps2_sa1_jit.cpp L130-L134](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_sa1_jit.cpp#L130-L134),
[ps2/ps2_sa1_jit.cpp L401-L529](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_sa1_jit.cpp#L401-L529),
[ps2/ps2_sa1_jit.cpp L1150-L1247](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_sa1_jit.cpp#L1150-L1247),
[ps2/ps2_sa1_jit.cpp L1310-L1326](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_sa1_jit.cpp#L1310-L1326),
[ps2/ps2_sa1_jit.cpp L1823-L1971](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_sa1_jit.cpp#L1823-L1971),
[sa1cpu.cpp L514-L522](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/sa1cpu.cpp#L514-L522).
Revive independent candidates are IRAM/math hot accesses and safe native
block links within scheduler/event bounds. Measure the actual hot access
mix rather than assuming that a larger JIT is faster.

## 5. SPC700, S-DSP, audio, DMA and HDMA

The reference can defer and combine SPC execution until a synchronization
boundary (ports, reset, state): [apu/apu.cpp L318-L446](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/apu/apu.cpp#L318-L446).
Its timer handling and idle detection are specialized
([apu/bapu/smp/timing.cpp L1-L130](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/apu/bapu/smp/timing.cpp#L1-L130)).
The short SPC native block design is not automatically a win: the reference
notes report a historical F-Zero regression of 0.60 ms with SMP JIT and
increased I/D misses ([AGENTS.md L165-L175](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/AGENTS.md#L165-L175)). Current config enables
the JIT, contrary to that older opt-in note.

The fast audio path uses SPU2 voices and translated BRR/ADPCM, with hardware
echo in the current source: [ps2/ps2_spu.cpp L142-L162](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_spu.cpp#L142-L162),
[ps2/ps2_spu_core.cpp L322-L324](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_spu_core.cpp#L322-L324), ps2/snesspu/snesspu.c.
It is not the same S-DSP implementation as the more accurate software mode.
This does not diagnose the Revive's intermittent clicks. Keep RF-AUDS2
unchanged; separately compare exact pre-RF PCM continuity, producer/
consumer counts and IOP/SPU2 queue measurements.

The reference DMA and HDMA paths batch safe memory/VRAM operations while
respecting event boundaries, bank wrapping, and HDMA line state:
[dma.cpp L56-L97](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/dma.cpp#L56-L97), [dma.cpp L687-L950](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/dma.cpp#L687-L950),
[dma.cpp L1976-L2125](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/dma.cpp#L1976-L2125). Revive already has targeted batching;
additional changes need explicit event/IRQ/HDMA address fixtures.

## 6. Physical PS2 measurements and fair comparisons

Important: the reference default settings enable automatic frameskip,
fast SPU2 audio, GS rendering and native CPU/SMP JITs
([ps2/ps2_config.cpp L36-L53](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_config.cpp#L36-L53),
[ps2/ps2_main.cpp L228-L278](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_main.cpp#L228-L278)).
The automatic skip can omit alternate pictures when late. Thus a public
FPS number or video cannot establish identical speed/accuracy. A fair
comparison disables frameskip, uses equivalent audio accuracy and game
scene/input, records emulated VBlanks, actual renderer submissions, game
image updates, clock and workload counters. A game updating its scene
around 20 Hz can still require approximately 60 emulated NTSC VBlanks/s;
do not change the guest clock or drop emulated work to target 20 FPS.

The reference documents physical PS2 hardware performance counters for
F-Zero: approximately 1.75M executed EE instructions, 1.03M issue-cycle
estimate, 2.7M elapsed cycles, ~18k I-cache misses, ~13k D-cache misses,
and roughly 60% stall cycles. These are reported by that project, not
independently reproduced here, and do not describe Star Fox. Its notes
also show code-layout sensitivity and substantial rendering cost with
frameskip disabled. Sources: [AGENTS.md L73-L111](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/AGENTS.md#L73-L111),
[ps2/ps2_prof.cpp L56-L70](https://github.com/MrSlopster/snes9x-ps2/blob/f458d17cf2a03a022d5b4ebc111e2c11dd02497b/ps2/ps2_prof.cpp#L56-L70).
PCSX2 does not reproduce physical hardware PMC results according to the
reference profiler. Revive already contains low-level counter support
(src/common/debug/profctr.*), but should sample counter pairs in bounded
windows with explicit hardware provenance and separate software timing.
Avoid per-opcode PMU overhead and calibrate counter perturbation.

## 7. Ordered experiments and acceptance criteria

1. Obtain repeatable physical EE cycles, instruction counts, I/D misses,
   branch misses and issue/stall evidence for the same Corneria replay.
   Separate GSU, CPU, PPU, APU and GIF/GPU waits. Report PCSX2 separately.
2. Prototype a VU1 sprite-packet expander in isolation first, since the
   old quad staging is no longer active on main. Validate native readback,
   then exact images and EE packet-generation savings before considering
   reintegration. Explicitly test Path1/2/3 fencing and atlas hazards.
3. Compare long-lived GSU CPU state, local event guards, prefix folding
   and linked native exits against the already-optimized interpreter.
   Reject slower candidates even if guest native coverage increases.
4. Apply the analogous measured SA-1 IRAM/math direct access strategy.
5. Keep verifying audio discontinuities and DMA/HDMA timed equivalence.

For each runtime experiment: identical replay/checkpoints and guest work,
no new visible glitches, no frameskip, no DSP-4 changes, RF-AUDS2 preserved,
host tests plus native target A/B, and physical PS2 confirmation before
claims of real 60 Hz performance. No source from the reference was copied.
This is an architecture/profiling audit, not a new executable or a claim
that either chip is already solved.
