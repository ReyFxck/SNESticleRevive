# Super FX structural hotpaths and raster correctness

Overlay on the previous SuperFX-Mode2-Cache-Integration follow-up.
Preserve @yan00png's original Super FX restoration contribution and its
credits. No frontend, GS video mode, save-state format, audio rate,
frameskip, guest clock, ROM-specific speed hack or HDMA timing change.

## Changes

- GSU: aligned cache fills for power-of-two ROM/RAM mirrors; INC/DEC
  directly update ordinary registers while retaining R14 ROM-buffer
  effects. Specialize 2/4bpp full and partial pixel cache flushes, keeping
  sequential alias ordering, pending last write and emulated clocks.
- S-CPU: inline the common execution body into the one-instruction path,
  fail fast on non-poll opcodes in WRAM, and use constant divisors for
  the common GO poll periods. Preserve interrupt and bus checks.
- MDMA: borrow contiguous CPU-mapped sources (one page and one 16-bit
  bank) for incrementing mode-1 VRAM uploads outside restricted display.
  For canonical Super FX SRAM, synchronize the GSU and its timed RAM
  buffer before borrowing, deny direct access during GSU RAM ownership,
  and fall back on mirrors/wraps, other traps, SA-1 and exact-bus paths.
  Retain the same transfer chunk, latch and cycle accounting.
  On little-endian hosts, copy changed VRAM words in one memcpy after the
  unchanged prefix check. Diagnostic: [snes-dma-copy] direct-vram-bytes.
- Mode 2 cached rows are consumed directly by the compositor, avoiding
  the 264 pixel bytes plus two mask copies per hit (up to 328 bytes).
  Cache plane storage is 16-byte aligned for EE MMI loads. The scratch
  row is invalidated on a hit so a later miss rebuilds its descriptors.
- Correct a pre-existing regression discovered by alternating Mode 2
  with Mode 1/5: disable only the short horizontal overlap reuse for
  native Mode 5 hires pairs. Full-line caching remains active; normal
  Mode 1 horizontal overlap remains active. Previous code independently
  reproduced the mismatch at map=0, frame=46, line=204.

## Validation

- ROM Lab production, diag1 and diag2 configurations: all self-tests
  passed, including 86,016 exact warm/cold/disabled Mode 2 raster line
  comparisons with mode switches and 504 direct/trapped DMA cases.
- Synthetic GSU bus ROMs with/without SRAM->VRAM upload (both Star Fox and
  generic mapper profiles): expected SRAM and VRAM CRCs match baseline.
- GSU differential normal/deep: 32,768 opcode cases / 294,912 snapshots,
  16,384 memory/pixel cases / 49,152 snapshots, 14,080 operand edge cases /
  28,160 snapshots. All digests agree. 100,000 GO batch states per mode.
- Native GO polling: 1,536 identical frame checkpoints; timer IRQ/NMI:
  120; Super FX synthetic hotpaths: 32; CPU/HDMA A/B: 160. 128 beam poll
  phases. CPU arithmetic, interrupt timing, open bus and block moves pass.
- PPU/HDMA, DMA A-bus mapping, SPC timers and physical memory, OBC1 and
  mixer feedback fixtures pass. VU0 shadow portable model: 67,504 pixel
  and priority comparisons. No new VU execution path enabled.

Seven interleaved host benchmark medians (positive = less time):

| GSU workload | CLSR=0 | CLSR=1 |
| --- | ---: | ---: |
| Mixed | +0.65% | +1.29% |
| Operands | -0.61% | -0.90% |
| Pixels | +2.57% | +5.65% |

Deep counters: mixed -0.47/-0.28%, operands +0.57/+2.16%, pixels
-0.43/+0.77%. These are host CPU times, not PS2 FPS. The mixed raster
fixture remains slower with Mode 2 caching than without on the host;
retain existing target-validated policy and compare on PS2. No EE
toolchain was available here, so ELF compilation and actual EE/GS/VU
performance require the GitHub CI and target test.

Recommended: diag1, same Star Fox scenes/settings, frameskip off.
Compare GSU/CPU, DMA ticks and direct-vram-bytes, PPU BG restore/CHR/map,
overall capacity, audio and raster stability. Use the same frame range
rather than comparing different gameplay scenes.
