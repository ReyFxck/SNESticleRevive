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
#endif
