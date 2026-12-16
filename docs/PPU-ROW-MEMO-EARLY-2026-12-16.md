# Narrow BG dependency memo and early line reuse

Parent: 7c9538c (native color-math and direct palette spans).

Normal BG line memos now store the 32-bit mask of VRAM pages actually
used by the tilemap and CHR dependency walk, instead of a coarse
nominal region stamp. The memo layout has the same size. An epoch
change triggers a check of only those pages. Writes within a nominal
CHR range but outside the referenced pages no longer invalidate the
memo. Writes to a referenced page conservatively force an exact
chunk-level dependency walk. Unproven layouts retain the conservative
path; wrapping and epoch reset retain the existing rules.

An early exact line-cache hit can also restore the pixels when the
fine-Y part changes inside an already resident tile descriptor row.
Fine-X-only transitions reuse the pixels and shift the masks. The
descriptor state is retained only when it describes the same coarse
row; otherwise a later miss must refill it. The native build enables
this for Mode 0/3 independently of the previously experimental Mode 1
setting, which remains off by default. A/B: SNES_BG_CACHE_EARLY_MODE03=0.

Host validation: 49,152 exact cold/warm raster lines across Modes 0/1/3
with 48,267 early hits (19,896/18,438/9,933 respectively) and 21,636
to 11,026 map reloads. An additional 56 page-dependency guards cover
8/16-pixel tiles, 2/4/8 bpp, wrap, unrelated writes and actual map/CHR
writes. ROM Lab reference runs cover 3,600 frames each of Tales of
Phantasia, EarthBound and Star Fox, plus 1,800 frames of Tales name
entry. No emulation clock, APU/RF-AUDS2, DSP-4, frame skipping, or
serialized state change. Native timing must be measured independently
from the synthetic host counts.
