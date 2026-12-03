# S-DSP master mute correctness

FLG ($6C) bit 6 controls final audio output. Previously the full mixer
skipped voice/envelope/BRR/PMON and echo processing entirely when mute
was set. Playback state therefore froze during the muted interval.
Now mixer state advances normally and the final PCM arrays are zeroed
only while muted. The silent mixer also advances voices during mute.
The existing FLG.5 echo-write rule is unchanged. This is not a rewrite
of shared APU RAM echo or a fix for all RFAuds2 underruns.

Regression: tools/pputest/test_mixer_feedback.sh compares two identical
voice/echo timelines, muting one during the middle block. Checks exact
zero PCM, unchanged ENVX/OUTX/ENDX and identical PCM after unmuting.
Existing six PCM golden hashes at 32/44.1/48 kHz remain unchanged.

Reference: https://snes.nesdev.org/wiki/S-DSP_registers#FLG_-_Flags_register_($6C)
