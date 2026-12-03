# CPU bus timing and HDMA transfer paths

This update builds on CPU_HDMA_EXECUTION.md and CPU_ADDRESSING_ACCURACY.md.
It does not change the renderer, audio core, or save-state layout.

## Accuracy

- CPU word and long reads, direct-page pointer reads, instruction fetches and
  word writes charge the corresponding bus byte before that byte's access.
  Timed I/O callbacks therefore observe distinct timestamps. The MIPS direct
  memory path remains unchanged; trapped word accesses use the byte path.
- An execution abort holds the unused positive slice budget once. Bus and
  instruction-tail clocks after that request remain accounted for; restoring the
  held budget adds it to the current counter instead of replacing the counter.
  S-CPU/SA-1 counter and IRQ paths use the same convention.
- Soft reset clears D, DB, the high bytes of X/Y and the held abort budget,
  preserving the existing reset stack policy.

## HDMA

- CGDATA ($2122) writes still use the PPU's CGRAM handler. The canonical
  non-debug I/O trap can be bypassed only if HBlank has started and the PPU
  write queue requires no synchronization. Check the clock and barriers for
  every byte independently; otherwise execute the existing trap.
- A two-byte write to the same queue-only scroll/matrix port can use one atomic
  enqueue when both A-bus bytes are allowed, directly mapped, in the same page,
  and there is room for both queue entries. It preserves order, final open bus,
  offset and total clocks. Traps, page boundaries and nearly full queues retain
  the byte path.
- Power-of-two queues use mask-based wrap; other capacities retain normal wrap.
- Skip the HDMA data iteration when no enabled channel requires a transfer;
  always run the table/counter phase and preserve two-phase ordering.
- Redundant $420C writes do not rebuild the active list.

## Performance diagnostics

The new `[snes-perf-split]` diagnostic records average CPU and HDMA host
counter ticks with and without nested SyncPPU ticks, plus CGRAM fast/total
bytes and paired bytes per reporting window. The original inclusive timers are
unchanged. The residual CPU/HDMA times are **not** strictly exclusive: other
nested work may still be present. Do not add all original inclusive percentages
as if they were mutually exclusive. Use identical ROM, scene, build options,
and frame interval when comparing diagnostic runs.

## Validation

Host tests cover the Gilyon v1.4 Basic and Full CPU ROMs, timed CPU bus accesses,
abort accounting, soft-reset state, SA-1 differential tests, all HDMA modes
and directions, mapped/trapped accesses, CGRAM and paired queue equivalence,
arbitration/alignment, and repeat/stop tables. HDMA tests run with both active
list and plain channel scanning. Raster comparison uses generated cartridges
and compares the previous and current portable cores. The linked R5900
fixture also contains timestamp/abort assertions for the PS2 CI build.

The native PS2 toolchain and execution hardware were not available locally.
A host test pass is not proof of native R5900 correctness or a physical PS2
speedup. Run the existing PS2 CI and collect an identical scene in diag2.

## Hardware references

- https://snes.nesdev.org/wiki/DMA_registers
- https://snes.nesdev.org/wiki/Reading_and_writing_PPU_memory
- https://wiki.superfamicom.org/dma-and-hdma
