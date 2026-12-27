# Super FX: texture raster event fast path (2026-12-27)

Base: `17bf731de50faffad9f9429f6ec62176adf39451`.

The exact cached texture loop is already enabled by default. A 1,200-frame
Star Fox Corneria diagnostic replay on the base retired 58,482,322 GSU
instructions. The texture kernel retired 1,784,415 of those instructions (28,666 entries).
Optimizing the S-CPU scheduler further for additional counted loop signatures
was tried first: the 1,200-frame replay saved only three active sync calls
(2,205,335 -> 2,205,332), so that trial was discarded.

## What changed

* Keep the texture loop's immutable ROM bank and pixel-mode classification
  outside its iteration; keep X and Y live because either register can be
  an accumulator destination.
* Transparent PLOT increments X without touching the pixel cache. A non-full
  hit in the primary row updates that row directly, including dithering.
  Row changes and completions still use the existing timed PLOT routine.
* A mapped asynchronous ROM fetch always completes during the five cached
  instructions before GETC. With no pending RAM write after the address
  setup, complete the ROM latch directly, preserving address, bank, value,
  valid bit, busy bit and remaining delay. For pending writes, invalid banks
  and irregular ROM mappings, retain the existing event-ordered path.
* Only publish a different PC/pipeline at a partial exit. A complete taken
  iteration preserves the entry boundary. No change to guest clocks, IRQ,
  cartridge memory visibility, or the final non-taken LOOP instruction.

No frameskip, JIT promotion, audio, DSP-4, CPU scheduler or PPU change.

## Validation

* Real user-supplied private cartridge: 7,500 boot/campaign checkpoints and
  1,200 neutral + 1,200 moving Corneria checkpoints identical to base
  (all trace fields except host execution time). ROM/BIOS/state not in Git.
* GSU differential harness: all outputs match previous revision in all
  three debug levels. The expanded texture fixture has 17,280 cases and
  34,560 serialized checkpoints per level. It now covers valid and invalid
  ROMBR, irregular ROM, aliased backing memory, pending writes, same-row
  hits, forced transparent/dither PLOT and row completion.
* Release texture enabled vs disabled: identical differential state
  digests against the scalar decoder.

## Host-only measurements

O2 release ROM Lab, fixed CPU affinity, alternating baseline/new.
Neutral (7 pairs): median 1,665.79 -> 1,723.59 host-core FPS
(0.6003 -> 0.5802 ms/frame, +3.47% throughput).
Movement initially varied (-2.14% across medians while other tests ran).
A dedicated repeat (11 alternating pairs): medians 1,630.80 -> 1,741.65
host-core FPS (0.6132 -> 0.5742 ms/frame), median paired throughput +4.28%.
10 of 11 pairs improved. These are portable-core results, not PS2 FPS.

The standalone synthetic benchmark uses invented data and 500,000 calls
of 128 guest clocks, 5 interleaved pairs, both GSU speeds and 3 POR modes.
All state/RAM digests matched.

| Clocks/fetch | POR | Previous s | New s | Less time |
| --- | --- | --- | --- | --- |
| 1 | 0 | 0.065909 | 0.051818 | 21.38% |
| 1 | 2 | 0.067238 | 0.052388 | 22.09% |
| 1 | 1 | 0.069597 | 0.056441 | 18.90% |
| 2 | 0 | 0.042916 | 0.035625 | 16.99% |
| 2 | 2 | 0.043061 | 0.036068 | 16.24% |
| 2 | 1 | 0.046081 | 0.039090 | 15.17% |

Reproduce from the repository root, with the desired revision checked out:

```sh
g++ -O2 -std=gnu++17 -fwrapv -fno-strict-aliasing -fsigned-char \
  -DSNDBG_LOG=0 -DSNDBG_DEEP=0 \
  -Isrc/snes/core -Isrc/common/base \
  tools/superfxtest/texture_bench.cpp src/snes/core/sngsu.cpp \
  -o /tmp/texture-bench
/tmp/texture-bench
```

Compare only when hashes and the final GO flag match. Run the same fixture
against the base source/header when comparing revisions. This microbenchmark
measures the raster hot path, not the whole emulator.

No EE toolchain, PS2 or PCSX2 executable was available in the local workspace.
CI must build native ELFs; only a repeated target scene with the same
settings can establish the native gain. In particular, this does not
establish 60 FPS on PS2.
