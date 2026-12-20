#ifndef SNESTICLE_SNES_CARRIER_H
#define SNESTICLE_SNES_CARRIER_H
#include "gs.h"

/* Historical v1.1.0 layout. Keep the 512-dot path buildable for a
   controlled A/B comparison without changing emulation or scanout. */
#ifndef SNES_CARRIER_NATIVE_HIRES
#define SNES_CARRIER_NATIVE_HIRES 0
#endif

#if SNES_CARRIER_NATIVE_HIRES
#define SNES_CARRIER_WIDTH 512u
#define SNES_CARRIER_PSM GS_PSMCT16
#else
#define SNES_CARRIER_WIDTH 256u
#define SNES_CARRIER_PSM GS_PSMCT32
#endif
#define SNES_CARRIER_HEIGHT 256u
#define SNES_CARRIER_ROW_BYTES 1024u
#define SNES_CARRIER_XEND (0x8000u + SNES_CARRIER_WIDTH * 16u)

/* Collapse native hires only at presentation. The core still produces
   both dots. Average after brightness/color mapping in RGB555 space,
   then expand to the old RGBA32 carrier; two identical dots are exact. */
static inline u32 SnesCarrierCollapsePair(u32 packed)
{
    const unsigned a = packed & 0xffffu, b = packed >> 16;
    // R/B have a five-bit gap, so both five-bit averages can be
    // computed in one integer lane pair without cross-channel carry.
    const unsigned rb = (((a & 0x7c1fu) + (b & 0x7c1fu)) >> 1) & 0x7c1fu;
    const unsigned g = (((a & 0x03e0u) + (b & 0x03e0u)) >> 1) & 0x03e0u;
    return 0x80000000u | ((rb & 31u) << 3) |
        (g << 6) | ((rb & 0x7c00u) << 9);
}

static inline void SnesCarrierFinishHires(u32 *row)
{
#if !SNES_CARRIER_NATIVE_HIRES
    for (unsigned i = 0; i < 256; ++i)
        row[i] = SnesCarrierCollapsePair(row[i]);
#else
    (void)row;
#endif
}
/* Convert both 512-dot phases directly to the selected DMA carrier.
   Admitted cache rows can retain this final representation. */
static inline void SnesCarrierWriteHires(u32 *row, const u16 *pixels)
{
    for (unsigned i = 0; i < 256; ++i) {
        const u32 pair = (u32)pixels[2*i] | ((u32)pixels[2*i+1] << 16);
#if SNES_CARRIER_NATIVE_HIRES
        row[i] = pair;
#else
        row[i] = SnesCarrierCollapsePair(pair);
#endif
    }
}

static inline void SnesCarrierWriteHiresIndexed(u32 *row,
    const unsigned char *main, const unsigned char *sub, const u16 *palette)
{
    for (unsigned i = 0; i < 256; ++i) {
        const u32 pair = (u32)palette[sub[i]] | ((u32)palette[main[i]] << 16);
#if SNES_CARRIER_NATIVE_HIRES
        row[i] = pair;
#else
        row[i] = SnesCarrierCollapsePair(pair);
#endif
    }
}
/* Packed five-bit channels are precomputed when CGRAM or brightness
   changes. RGB sums fit in separate bytes; the mask floors each average
   before expansion, exactly like SnesCarrierCollapsePair. */
static inline void SnesCarrierWriteHiresIndexedPacked(u32 *row,
    const unsigned char *main, const unsigned char *sub, const u32 *palette)
{
    for (unsigned i = 0; i < 256; ++i)
        row[i] = 0x80000000u | (((palette[sub[i]] + palette[main[i]]) & 0x003e3e3eu) << 2);
}
#endif
