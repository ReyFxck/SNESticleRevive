# Super FX: live STOP-free scheduling and cache dispatch

Baseline: `adb4c2b0ecac2a8a71e4bc10df1b157487ab081f` (exact Yan kernels).
This change keeps those kernels, existing timing, and all guest instructions.
It does not change the PPU, SA-1, DSP-4, frameskip or RF-AUDS2.

## Implementation

* Fix wide-trace key construction for a signature whose suffix crosses an
  aligned 64-bit word. Read both bounded words and shift only within each word.
* Fuse ordinary WITH/TO and WITH/FROM as exact MOVE/MOVES pairs using the existing
  fetch, event and budget machinery. The scalar path remains authoritative for
  unsupported register combinations and diagnostic deep tracing.
* Retain the optional fetch-range proof across slices and read actual bytes live.
  Revalidate the range, mapping, cache line and latency rather than trust stale
  contents or an absolute clock value. Leave range mode off by default: its host
  speedup was inconsistent.
* For an unmasked GSU IRQ, admit an S-CPU quantum only while the live pipelined
  cached LOOP and its bounded count prove that STOP cannot start. The four-op
  store loop also admits its minimum word-write latency after the first
  iteration; a two-op LOOP accepts only known safe delay slots. Subtract lazy
  synchronization debt, cap the quantum at the existing scheduler limit and
  line budget, and fall back at every failed proof. The last CPU instruction
  may cross the horizon, as in the one-op fallback; synchronize at its end.
  Shared-bus traps catch up before access, and both GSU register-write paths
  abort the quantum immediately. No IRQ is masked or synthesized.
* Reject impossible GSU polling modes before their out-of-line functions.

`SNGSU_STOP_FREE_QUANTUM=0` and `SNGSU_MOVE_PAIR=0` disable the new fast paths
independently. ROM Lab has equivalent `ROMLAB_GSU_*` switches. Diag1 exposes
`[snes-gsu-stop-free] quanta=... granted-clocks=...` per diagnostic window.

## Validation

* Real private Star Fox US v1.2: 7,500 boot/campaign checkpoints, 1,200 neutral
  Corneria checkpoints, and 1,200 directional Corneria checkpoints match the
  preceding build in every ROM Lab frame field except host wall time (9,900
  comparisons). No ROM, save state, BIOS or raw trace is distributed.
* For the same 1,200 directional frames, active synchronization calls:
  2,786,416 -> 2,204,941 (-20.87%); 57,793 STOP-free quanta. Idle and polling
  batch calls unchanged (388,526 and 650,045).
* Portable unpaced Release ROM Lab, seven alternating measurements per scene,
  pinned to the same x86 CPU; medians below. Frame time = 1000 / host-core fps.

| Scene | Before ms | After ms | Before host fps | After host fps |
|---|---:|---:|---:|---:|
| Neutral | 0.595837 | 0.562449 | 1678.31 | 1777.94 |
| Moving | 0.600064 | 0.573332 | 1666.49 | 1744.19 |

These numbers measure host-core throughput only, not native PS2 performance.
The EE toolchain and native PCSX2 executable were unavailable in this test
environment. Native frame time and real console compatibility remain unverified.

* Four configurations (fetch range on/off, local PC on/off), each: 90 cross-word
  trace cases / 180 states, 32,768 MOVE/MOVES pair states (25,088 admissions),
  960 mutable fetch checkpoints, 2,880 STOP-free horizon cases (1,656 admissions).
* Integrated synthetic ROMs: 3,584 unmasked-IRQ frame checkpoints, 394 proven
  quanta, including register, cache, clock, bank, shared-memory and WAI
  transitions. Existing exact kernels (9,216 snapshots) and GO and BIT poll
  span comparisons (100,000 states each) pass.

The integrated and isolated tests run in CI. The optional private replay can
be repeated with `tools/romlab/test_superfx_starfox_replay.py` and locally
provided baseline/candidate executables plus a private cartridge dump.
