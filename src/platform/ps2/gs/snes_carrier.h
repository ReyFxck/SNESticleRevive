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
    unsigned a = packed & 0xffffu, b = packed >> 16;
    unsigned r = ((a & 31u) + (b & 31u)) >> 1;
    unsigned g = (((a >> 5) & 31u) + ((b >> 5) & 31u)) >> 1;
    unsigned bl = (((a >> 10) & 31u) + ((b >> 10) & 31u)) >> 1;
    return 0x80000000u | (r << 3) | (g << 11) | (bl << 19);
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
