# Super FX: shared RAM hot path and slice diagnostics

## Scope

This patch builds on the existing Super FX recovery work (thanks to
[@yan00png](https://github.com/yan00png) for the earlier working reference
provided by the project owner). It targets host work, not guest speed:
no changes to guest clocks, instruction semantics, bus latency, scanline
timing, frameskip, or video mode.

### CPU and DMA

* After synchronizing an idle GSU and draining its timed RAM write buffer,
  CPU reads/writes and buffered VRAM DMA may admit a contiguous cartridge
  RAM page into the existing direct CPU map.
* Only matching Super FX RAM traps, page-aligned aliases, power-of-two
  backing at least one CPU page large, and an idle GSU with no pending IRQ
  are eligible. Small/irregular RAM uses the original callbacks.
* Both GSU MMIO write paths revoke all borrowed RAM pages before running
  another GSU slice or if an IRQ becomes pending while stopped. A complete
  cartridge map rebuild discards the page list.
* The direct map uses the original page speed and backing, not a shadow
  copy. The bounded page list only records temporary host mappings.

### GSU and mixer

* The GSU derives a host RAM pointer for power-of-two backing when
  memory is attached, avoiding repeated size validation in byte reads,
  word loads, and planar pixel paths. The original irregular-memory and
  absent-memory fallback remains.
* The mixer splits fixed-pitch and pitch-modulated sample paths and
  hoists invariant Gaussian coefficients for integer phase increments.
  Per-tap shifts, intermediate wrap, clamp and bit clearing are unchanged.
* Experimental decoder restructuring, ROM bank tables and combined
  timed-word writes were not retained: benchmark results were inconsistent
  or worse.

### Diagnostics

Existing diag1/diag2 counters remain available. Two additional lines:
* `[snes-gsu-ram-map]`: admissions, revocations and currently live pages
  (window counters plus instantaneous live count).
* `[snes-gsu-entry-sample]`: one sample every 32 advancing active slice
  entries; next fetch cache hit indicator, pending ROM/RAM events, and
  eight most frequent pipeline opcodes at slice entry. This is a sampling
  clue, **not** a histogram of all retired guest opcodes or per-instruction
  cycle costs. No sampler is present in diag0.

## Verification

The host benchmarks are synthetic and do not predict full-game PS2 FPS.
A pinned alternating benchmark of the retained GSU variant found
roughly -1.6% to +3.2% time reduction without deep diagnostics, and
-2.3% to +6.1% with deep diagnostics, depending on workload and clock
mode (positive is less time). The isolated CPU shared-RAM loop initially
measured 28.44 ms vs 23.77 ms (16.42% less host time).
The whole mixer benchmark measured 0.22089 s vs 0.22020 s, effectively
neutral on the host; PCM and state hashes matched at all tested rates.

Test the same Star Fox scenes on PS2 with diag1, logging the new mapping
and entry-sampling counters as well as the existing exclusive CPU, GSU,
SPC, PPU, HDMA, frame capacity and skipped-frame metrics. The target is
headroom in costly scenes, not merely reaching a displayed 60 FPS.

Final package host checks: diag0/diag1/diag2 builds and self-tests,
Super FX bus and RAM/ROM mapping fixtures (MC1/GSU2 including 2 KiB RAM),
200,000 exact GSU polling states, differential GSU hotpath comparisons,
1,536 native polling checkpoints, 120 timer IRQ/NMI checkpoints,
160 CPU/HDMA raster checkpoints, refresh timing, and mixer feedback hashes
all passed. No PS2 ELF was built or run in this environment.
