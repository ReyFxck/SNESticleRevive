# S-CPU active ROM polling on SA-1 cartridges — 2026-12-21

Base main: `c10b7f65792230b7e09727f5441806e0b7911567`.

A second private census, sampling 1/64 of advancing SA-1 synchronizations,
showed that two S-CPU PCs belonging to one LDA absolute / BEQ loop in
immutable ROM accounted for 14,681/20,171 samples (72.78%) in the
121–240 window. These are synchronization counts, not CPU cycles.
The existing active I-RAM loop optimizer only handled private WRAM.

Add a guarded native-mode ROM LDA absolute / BEQ or BNE loop executor
for 8- and 16-bit accumulator modes and both entry phases. Validate
the ROM pointer/bounds and real I-RAM mapping, fetch speeds, bus tags
and signal state. Keep every ROM fetch and every shared read at its
original timestamp, including both bytes of an M=0 operand, open bus,
flags, branch timing, IRQ/abort handling and the final partial
instruction. The SA-1 remains active and synchronized for every read.
No title check or fixed ROM address.

The native backend records the two absolute-address operand fetches
as one two-byte event; the reference portable interpreter records
two one-byte events. Use the backend-specific event stream. An
initial portable differential failed with a packed event; the
corrected portable event stream passes the test and replay. Do not
treat portable execution speed as PS2 performance.

## Native strict headless PCSX2 result

Same Kirby Super Star cold opening, 480 source frames with neutral
input and the same BIOS/configuration, EE Count-based core ms/frame:

| Source frame | Prior main | ROM active poll |
|---:|---:|---:|
| 120 | 38.583 | 38.590 |
| 240 | 60.135 | 55.624 |
| 360 | 65.199 | 61.084 |
| 480 | 62.505 | 58.345 |
| All 480 | 56.606 | 53.411 |

Reduction: 3.195 ms/frame (5.64%) vs the previous lot; 9.989 ms
(15.76%) vs the 63.400 ms baseline of this series. Observed guest
presentation cadence in the four equal-frame windows: 16.056 →
16.293 FPS. Core-only mean capacity ~18.72 FPS. SA-1 time remains
the dominant component in the heavy windows (~58–60%); 60 FPS is
not established. No frameskip, overclock, guest rate changes,
DSP-4, RF-AUDS2, S-DSP, GSU or PPU edits.

Active I-RAM reads handled by the existing and new direct paths
increased to 51,620 / 1,034,565 / 945,100 / 960,438 in the four
windows. Sampled core state, SA-1 registers, scheduled/executed
cycles, slices, cached SA-1 retirement counts, IRQ, bus conflicts,
PPU state, GS pixel audit, video rendered/skipped counters and
sync counts matched prior main exactly. Performance telemetry and
direct-path admission counters differ by design.

## Validation

* 32 synthetic host fixtures: both branch senses, both M widths,
  load/branch entry, slow/FastROM, changing I-RAM and IRQ on/off;
  compare complete saved state, machine cycles, open bus, conflict
  counts and nonzero actual admission.
* ROM Lab self-test and 480-frame portable replay match reference.
* Native Diag1 480-frame comparison as above; no dropped events.
* Release compiled and booted, observed 99 distinct screen samples
  (not a Release FPS measurement).
* This is a targeted scheduler/CPU optimization, not a complete
  dynarec or audio correction. No complete gameplay/physical PS2
  validation. ROM, BIOS and private captures stay outside Git.
