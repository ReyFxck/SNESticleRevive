# Super FX batched GO polling and RAM buffer hot paths

Baseline: the previous SuperFX-Native-Poll patch (see
SUPERFX_NATIVE_GO_POLL.md). Retain @yan00png's timing/reference contribution,
including the DRAM refresh phase fix that restored Star Fox boot.

## Changes

- Recognize the existing native-mode private WRAM LDA $3030 / AND #$20 /
  BNE back loop. Batch multiple complete iterations inside the current
  CPU scheduler slice, including slices that initially enter at AND/BNE.
  Do not batch pending interrupt/DMA/reschedule cases or cross the line
  boundary. Other CPU instructions and cartridges still use their
  established paths.
- Run the GSU until STOP or the batch budget; preserve negative clock
  debt and half-clock remainder. Invert the instruction-start budget
  rule to identify the original LDA/AND/BNE boundary that ran STOP.
  Drain idle buffer events only until that boundary. Preserve CPU
  A/flags/PC/open bus, machine-cycle and ROM Lab instruction counts,
  including the full SFR on LDA when interrupted.
- Preserve the earlier per-opcode polling path for short or ineligible
  slices. Expose batched= in [snes-gsu-poll] in diag1/diag2.
- Share the GSU active-cycle loop. Avoid duplicate stores to pending
  clock counters and inline short fetch/register/memory helpers.
- Word reads use one mirroring/size check for power-of-two RAM, with
  unchanged fallback for null/tiny/irregular RAM. Word writes drain
  the previous buffer, wait the original first-byte latency, commit
  it directly, then queue the second byte.
- Full pixel-cache row flushes directly commit the first bpp-1 planes
  after their exact write latency. The final plane remains buffered;
  partial rows retain original read/modify/write handling. Preserve
  the order of pending ROM events and writes.

## Validation (portable host; no PS2 ELF or gameplay claim)

- 200,000 randomized batch state comparisons (normal and deep).
  Per configuration: 9,712 STOP during LDA, 5,712 during AND,
  8,107 during BNE, 76,469 still GO.
- 688,128 matching internal GSU state snapshots in before/after
  differential tests (opcode/prefix/clock/revision + pixel/word
  memory cases; normal/deep).
- 4,608 identical native polling ROM frame checkpoints in normal,
  light and deep builds. Each diagnostic run observed 1,532,521
  batched CPU opcodes.
- 360 identical periodic IRQ/NMI frame checkpoints in normal/light/deep.
- 17,960 GSU fuzz cases, 98,304 pixel-plane cases, 160 ordinary
  CPU/HDMA frame checkpoints, 128 beam polling phases, both Super FX
  cartridge bus/IRQ fixtures and ROM Lab self-test passed.
- Synthetic long-GO polling test: 120 frames, 7 runs per variant,
  median sum of core_ns. Normal 0.130234 -> 0.123608 s (1.054x);
  deep 0.162700 -> 0.140792 s (1.156x). All deterministic frame
  fields matched across runs. Deep logs batch roughly 349,500 of
  459,100 native polling opcodes per 30-frame window (~76%).
  This measures host execution, not target FPS; ROM Lab retains
  per-opcode instrumentation even in its normal build.

## Reproduce

    bash tools/superfxtest/test_go_batch.sh
    bash tools/superfxtest/compare_hotpath.sh PREVIOUS_CORE_DIRECTORY
    python3 tools/romlab/test_superfx_native_poll.py OLD_ROMLAB NEW_ROMLAB
    python3 tools/romlab/test_superfx_native_poll.py OLD_DIAG NEW_DIAG --require-batch
    python3 tools/romlab/test_superfx_batched_events.py OLD_ROMLAB NEW_ROMLAB

Use diag1 for target profiling. Keep the same Star Fox ROM, scene,
frameskip/audio/video settings and ARMSX2 setup. Compare capacity,
absolute EE ticks/frame by subsystem, native-wram-ops and batched.
No changes to renderer, audio, HDMA, target display or GS setup.
No new VU or MMI instructions introduced: target-specific arithmetic
would need actual R5900 compilation and equivalent-result tests.
