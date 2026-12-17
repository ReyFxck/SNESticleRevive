# SuperFX regression and bitplane conversion

Run `bash tools/superfxtest/build.sh` and `tools/superfxtest/gsu_test`.
The first command also checks 98,304 bitplane cases against the previous
conversion, covering every pixel coverage mask, 2/4/8 bpp, unaligned colors
and destination guards. The core suite includes a 2,101,000-instruction job
that must retain GO without inventing STOP/IRQ across bounded slices.

With PS2DEV, Unicorn 2.1.4 and pyelftools 0.32 installed, run
`python3 tools/superfxtest/check_ps2_planes.py`. It compiles the old and new
conversion wrappers using GCC for R5900 and executes 3,072 comparisons.
Full-cache mean instruction counts in the fixture are:

| Bitplanes | Previous loop | Transpose |
|---|---:|---:|
| 2 | 266.75 | 88 |
| 4 | 521 | 100 |
| 8 | 1026.25 | 124 |

The transformation computes eight plane bytes once with scalar 64-bit
operations, then preserves RAM bits outside the coverage mask. Partial
caches keep their previous RAM reads; full caches avoid those reads as
before. Color conversion, addresses and writes remain equivalent.

The checker also reports partial coverage. In the 2 bpp fixture with one
covered pixel, the previous loop averages 172.9 instructions versus 96
for the transpose; empty caches return immediately in both implementations.

These counts exclude chip/RAM timing, cache misses and whole-frame work;
they are not PS2 FPS measurements. The current scheduler still counts
384/960 instructions per scanline. Correct SuperFX clocks, instruction
costs, memory/cache waits and CPU synchronization remain open in issue #31.


## Experimental native JIT dispatch

`bash tools/superfxtest/test_jit.sh` runs the emitter against the host
R5900 instruction model in both forced and normal admission modes. The
repeat-division fixture checks 517,356 exact quotients per mode (including
large unsigned boundaries); the scheduled-slice fixture checks 2,400
state snapshots against single-op execution, varying slice budgets and
changing a cached immediate through the CPU-facing register interface.
It also requires native execution and hot hits, so a silent interpreter
fallback cannot accidentally satisfy the fixture.

The repeating-leaf dispatcher precomputes a reciprocal at compilation
time. A 32-bit multiply-high and one remainder correction replace the
variable division in the hot loop; single-iteration budgets skip the
repeat calculation entirely. Guest timing and leaf admission are unchanged,
and the translation cache entry retains its previous 128-byte footprint.

For an A/B comparison against an earlier checkout, use
`SNGSU_JIT=1 bash tools/superfxtest/compare_hotpath.sh PREVIOUS_CORE_DIRECTORY`.
The host instruction model and synthetic workload are not a substitute for
the native EE replay. Keep the JIT opt-in until tests of matching Star Fox
input/checkpoints show a real improvement over the optimized interpreter.

### Diagnostic parity

`bash tools/superfxtest/test_diag_parity.sh` builds the same optimized GSU with diagnostics 0, 1 and 2, and compares canonical guest state and benchmark digests (not timing or diagnostic counters). This is also run by `build.sh`. No commercial ROM is needed; native PS2 and real-cartridge replay remain separate checks.

### Persistent native cache proof and isolated EE build

A cached native leaf now retains its byte/line proof across scheduler
slices on the same GSU instance. Reset, cache-window relocation, line
refill, CPU-facing cache writes and a switch of instance invalidate the
proof. Live prefix, cycle, clock-select, RAM/ROM readiness and delay
guards still run. Uncached ROM/RAM bytes continue to be compared on
every native entry; writable cartridge RAM is not treated as immutable.
A cold admission/rebinding establishes a new proof for the matched
location. The host regression runs 1,280 scheduled state comparisons per
admission mode, switching instances with different code at identical PCs,
resetting the live instance, changing a cached operand via the CPU
register interface, and invalidating/refilling the code cache.

The Main Builds workflow now publishes **SNESticle-diag1-jit** separately.
It forces the experimental GSU JIT on, while the usual Release, Diag1
and Diag2 defaults are unchanged. Compare it to Diag1 using the same
strict PCSX2 preset and cartridge from reset, not host instruction-model
timing. No emulator code from another project's license is incorporated.
Native performance and commercial-game compatibility still determine
whether the JIT should ever be the default.
