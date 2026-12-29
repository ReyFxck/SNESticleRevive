# Super FX: aligned bus-event test (2026-12-27)

Base: `b91b8186683f2ce4294a582a84538bb0ad568ee6`.

## Evidence and selection

The native EE Release report from the base build shows this event test in
`RunActiveCycles` at 0xc120–0xc130 (object disassembly):

```asm
lh    a0,74(s3)
move  s5,s8
lh    v0,76(s3)
or    a1,a0,v0
bnez  a1,...
```

The two independent 16-bit delay fields previously straddled a word boundary.
An audit of 1,200 moving Corneria frames retired 58,482,322 GSU instructions.
Of 49,903,100 calls to the instrumented fetch/event advancement path,
42,196,526 (84.56%) had neither pending event. The remaining outcomes were
1,462,560 ROM decrements, 1,250,659 ROM completions, 2,893,896 RAM decrements,
2,098,006 RAM completions and 1,453 combined pending events.
These are path invocations, not a count of elapsed host or guest cycles.

Three trial fetch-proof changes (operand/fused fetch reuse and hoisted
latency) were slower on the portable replay: median paired moving
throughput fell by 4.60%, 4.55% and 3.03%; neutral by 5.55%, 5.58% and 1.73%.
Moving all pending event work out of line reduced the portable decoder
size by 10.9%, but the neutral and moving replay throughput fell by
2.04% and 2.81%. Separating only the ordinary and fused Step fetch event handling was
slower in the neutral replay (-4.94%) despite +1.43% in motion. None of
these approaches is included.

## Implementation

Move the RAM validity flag ahead of the bus-delay pair and align the two
independent 16-bit counters to a four-byte boundary. Test both using
a fixed-size object-representation copy instead of a type-punned pointer.
Static assertions enforce the alignment and adjacency; the snapshot retains
its original explicit fields and format. The native emitter continues to use
member offsets calculated by the compiler. No timing or event-order change,
no new guest assumptions, no frame skipping, no DSP-4 or RF-AUDS2 changes.

On the x86-64 portable build, inspection confirms a single 32-bit load and
test in the fetch path. The first native Diag1-hires report (build
52121008919, object d90c–d930) exposed an R5900 GCC limitation: despite
the aligned source member, it expanded the byte-pointer copy into four
`lbu`, four `sb`, and a stack `lw`. Explicitly communicate the alignment
using the existing project pattern `__builtin_assume_aligned` and
`__builtin_memcpy`. Recheck the native report before recommending an ELF.

## Portable replay

7,500 boot/campaign, 1,200 neutral and 1,200 moving Corneria checkpoints
matched the base (all trace fields except host time). Seven alternating A/B
pairs, fixed CPU affinity:

| Scene | Base host FPS | New host FPS | Change |
|---|---:|---:|---:|
| Neutral | 1747.55 | 1729.50 | -1.03% |
| Moving | 1731.31 | 1736.68 | +0.31% |

This is effectively neutral within host timing variation, not evidence of
a real PS2 speedup. The reason for retaining the change is the EE-specific
instruction-selection opportunity. Real PS2/PCSX2 timing remains unverified;
the local lab lacks a PCSX2 executable and EE toolchain. The cartridge,
BIOS and state are private and not part of this commit.

## Native aligned load follow-up

The EE event gate now explicitly emits one aligned word load, declaring both
delay halfwords as memory dependencies. The portable gate still copies
the object representation. The already aligned eight-byte pixel-cache
rows also use the same GNU alias-load/store technique as the existing
prefix reset on EE: row transfer, planar transpose input and span updates
need no byte-wise memcpy expansion. The unaligned and portable paths are
unchanged. This targets native instruction count; a new EE build and
matched Star Fox scene are required before claiming a speedup.
