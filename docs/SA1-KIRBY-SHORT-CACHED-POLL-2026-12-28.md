# SA-1: bounded cached word-poll executor — 2026-12-28

Baseline `6dce07182047a77aa8d4f6603c5aee5c2b6d67c4`.

The cold opening of Kirby Super Star (neutral input; native EE Diag1 ELF
under strict headless PCSX2) is still dominated by the synchronized
S-CPU/SA-1 bus. Baseline 120-source-frame windows:

| Frame | Core ms/frame | Core-only capacity FPS |
|---:|---:|---:|
|120|38.028|26.2|
|240|51.210|19.5|
|360|57.969|17.2|
|480|55.111|18.1|
|600|59.831|16.7|

Mean first 480: 50.580 ms/frame, 19.77 FPS core-only capacity and
16.60 FPS actual guest presentation cadence. The rounded SA-1
inclusive share is 54–55%, and there were 1.29–1.43 million
advancing syncs in the heavier 120-frame windows. This includes real
contention and the host overhead of tiny slices; the SA-1 share
overlaps the S-CPU share.

The existing cached word-poll scheduler now tries a bounded inline
execution path before entering the general decoder. It retains the
same physical mapping, live I-RAM word, exact per-byte bus penalty,
old-cycle accounting, overshoot, PC, branch, status and open bus.
The 192-unit budget and 96-unit headroom restrict all direct row
accesses. Unrecognized phases, stale mappings, signals, other CPU
modes and longer slices fall back unchanged. No guest time is
discarded and no game-specific address or ROM identity is used.

Validation before native CI:
- 60,000 randomized host differential cases against the previous
  decoder, 41,264 cached admissions and 18,736 fallbacks, zero
  differences; ASan/UBSan (leak checking unavailable in this sandbox)
  also passed.
- Existing SA-1 test suite (timer, packed bus, deferred bus, VBR) passed.
- Native ROM fixture now also tests the short cached kernel and
  requires nonzero admission coverage.
- Portable ROM Lab self-test and 480-frame reference replay passed.
  Portable throughput is not a PS2 performance result.

Native candidate timing is pending CI and paired replay. No claim of
60 FPS, full gameplay or physical hardware validation. No change to
guest clocks, frameskip, DSP-4, RF-AUDS2, PPU, GSU or audio.
Private ROMs/BIOS/logs remain outside Git.
