# Super FX native GO polling and scheduler hot path

Baseline: SUPERFX_INTERPRETER_HOTPATH.md (keep @yan00png's DRAM
refresh timing fix and all previous GSU opcode/cache improvements).

The Star Fox log from 2026-12-04 (diag2) repeatedly captures S-CPU
PC 7E4F3A/3D/3F and bytes AD 30 30 29 20 D0 F9:
LDA $3030 / AND #$20 / BNE back. The S-CPU waits for GO to clear.
During GSU-active slices the generic scheduler enters and leaves the
65816 interpreter once per instruction. The log shows CPU 47–67%,
GSU 23–36%, and typical capacity 19–29 FPS.

Changes:
- Detect only this exact byte sequence in private WRAM, in native
  8-bit accumulator mode, with a canonical GSU MMIO read mapping and
  no pending interrupt delay/reschedule. No ROM-title/PC hardcoding.
- Execute each of its three opcodes with original bus reads, flags,
  clock debits, open bus, PC advance, and machine-cycle counts.
  Preserve the GSU synchronization boundary after every instruction;
  the LDA MMIO trap already performs that synchronization.
- Exit immediately at a signal, STOP, exhausted slice, or loop exit.
  No guessed polling result, skipped clocks, or coarse IRQ batching.
- Emit [snes-gsu-poll] native-wram-ops per diagnostics window, including
  diag1. ROM Lab still records each CPU opcode.
- Keep the GSU clock budget in a local variable during RunCycles;
  preserve negative debt and idle RAM/ROM buffer completion.

Validation (portable host, not PS2 hardware):
- 48 native GO polling ROM combinations: MC1/GSU2, 2 clock choices,
  4 offsets, masked GSU IRQ, pending IRQ with CPU I set, and active
  native IRQ handler with CPU I clear.
- Normal and deep ROM Lab builds: 3,072 identical frame records
  including CPU instruction totals, state/video hashes, SRAM, APU,
  and DMA. Deep log verifies the new path executes.
- 589,824 matching internal GSU snapshots across normal/deep.
- 17,960 GSU fuzz and 98,304 pixel-plane cases, zero failures.
- 128 beam-poll timing cases, MC1/GSU2 ownership/IRQ tests, 160 ordinary
  CPU/HDMA checkpoints, and ROM Lab self-test passed.
- Long synthetic GO polling workload, 120 measured frames, 5 runs
  per variant, medians: normal 0.0682 -> 0.0434 s (1.57x);
  deep 0.0785 -> 0.0634 s (1.24x). Identical deterministic frame
  records and CPU/GSU instruction counts; deep executes about 459k
  native poll opcodes per 30-frame window. Not a commercial-game FPS
  measurement. Real R5900 compiler performance and gameplay require
  target CI and testing.

VU strategy: no VU change in this patch. The existing VU0 Mode 7
shadow path is a correctness experiment, not a production speedup.
Consider VU0/VU1 only for sufficiently large independent arithmetic
batches with equivalent integer/fixed-point results and verified
transfer cost. Do not translate arbitrary GSU code or skip guest
flags/IRQs to exploit the PS2 vector units.

Reproduce:
  python3 tools/romlab/test_superfx_native_poll.py OLD_ROMLAB NEW_ROMLAB
  bash tools/superfxtest/compare_hotpath.sh PREVIOUS_CORE_DIRECTORY

For the next target measurement, use diag1: native-wram-ops and timing
remain available without the full per-GSU-instruction deep counters.
