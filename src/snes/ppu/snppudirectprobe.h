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
static inline Uint32 SnesPPUProbePalette(const Uint32 *palette, unsigned i)
{
    unsigned slot = (i & ~0x18u) | ((i & 0x10u) >> 1) | ((i & 8u) << 1);
    return palette[slot];
}

/* Diagnostic reference for the existing GS passes, not a new SNES color
   accuracy model. Each operand is masked/halved before add/subtract and
   saturation, then the GS-style brightness factor is applied. */
static inline Uint32 SnesPPUProbeBlendPixel(Uint32 main, Uint32 sub,
    bool mainOn, bool subOn, bool half, bool subtract, unsigned intensity)
{
    Uint32 result = 0x80000000u;
    const unsigned brightness = intensity * 128u / 15u;
    for (unsigned shift = 0; shift < 24; shift += 8)
    {
        int a = mainOn ? ((main >> shift) & 255u) : 0;
        int b = subOn ? ((sub >> shift) & 255u) : 0;
        if (half) { a >>= 1; b >>= 1; }
        int c = subtract ? a - b : a + b;
        if (c < 0) c = 0;
        if (c > 255) c = 255;
        result |= ((unsigned)c * brightness >> 7) << shift;
    }
    return result;
}

/* mask bytes are LSB-first screen pixels; null means no color math.
   PSMCT32 and duplicated PSMCT16 carriers both occupy one word per pixel. */
static inline void SnesPPUProbeCompose(Uint32 *out, const Uint8 *main,
    const Uint8 *sub, const Uint32 *palette, const Uint8 *mainMask,
    const Uint8 *subMask, const Uint8 *halfMask, Uint32 fixedColor,
    bool fixedSub, bool subtract, unsigned intensity, bool carrier16)
{
    for (unsigned x = 0; x < 256; ++x)
    {
        Uint32 color = SnesPPUProbePalette(palette, main[x]);
        if (mainMask)
        {
            unsigned bit = 1u << (x & 7u), byte = x >> 3;
            Uint32 operand = (fixedSub || !sub[x]) ? fixedColor :
                SnesPPUProbePalette(palette, sub[x]);
            color = SnesPPUProbeBlendPixel(color, operand,
                (mainMask[byte] & bit) != 0, (subMask[byte] & bit) != 0,
                (halfMask[byte] & bit) != 0, subtract, intensity);
        }
        else if (intensity < 15)
            color = SnesPPUProbeBlendPixel(color, 0, true, false,
                                           false, false, intensity);
        if (carrier16)
        {
            Uint32 packed = SnesPPUProbeColor(color);
            color = packed | (packed << 16);
        }
        out[x] = color;
    }
}

/* Build a native-index LUT once per palette change; the hot path no
   longer permutes CSM1 addresses or branches per pixel. */
static inline void SnesPPUProbeBuildLut(Uint32 *lut, const Uint32 *palette,
                                       bool carrier16)
{
    for (unsigned i = 0; i < 256; ++i)
    {
        Uint32 color = SnesPPUProbePalette(palette, i);
        if (carrier16) {
            Uint32 p = SnesPPUProbeColor(color);
            color = p | (p << 16);
        }
        lut[i] = color;
    }
}
static inline void SnesPPUProbeFastDirect(Uint32 *out, const Uint8 *indices,
                                         const Uint32 *lut)
{
    for (unsigned x = 0; x < 256; x += 4)
    {
        out[x] = lut[indices[x]];
        out[x+1] = lut[indices[x+1]];
        out[x+2] = lut[indices[x+2]];
        out[x+3] = lut[indices[x+3]];
    }
}

static inline void SnesPPUProbeExpandDirect(Uint32 *out, const Uint8 *indices,
                                           const Uint32 *palette)
{
    for (unsigned x = 0; x < 256; ++x)
    {
        Uint32 p = SnesPPUProbeColor(SnesPPUProbePalette(palette, indices[x]));
        out[x] = p | (p << 16);
    }
}
#endif
