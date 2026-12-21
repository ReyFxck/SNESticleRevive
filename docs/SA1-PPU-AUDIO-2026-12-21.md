# SA-1 / S-CPU / PPU / audio replay, 2026-12-21

Only Super Mario RPG was used as the commercial workload. The private
checkpoint, ROM and BIOS stayed outside the repository. Diag1 EE cycle
measurements below were made inside the isolated PCSX2 lab (Null SPU2
output), not the portable core and not a physical PS2. Baseline:
`9845eb88500760b79ec64d541dfd9a2f51d46a03`.

| frame window end | baseline core ms | candidate core ms |
| ---: | ---: | ---: |
| 120 | 29.704 | 29.675 |
| 240 | 24.048 | 24.021 |
| 360 | 24.887 | 24.614 |
| 480 | 25.726 | 25.255 |
| 600 | 21.154 | 20.936 |
| 720 | 14.875 | 14.898 |
| 840 | 14.284 | 14.312 |
| 960 | 15.335 | 15.361 |
| 1080 | 18.718 | 18.739 |

First 600 frames: 25.104 → 24.900 ms; all 1080: 20.970 → 20.868 ms.
Display cadence remains unchanged (26.35–59.45 FPS across the windows).
The slowest period is well outside the 16.67 ms target. Sampled CPU/SPC
states, video counters and GS pixel probes match all nine windows.
Fixed-color GS copy/composition at frame 480: 4147 → 3487 EE cycles/line
(15.9% lower). The stable fixed-color LUT is invalidated on any palette
or effect change. SA-1 timer fast path preserves the odd remainder and
all armed comparator/wrap paths. S-CPU poll cache compares the entire
possible decode window, DP and DB on each hit; it does not bypass bus
arbitration or IRQ refresh.

## Audio

The previous repeat splice fixed its source separation to the exact
number of extra frames. In near opposing phase this crossfade can
attenuate the signal even with a nonempty ring. The revised bounded
search finds a more phase-compatible source interval and corrects only
the repeated interval's length, retaining the exact output sample count
and original packet endpoints. At unity PCM remains bit-identical.
No RF-AUDS2 library changes, skipped video frames or DSP-4 changes.

Synthetic half-speed test: minimum one-period RMS amplitude relative
to an unmodified sine (higher is better):

| frequency | before | after |
| ---: | ---: | ---: |
| 990 Hz | 45.1% | 97.8% |
| 1650 Hz | 27.1% | 98.4% |
| 2310 Hz | 18.5% | 95.2% |
| 2860 Hz | 49.9% | 92.3% |
| 2970 Hz | 13.7% | 97.2% |

This is a regression test of a specific cancellation mechanism, not
proof that game audio is universally fixed. Separate SDL disk output
captures of the actual PCSX2 SPU2 signal still show non-reproducible
short silence intervals; their origin is not yet isolated. These captures
are private and were excluded from the timing comparison. The capture
driver, guest DSP, EE transport and IOP refill path must be differentiated
before attributing all cuts to any one subsystem.

References: MrSlopster/snes9x-ps2 release notes describe a different
approach (native JITs and optional SPU2 hardware voice path). These
strategies are research references only; no implementation was copied.
