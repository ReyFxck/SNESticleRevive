# Trials of Mana: near-unity PCM splice cancellation

Baseline: `ca3e34778cf1d92c0baee44637b3a34929cb804c`.

The reported symptom is a quick click even when the FPS display is close
to 60, not necessarily a ring underrun. There is a reproducible independent
defect in the gameplay rate adapter: a small repeat distance in its fixed
64-frame overlap can cancel nearly opposite phases. It produces an envelope
dip without any missing PCM frames or SPU2 refill. This differs from the
previous one-sample-loss rebuffer problem.

For corrections of at most one twelfth of a packet, use bounded linear
interpolation with both source endpoints exact, the original fractional
output count, and independent stereo values at the same phase. This avoids
the destructive splice at the cost of a small pitch correction (at most
1/13, usually far smaller) and interpolation attenuation at high frequencies.
Exact unity is still a bit-exact copy, and larger slowdowns retain the
previous overlap algorithm. No changes to the emulated DSP, SPC, RF-AUDS2,
DSP-4, rendering, or frameskip.

## Signal-level regression

800-frame packets at 48 kHz; a sine frequency is chosen near opposite
phase for the prior repeat distance. Minimum sliding one-period RMS relative
to ideal tone RMS (across 38 packets after warm-up):

| Q15 rate | Tone | Baseline | Candidate |
| ---: | ---: | ---: | ---: |
| 30500 | 406 Hz | 74.0% | 96.2% |
| 31000 | 533 Hz | 71.5% | 97.1% |
| 31500 | 750 Hz | 53.3% | 97.9% |
| 32000 | 1263 Hz | 34.9% | 98.5% |
| 32500 | 4000 Hz | 10.4% | 96.1% |

Host tests also cover changing rate, exact endpoint/count at unity,
alternating stereo extrema, fractional lengths, canaries and the existing
half-speed tone and envelope regressions. ASan/UBSan passed with leak
detection disabled in the isolated host environment.

A private three-stage trace from the native guest contained 386,664
consecutive stereo DSP frames identical between MMI and scalar mixer
builds; a separate scalar comparison found no final echo/Mix MMI mismatch
within 384,000 DSP frames. The 32-to-48 kHz conversion matched an independent
integer calculation for all 1,283,997 comparable stereo output frames.
The trace itself perturbs timing and is not a performance benchmark.

Feed the captured 1,605 original 48 kHz gameplay packets through the
old/new adapter offline with identical input and fixed near-unity commands.
Measure the lowest 64-frame stereo RMS in each output packet relative to
the lowest 64-frame stereo RMS in its input packet; exclude input minima
below 10 sample units. This is an envelope proxy, not a click detector.

| Rate command | Baseline packets below 75% | Candidate |
| --- | ---: | ---: |
| Q15 32221 (~59/60) | 147 / 1605 | 0 / 1605 |
| Q15 31676 (~58/60) | 189 / 1605 | 0 / 1605 |
| Actual captured near-unity commands | 2 / 17 | 0 / 17 |

## Native guest observations

Same Trials gameplay checkpoint, 45 seconds, scripted wall-clock pad input,
PCSX2 2.8.2, private display, no clock change. Both Diag1 captures reached
frame 1440 with zero guest underruns, silent frames, missed refills, rebuffer
pauses and backpressure. Common windows through frame 1320:

| Metric | Baseline | Candidate |
| --- | ---: | ---: |
| Mean guest core time | 16.923 ms | 16.938 ms |
| Mean displayed FPS | 32.64 | 32.41 |
| Rejected / partial RPCs | 0 / 0 | 0 / 0 |

This is a capture workload and not a physical PS2 benchmark. Different
wall-time input schedules and host pacing prohibit interpreting the small
timing difference as an optimization/regression.

The previous lab value `SyncMode = None` was invalid in PCSX2 2.8.2. With
`Disabled` and the default 50 ms host buffer, the candidate's SDL disk output
contained two zero intervals (40 and 20 ms, multiples of the logged 960-frame
host callback) despite no guest underruns or rebuffer. The baseline had none.
A second candidate replay with a 150 ms host-only buffer had no interior
zero intervals >=1 ms and still had zero guest underruns/refill misses.
The Release replay (without diagnostic counters) also had no interior zero
intervals >=1 ms in a 53.28-second capture and showed 11 distinct screen
samples. Both native ELFs used a private checkpoint-loading hook only;
the production source does not include this hook.
The lab now explicitly requests these capture parameters and reports them
in JSON. SDL capture is not equivalent to raw guest PCM; those host-timing
observations do not prove the user's ARMSX2 symptom is gone.

No private game content, ROM, BIOS, checkpoint, capture or patched lab
binary is included. The exact status of brief clicks on the user's
emulator/physical PS2 remains unverified.
