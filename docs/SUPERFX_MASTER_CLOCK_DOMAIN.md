# Super FX master clock domain correction

## Independent timing reference

Nintendo's Super NES Development Manual, Book II, Super FX sections
1.1.1, 4.16 and 7.1.1 (available at
https://floating.muncher.se/bot/manual/book2_text.pdf), specifies the
10.7/21.4 MHz clock selection, single-cycle cached simple instructions
and ROM read latency of three slow-chip cycles or five fast-chip cycles.
In a common 21.4 MHz master-clock domain these are:

| CLSR | Cached simple instruction | ROM read |
|---|---:|---:|
| 0 | 2 master clocks | 6 master clocks |
| 1 | 1 master clock | 5 master clocks |

The Revive interpreter already charges these scaled individual costs;
however, the CPU-facing scheduler also divided the incoming clock budget
by two at CLSR=0. That applies the speed selection twice. It also affected
the optimized GO polling span and its inverse STOP-boundary calculation.

A read-only comparison of Snes9x-PS2 at `f458d17` highlighted the
inconsistency: its cycle-mode scheduler and individual access costs use
the same master-clock domain. Its native JIT links compiled blocks across
control-flow boundaries, unlike the Revive's more restrictive leaves.
Its scanline scheduler and cache timing model differ from our synchronized
bus and byte-accurate software cache; hence this is not a proof of all
hardware behavior or a fair comparison of throughput. No source code
from that project's distinct license was incorporated.

## Fix and regression tests

Both Revive scheduler entry points now consume master-clock budgets
without an additional division. Preserve the instruction-entry rule,
owed cycles, transfer completion, STOP and IRQ behavior. The legacy
clock-conversion fields remain in the class layout; they are no longer
used in the timing calculation. The fast clock path retains its units.

The revised independent oracle in `tools/superfxtest/gsu_test.cpp`
**failed on the old implementation**: a pending slow ROM read was still
pending after six master clocks, and an eight-clock cached INC stream
retired only two increments rather than four. Both now pass; the fast
eight-clock stream still retires eight increments. The original oracle
had incorrectly expected twelve master clocks for the slow ROM read.

Host validation: deterministic GSU tests passed, 300,000 full/partial
GO-poll states across diagnostics 0/1/2 matched individual CPU boundaries,
native-emitter host model tests passed in both admission modes, diag
parity passed, ROM Lab self-test and synthetic SuperFX bus tests passed.
A private Star Fox cold-boot replay ran 1,440 frames through the portable
core without failure (not PS2 throughput). The previous native log shows
Star Fox running CLSR=0. Timing corrections deliberately change guest
work/checkpoints relative to previous versions, so checkpoint equality
with the incorrect speed is not an accuracy criterion.

This correction is about chip accuracy. It may increase the amount of
GSU work per emulated video frame, and is not a guaranteed PS2 FPS gain.
Native strict PCSX2 and physical hardware comparison remain required.
Boot from reset for comparisons. No ROM, BIOS or trace is distributed.
