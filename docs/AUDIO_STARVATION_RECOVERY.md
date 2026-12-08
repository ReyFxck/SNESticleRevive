# Gameplay audio starvation recovery

The Top Gear 3000 diag1 trace reported 1,538 underruns, 407,811 silent
stereo frames, zero missed hardware refills and zero/partial RPC
admissions. 7,968,795 submitted frames matched accepted frames at the last
report. The IOP ring often held only 798 samples (16.6 ms). When a frame
misses VBlank, the audio producer is delayed too; the ring can empty even
though the transport is working.

Keep the existing 4,096-frame IOP ring and startup prebuffer. For async
gameplay PCM only, if a fresh underrun is observed and IOP occupancy is
at most 1,024 frames with insufficient EE backlog, use the existing
RFAuds2 pause RPC. While paused, the IOP keeps servicing SPU2 DMA but stops
consuming ring PCM. Resume after refilling to 3,072 frames (64 ms), bounded
by the advertised capacity, or upon explicit blocking wait. No flush,
sample duplication, clock adjustment, or new IOP binary. Menu/legacy
blocking PCM retains its normal behavior; transitions clear the recovery
state. Opportunistic in-frame service remains nonblocking.

Recovery reduces repeated partial underruns after starvation at the cost
of one intentional pause and additional latency. It cannot generate
missing emulation time during sustained slowdown, and already submitted
SPU DMA blocks may be muted when pausing. This is not a claim of perfect
audio or lossless audible output on hardware. Further investigate cadence,
mixer cost and frontend stalls; do not judge by underrun counter alone.
The diag1 RPC line adds rebuffer total/active for A/B comparisons.

Host adapter test uses a delayed RPC peer and simulated starvation,
checks no loss/duplication of queued stereo PCM, refill threshold,
forced wait with a short packet, reset, concurrency and normal transport.
Physical SPU2 and audible results require target testing.
