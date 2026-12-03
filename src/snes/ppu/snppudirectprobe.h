#ifndef SNPPUDIRECTPROBE_H
#define SNPPUDIRECTPROBE_H
#include "types.h"

/* Reverse the CSM1 palette permutation, then quantize the calibrated
   RGBA32 palette exactly as storage in PSMCT16 does. The carrier is
   512 dots wide, with each low-resolution SNES pixel duplicated. */
static inline Uint16 SnesPPUProbeColor(Uint32 rgba)
{
    return (Uint16)(((rgba >> 3) & 31u) |
                    ((rgba >> 6) & 0x3e0u) |
                    ((rgba >> 9) & 0x7c00u) |
                    ((rgba >> 16) & 0x8000u));
}
static inline void SnesPPUProbeExpandDirect(Uint32 *out, const Uint8 *indices,
                                           const Uint32 *palette)
{
    for (unsigned x = 0; x < 256; ++x)
    {
        unsigned i = indices[x];
        unsigned slot = (i & ~0x18u) | ((i & 0x10u) >> 1) | ((i & 8u) << 1);
        Uint32 p = SnesPPUProbeColor(palette[slot]);
        out[x] = p | (p << 16);
    }
}
#endif
