# SuperFX wider native admission and pixel-row spans

Base: d84cbeb (structural interpreter, linked experimental JIT).
The previous native Star Fox replay retired 59,583,592 GSU instructions
over frames 121–1440, at 13.392 ms GSU / 26.995 ms core per frame with
the interpreter. The linked JIT was 13.631 / 27.208 ms and covered only
7.45% of the full (including startup) instruction stream. Exact-store
and LOOP/PLOT kernels already account for about 14 million instructions
in the same scene; they keep priority over native code at slice entry.

## Wider native backend (SNGSU_JIT_WIDE=1)

- Admit cold translations at control-flow boundaries with at least 24
  remaining clocks, and at shorter slice entries. Share the per-PC
  cooldown with the existing dispatcher; no cold lookup per ordinary
  opcode. Lower leaf admission floor to 5 memory/ROM-event or 7 other
  guest opcodes; compare resulting dispatch cost, not only coverage.
- Translate terminal R14 writers (register moves, immediate/loaded
  values, arithmetic, INC/DEC). Finish the leaf and publish the timed
  R14 ROM-buffer update after all preceding native clocks; never chain
  or repeat through the new event.
- Admit uncached ROM blocks with one pending transfer or with multiple
  RAM operations only when actual program ROM and Game Pak RAM host
  mappings are disjoint. ROM-address proofs are still byte-checked;
  program RAM and aliased mappings retain the prior restrictions.
- In memory-intensive native leaves, keep the RAM bank and mask in
  caller-saved R5900 registers. Retain Z/S in a caller-clobbered
  auxiliary register where available, read mapped registers directly
  for terminal branches, and avoid reloading the cached carry flag.
- Do not change guest bus latency, the scheduler clock domain,
  unsupported-device handling, RF-AUDS2, DSP-4 or frameskip.

## PLOT and native MMI A/B

SNGSU_PLOT_SPANS covers non-flushing full/partial contiguous rows,
including a new primary row when the secondary cache is empty. Preserve
stale pixel bytes/flags and exact pending-write timing. Transparent
spans can debit one pending bus event in aggregate. Simultaneous ROM
and RAM events and potentially flushing rows take the reference path.
The existing optional MMI aligned store kernel is enabled alongside
this candidate for native A/B. VU0 is not used: these short,
control-flow-heavy operations require exact integer bus/flag state,
not an unvalidated floating-point vector approximation.

## Validation

- 12,288 new PLOT row cases (24,576 snapshots) per diagnostic level,
  with matching reference state in all three levels.
- Existing host native code executor tests pass (65,536 fuzz cases,
  scheduled slices, native loops, chains, cache changes, PLOT);
  explicit R14 event fixture: 1,536 forced / 531 normal native runs;
  disjoint ROM/pending RAM fixture: 640 forced / 505 normal runs;
  program RAM remains refused.
- Host Star Fox replay, 1,440 frames: identical guest traces, identical
  60,015,556 retired instructions. Old host JIT: 6,206,249 native
  (10.34%); wider host JIT: 10,938,238 native (18.23%). The host code
  executor is not the actual R5900 and its timing is not PS2 FPS.
- 8,700-frame input replay with full-core checkpoint parity.
- Release and ordinary Diag1 remain on the already validated structural
  interpreter; diag1-gsu-span combines PLOT spans and MMI stores;
  diag1-jit adds the wider recompiler to the same experimental options.
  Promotion depends on equivalent actual EE cycle measurements.
