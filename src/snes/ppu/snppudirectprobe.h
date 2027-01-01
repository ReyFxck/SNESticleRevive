#ifndef SNPPUDIRECTPROBE_H
#define SNPPUDIRECTPROBE_H
#define SNPPU_BOUND_FIXED_CACHE 1
#include "types.h"
#include <string.h>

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
static inline void SnesPPUProbeFill8(Uint32 *out, Uint32 color);
static inline void SnesPPUProbeFill16(Uint32 *out, Uint32 color);
static inline bool SnesPPUProbeFlat16(const Uint8 *indices)
{
    Uint64 lo, hi;
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
    // The renderer uses aligned 16-dot groups. Avoid GCC's LDL/LDR
    // pairs and temporary stack spills for a known aligned source.
    indices = (const Uint8 *)__builtin_assume_aligned(indices, 8);
#endif
    memcpy(&lo, indices, sizeof(lo));
    memcpy(&hi, indices + 8, sizeof(hi));
    return lo == hi && ((lo ^ (lo << 8)) >> 8) == 0;
}

static inline bool SnesPPUProbeFlat8(const Uint8 *indices)
{
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
    // The indexed main/sub rows are aligned to at least 16 bytes and all
    // callers pass eight-pixel cell boundaries. One native EE load and
    // a 64-bit adjacent-byte comparison avoid a second word load/branch.
    Uint64 v;
    memcpy(&v, __builtin_assume_aligned(indices, 8), sizeof(v));
    return ((v ^ (v << 8)) >> 8) == 0;
#else
    Uint32 lo, hi;
    memcpy(&lo, indices, sizeof(lo));
    memcpy(&hi, indices + 4, sizeof(hi));
    return lo == hi && ((lo ^ (lo >> 8)) & 0x00ffffffu) == 0;
#endif
}

/* Expand eight independent indexed pixels. The EE can issue other loads
   while an earlier index/palette load is pending. Keep the eight address
   calculations independent instead of generating a dependent loop for
   each pixel. The scalar reference has identical alpha semantics. */
static inline void SnesPPUProbeLookup8(Uint32 *out, const Uint8 *indices,
                                      const Uint32 *lut)
{
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
    __asm__ __volatile__(
        "lbu $8,0(%[src])\n\t"
        "lbu $9,1(%[src])\n\t"
        "lbu $10,2(%[src])\n\t"
        "lbu $11,3(%[src])\n\t"
        "lbu $12,4(%[src])\n\t"
        "lbu $13,5(%[src])\n\t"
        "lbu $14,6(%[src])\n\t"
        "lbu $15,7(%[src])\n\t"
        "sll $8,$8,2\n\t"
        "sll $9,$9,2\n\t"
        "sll $10,$10,2\n\t"
        "sll $11,$11,2\n\t"
        "sll $12,$12,2\n\t"
        "sll $13,$13,2\n\t"
        "sll $14,$14,2\n\t"
        "sll $15,$15,2\n\t"
        "addu $8,$8,%[lut]\n\t"
        "addu $9,$9,%[lut]\n\t"
        "addu $10,$10,%[lut]\n\t"
        "addu $11,$11,%[lut]\n\t"
        "addu $12,$12,%[lut]\n\t"
        "addu $13,$13,%[lut]\n\t"
        "addu $14,$14,%[lut]\n\t"
        "addu $15,$15,%[lut]\n\t"
        "lw $8,0($8)\n\t"
        "lw $9,0($9)\n\t"
        "lw $10,0($10)\n\t"
        "lw $11,0($11)\n\t"
        "lw $12,0($12)\n\t"
        "lw $13,0($13)\n\t"
        "lw $14,0($14)\n\t"
        "lw $15,0($15)\n\t"
        "sw $8,0(%[dst])\n\t"
        "sw $9,4(%[dst])\n\t"
        "sw $10,8(%[dst])\n\t"
        "sw $11,12(%[dst])\n\t"
        "sw $12,16(%[dst])\n\t"
        "sw $13,20(%[dst])\n\t"
        "sw $14,24(%[dst])\n\t"
        "sw $15,28(%[dst])\n\t"
        : : [dst] "r"(out), [src] "r"(indices), [lut] "r"(lut)
        : "$8","$9","$10","$11","$12","$13","$14","$15","memory");
#else
    for (unsigned j=0; j<8; ++j) out[j]=lut[indices[j]];
#endif
}

static inline void SnesPPUProbeFastDirect(Uint32 *out, const Uint8 *indices,
                                         const Uint32 *lut)
{
    // Avoid a per-cell branch for detailed textures. Probe four spaced
    // groups once and require at least two uniform groups before trying
    // the span path. This decision affects performance only.
    const unsigned flat = unsigned(SnesPPUProbeFlat8(indices)) +
        unsigned(SnesPPUProbeFlat8(indices + 64)) +
        unsigned(SnesPPUProbeFlat8(indices + 128)) +
        unsigned(SnesPPUProbeFlat8(indices + 192));
    if (flat < 2)
    {
        for (unsigned x = 0; x < 256; x += 8)
            SnesPPUProbeLookup8(out+x,indices+x,lut);
        return;
    }
    for (unsigned x = 0; x < 256; x += 16)
    {
        if (SnesPPUProbeFlat16(indices + x))
        {
            SnesPPUProbeFill16(out + x, lut[indices[x]]);
            continue;
        }
        if (SnesPPUProbeFlat8(indices+x))
            SnesPPUProbeFill8(out+x,lut[indices[x]]);
        else SnesPPUProbeLookup8(out+x,indices+x,lut);
        if (SnesPPUProbeFlat8(indices+x+8))
            SnesPPUProbeFill8(out+x+8,lut[indices[x+8]]);
        else SnesPPUProbeLookup8(out+x+8,indices+x+8,lut);
    }
}

/* Three independent 10-bit lanes, each containing one 8-bit component.
   The guard bits prevent carries/borrows from crossing RGB components. */
static inline Uint32 SnesPPUProbePack(Uint32 rgba)
{
    return (rgba & 255u) | ((rgba & 0xff00u) << 2) |
           ((rgba & 0xff0000u) << 4);
}
static inline Uint32 SnesPPUProbeUnpack(Uint32 packed)
{
    return 0x80000000u | (packed & 255u) |
           ((packed >> 2) & 0xff00u) | ((packed >> 4) & 0xff0000u);
}
static inline Uint32 SnesPPUProbeCarrier(Uint32 rgba, bool carrier16)
{
    if (!carrier16) return rgba;
    Uint32 p = SnesPPUProbeColor(rgba);
    return p | (p << 16);
}
static inline Uint32 SnesPPUProbeScale(Uint32 rgba, unsigned brightness)
{
    if (brightness == 128) return rgba;
    // R and B are separated by 16 bits; each product needs only 15.
    const Uint32 rb = ((rgba & 0x00ff00ffu) * brightness >> 7) & 0x00ff00ffu;
    const Uint32 g = ((rgba & 0x0000ff00u) * brightness >> 7) & 0x0000ff00u;
    return 0x80000000u | rb | g;
}
/* A dim, identity-math line uses the same output for every occurrence of
   a palette index. Build only the active brightness, and update individual
   CGRAM entries while it is live. No per-pixel tag lookup or RGB multiply.
   This LUT lives in EE RAM, not the fixed 2 KiB scratch palette slab. */
struct SnesPPUProbeDimLut
{
    Uint32 pixels[256];
    unsigned intensity = 16, pending = 16;
    bool carrier16 = false;
    void Reset() { intensity = pending = 16; }
    void Set(unsigned index, Uint32 packed)
    {
        if (intensity < 15)
            pixels[index] = SnesPPUProbeCarrier(
                SnesPPUProbeScale(SnesPPUProbeUnpack(packed), intensity * 128u / 15u), carrier16);
    }
    // Admit only after two observations of the same level. A raster
    // effect changing brightness every line keeps the existing lazy path.
    const Uint32 *TryGet(const Uint32 *packed, unsigned level, bool carrier)
    {
        if (level >= 15) return 0;
        if (intensity != level || carrier16 != carrier) {
            if (pending != level) {
                pending = level;
                return 0;
            }
            intensity = level;
            carrier16 = carrier;
            for (unsigned i = 0; i < 256; ++i) Set(i, packed[i]);
        }
        pending = level;
        return pixels;
    }
};

template<bool Subtract>
static inline Uint32 SnesPPUProbePackedMath(Uint32 a, Uint32 b, bool half)
{
    const Uint32 channels = 0x0ff3fcffu;
    const Uint32 guards = 0x10040100u;
    if (half) {
        a = (a >> 1) & channels;
        b = (b >> 1) & channels;
        // Two halved 8-bit components sum to at most 254. No saturation
        // or cross-lane carry is possible in this case.
        if (!Subtract) return a + b;
    }
    if (Subtract) {
        Uint32 v = (a | guards) - b;
        Uint32 good = v & guards;
        return v & (good - (good >> 8));
    }
    Uint32 v = a + b;
    Uint32 overflow = v & guards;
    return (v | (overflow - (overflow >> 8))) & channels;
}

/* Avoid expanding to RGBA and quantizing it again in the common
   full-brightness native carrier. The RGB lanes are at bit 0/10/20,
   and PSMCT16 takes their top five bits. Alpha is always set for math. */
template<bool FullIntensity, bool Carrier16>
static inline Uint32 SnesPPUProbeFinishPacked(Uint32 packed, unsigned brightness)
{
    if (FullIntensity && Carrier16)
    {
        const Uint32 p = 0x8000u | ((packed >> 3) & 31u) |
            ((packed >> 8) & 0x3e0u) | ((packed >> 13) & 0x7c00u);
        return p | (p << 16);
    }
    Uint32 rgba = SnesPPUProbeUnpack(packed);
    if (!FullIntensity) rgba = SnesPPUProbeScale(rgba, brightness);
    return SnesPPUProbeCarrier(rgba, Carrier16);
}

/* Four independent full-brightness pixels. On the EE, the packed
   10-bit lanes fit in each of four native MMI words; all shifts below are
   per word. Explicit qword registers prevent compiler TI-mode splits.
   The portable implementation is also the reference for native tests. */
template<bool Subtract, bool Half>
static inline void SnesPPUProbeMath4(Uint32 *out,
    Uint32 a0, Uint32 a1, Uint32 a2, Uint32 a3,
    Uint32 b0, Uint32 b1, Uint32 b2, Uint32 b3)
{
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
    if (!((unsigned long)out & 15u))
    {
        static const Uint32 masks[6][4] __attribute__((aligned(16))) = {
            {0x0ff3fcffu,0x0ff3fcffu,0x0ff3fcffu,0x0ff3fcffu},
            {0x10040100u,0x10040100u,0x10040100u,0x10040100u},
            {31u,31u,31u,31u},
            {0x3e0u,0x3e0u,0x3e0u,0x3e0u},
            {0x7c00u,0x7c00u,0x7c00u,0x7c00u},
            {0x8000u,0x8000u,0x8000u,0x8000u}
        };
        // Keep the whole operation inside one assembly block so neither the
        // register allocator nor a scalar instruction may spill a qword.
        __asm__ __volatile__(
            "pextlw $8,%2,%1\n\t"
            "pextlw $9,%4,%3\n\t"
            "pcpyld $8,$9,$8\n\t"
            "pextlw $9,%6,%5\n\t"
            "pextlw $10,%8,%7\n\t"
            "pcpyld $9,$10,$9\n\t"
            ".if %10\n\t"
            "lq $11,0(%9)\n\t"
            "psrlw $8,$8,1\n\t"
            "psrlw $9,$9,1\n\t"
            "pand $8,$8,$11\n\t"
            "pand $9,$9,$11\n\t"
            ".endif\n\t"
            ".if %11\n\t"
            "lq $11,16(%9)\n\t"
            "por $8,$8,$11\n\t"
            "psubw $8,$8,$9\n\t"
            "pand $10,$8,$11\n\t"
            "psrlw $11,$10,8\n\t"
            "psubw $10,$10,$11\n\t"
            "pand $8,$8,$10\n\t"
            ".else\n\t"
            "paddw $8,$8,$9\n\t"
            ".if %10 == 0\n\t"
            "lq $11,16(%9)\n\t"
            "pand $10,$8,$11\n\t"
            "psrlw $11,$10,8\n\t"
            "psubw $10,$10,$11\n\t"
            "por $8,$8,$10\n\t"
            "lq $11,0(%9)\n\t"
            "pand $8,$8,$11\n\t"
            ".endif\n\t"
            ".endif\n\t"
            // Direct RGB5551 quantization, then duplicate the low half.
            "psrlw $9,$8,3\n\t"
            "lq $11,32(%9)\n\t"
            "pand $9,$9,$11\n\t"
            "psrlw $10,$8,8\n\t"
            "lq $11,48(%9)\n\t"
            "pand $10,$10,$11\n\t"
            "por $9,$9,$10\n\t"
            "psrlw $10,$8,13\n\t"
            "lq $11,64(%9)\n\t"
            "pand $10,$10,$11\n\t"
            "por $9,$9,$10\n\t"
            "lq $11,80(%9)\n\t"
            "por $9,$9,$11\n\t"
            "psllw $10,$9,16\n\t"
            "por $9,$9,$10\n\t"
            "sq $9,0(%0)"
            : : "r"(out), "r"(a0), "r"(a1), "r"(a2), "r"(a3),
                "r"(b0), "r"(b1), "r"(b2), "r"(b3), "r"(masks),
                "i"(Half), "i"(Subtract)
            : "$8","$9","$10","$11","memory");
        return;
    }
#endif
    out[0] = SnesPPUProbeFinishPacked<true,true>(SnesPPUProbePackedMath<Subtract>(a0,b0,Half),128);
    out[1] = SnesPPUProbeFinishPacked<true,true>(SnesPPUProbePackedMath<Subtract>(a1,b1,Half),128);
    out[2] = SnesPPUProbeFinishPacked<true,true>(SnesPPUProbePackedMath<Subtract>(a2,b2,Half),128);
    out[3] = SnesPPUProbeFinishPacked<true,true>(SnesPPUProbePackedMath<Subtract>(a3,b3,Half),128);
}

/* RGBA32 is the default PS2 carrier. Each byte is an independent
   channel, so use native unsigned byte saturation instead of unpacking
   the 10-bit scalar representation. Half math uses per-byte flooring:
   the mask removes the low bit shifted in from the next channel.
   Alpha is canonicalized after math, irrespective of palette alpha. */
template<bool Subtract, bool Half>
static inline void SnesPPUProbeMath4RGBA(Uint32 *out,
    Uint32 a0, Uint32 a1, Uint32 a2, Uint32 a3,
    Uint32 b0, Uint32 b1, Uint32 b2, Uint32 b3)
{
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
    if (!((unsigned long)out & 15u))
    {
        static const Uint32 masks[3][4] _ALIGN(16) = {
            {0x7f7f7f7fu,0x7f7f7f7fu,0x7f7f7f7fu,0x7f7f7f7fu},
            {0x00ffffffu,0x00ffffffu,0x00ffffffu,0x00ffffffu},
            {0x80000000u,0x80000000u,0x80000000u,0x80000000u}
        };
        __asm__ __volatile__(
            "pextlw $8,%2,%1\n\t"
            "pextlw $9,%4,%3\n\t"
            "pcpyld $8,$9,$8\n\t"
            "pextlw $9,%6,%5\n\t"
            "pextlw $10,%8,%7\n\t"
            "pcpyld $9,$10,$9\n\t"
            ".if %10\n\t"
            "lq $11,0(%9)\n\t"
            "psrlw $8,$8,1\n\t"
            "psrlw $9,$9,1\n\t"
            "pand $8,$8,$11\n\t"
            "pand $9,$9,$11\n\t"
            ".endif\n\t"
            ".if %11\n\t"
            "psubub $8,$8,$9\n\t"
            ".else\n\t"
            "paddub $8,$8,$9\n\t"
            ".endif\n\t"
            "lq $10,16(%9)\n\t"
            "lq $11,32(%9)\n\t"
            "pand $8,$8,$10\n\t"
            "por $8,$8,$11\n\t"
            "sq $8,0(%0)"
            : : "r"(out), "r"(a0), "r"(a1), "r"(a2), "r"(a3),
                "r"(b0), "r"(b1), "r"(b2), "r"(b3), "r"(masks),
                "i"(Half), "i"(Subtract)
            : "$8","$9","$10","$11","memory");
        return;
    }
#endif
    out[0] = SnesPPUProbeBlendPixel(a0,b0,true,true,Half,Subtract,15);
    out[1] = SnesPPUProbeBlendPixel(a1,b1,true,true,Half,Subtract,15);
    out[2] = SnesPPUProbeBlendPixel(a2,b2,true,true,Half,Subtract,15);
    out[3] = SnesPPUProbeBlendPixel(a3,b3,true,true,Half,Subtract,15);
}

template<bool Subtract, bool Half, bool Masked = false>
static inline void SnesPPUProbeMath8FixedRGBA(Uint32 *, const Uint8 *,
    const Uint32 *, Uint32, unsigned subMask = 255);

template<bool Subtract, bool Half>
static __attribute__((noinline)) void SnesPPUProbeMath8DimFixedRGBA(
    Uint32 *, const Uint8 *, const Uint32 *, Uint32,
    unsigned, unsigned, unsigned, unsigned);

template<bool Subtract, bool Half>
static inline bool SnesPPUProbeCheckFlatMath8RGBA(const Uint32 *a, const Uint32 *b)
{
    const Uint8 indices[8] = {0,1,2,3,3,1,0,2};
    Uint32 output[8] _ALIGN(16);
    SnesPPUProbeMath8FixedRGBA<Subtract,Half>(output,indices,a,b[1]);
    for (unsigned j=0;j<8;++j)
        if (output[j] != SnesPPUProbeBlendPixel(a[indices[j]],b[1],true,true,Half,Subtract,15))
            return false;
    if (!Half)
    {
        const unsigned subMask = b[1] & 255u;
        SnesPPUProbeMath8FixedRGBA<Subtract,false,true>(output,indices,a,b[0],subMask);
        for (unsigned j=0;j<8;++j)
            if (output[j] != SnesPPUProbeBlendPixel(a[indices[j]],b[0],true,
                    (subMask & (1u << j)) != 0,false,Subtract,15))
                return false;
    }
    const unsigned level = b[3] % 15u;
    const unsigned m = b[0] & 255u, sub = b[1] & 255u, half = b[2] & 255u;
    SnesPPUProbeMath8DimFixedRGBA<Subtract,Half>(
        output,indices,a,b[3],level*128u/15u,m,sub,half);
    for (unsigned j=0;j<8;++j)
        if (output[j] != SnesPPUProbeBlendPixel(a[indices[j]],b[3],
                m & (1u << j),sub & (1u << j),Half && (half & (1u << j)),Subtract,level))
            return false;
    return true;
}

/* Test actual EE lane order, signed/unsigned saturation and quantization
   when the renderer is constructed. A compiler/assembler/toolchain change
   can never silently activate an incorrect native color math path. */
template<bool Subtract, bool Half>
static inline bool SnesPPUProbeCheckMath4(const Uint32 *a, const Uint32 *b)
{
    Uint32 output[4] _ALIGN(16);
    SnesPPUProbeMath4<Subtract,Half>(output,
        SnesPPUProbePack(a[0]), SnesPPUProbePack(a[1]),
        SnesPPUProbePack(a[2]), SnesPPUProbePack(a[3]),
        SnesPPUProbePack(b[0]), SnesPPUProbePack(b[1]),
        SnesPPUProbePack(b[2]), SnesPPUProbePack(b[3]));
    for (unsigned j=0; j<4; ++j)
        if (output[j] != SnesPPUProbeCarrier(
            SnesPPUProbeBlendPixel(a[j],b[j],true,true,Half,Subtract,15),true))
            return false;
    return true;
}
template<bool Subtract, bool Half>
static inline bool SnesPPUProbeCheckMath4RGBA(const Uint32 *a, const Uint32 *b)
{
    Uint32 output[4] _ALIGN(16);
    SnesPPUProbeMath4RGBA<Subtract,Half>(output,
        a[0],a[1],a[2],a[3],b[0],b[1],b[2],b[3]);
    for (unsigned j=0; j<4; ++j)
        if (output[j] != SnesPPUProbeBlendPixel(a[j],b[j],true,true,Half,Subtract,15))
            return false;
    return true;
}
static inline bool SnesPPUProbeCheckNativeMath()
{
    {
        Uint32 lut[256], result[8] _ALIGN(16);
        Uint8 input[8] _ALIGN(16);
        for (unsigned j=0;j<256;++j) lut[j]=0x80ff003du ^ (j*0x010203u);
        for (unsigned j=0;j<256;++j) {
            for (unsigned k=0;k<8;++k) input[k]=(Uint8)(j+k*37u);
            SnesPPUProbeLookup8(result,input,lut);
            for (unsigned k=0;k<8;++k)
                if (result[k]!=lut[input[k]]) return false;
        }
    }

    Uint32 rng = 0x913157acu;
    for (unsigned group=0; group<128; ++group)
    {
        Uint32 a[4], b[4];
        for (unsigned j=0; j<4; ++j)
        {
            rng = rng * 1664525u + 1013904223u; a[j] = rng;
            rng = rng * 1664525u + 1013904223u; b[j] = rng;
        }
        if (!group) {
            a[0]=0x00ffffffu; b[0]=0x00ffffffu;
            a[1]=0x00000000u; b[1]=0x00ffffffu;
            a[2]=0x00ffffffu; b[2]=0x00000000u;
            a[3]=0x00010203u; b[3]=0x00040302u;
        }
        if (!SnesPPUProbeCheckMath4<false,false>(a,b) ||
            !SnesPPUProbeCheckMath4<false,true>(a,b) ||
            !SnesPPUProbeCheckMath4<true,false>(a,b) ||
            !SnesPPUProbeCheckMath4<true,true>(a,b) ||
            !SnesPPUProbeCheckMath4RGBA<false,false>(a,b) ||
            !SnesPPUProbeCheckMath4RGBA<false,true>(a,b) ||
            !SnesPPUProbeCheckMath4RGBA<true,false>(a,b) ||
            !SnesPPUProbeCheckMath4RGBA<true,true>(a,b) ||
            !SnesPPUProbeCheckFlatMath8RGBA<false,false>(a,b) ||
            !SnesPPUProbeCheckFlatMath8RGBA<false,true>(a,b) ||
            !SnesPPUProbeCheckFlatMath8RGBA<true,false>(a,b) ||
            !SnesPPUProbeCheckFlatMath8RGBA<true,true>(a,b))
            return false;
    }
    return true;
}
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
static bool SnesPPUProbeMmiReady = false;
#endif

template<bool Subtract, bool Half>
static inline void SnesPPUProbeMath8(Uint32 *out, const Uint8 *main,
    const Uint8 *sub, const Uint32 *packed, Uint32 fixedColor, bool flatSub,
    Uint32 flatOperand)
{
    for (unsigned j=0; j<8; j+=4)
    {
        const unsigned s0 = flatSub ? 0 : sub[j];
        const unsigned s1 = flatSub ? 0 : sub[j+1];
        const unsigned s2 = flatSub ? 0 : sub[j+2];
        const unsigned s3 = flatSub ? 0 : sub[j+3];
        SnesPPUProbeMath4<Subtract,Half>(out+j,
            packed[main[j]], packed[main[j+1]],
            packed[main[j+2]], packed[main[j+3]],
            flatSub ? flatOperand : (s0 ? packed[s0] : fixedColor),
            flatSub ? flatOperand : (s1 ? packed[s1] : fixedColor),
            flatSub ? flatOperand : (s2 ? packed[s2] : fixedColor),
            flatSub ? flatOperand : (s3 ? packed[s3] : fixedColor));
    }
}

template<bool Subtract, bool Half>
static inline void SnesPPUProbeMath8RGBA(Uint32 *out, const Uint8 *main,
    const Uint8 *sub, const Uint32 *rgba, Uint32 fixedColor, bool flatSub,
    Uint32 flatOperand)
{
    for (unsigned j=0; j<8; j+=4)
    {
        const unsigned s0 = flatSub ? 0 : sub[j];
        const unsigned s1 = flatSub ? 0 : sub[j+1];
        const unsigned s2 = flatSub ? 0 : sub[j+2];
        const unsigned s3 = flatSub ? 0 : sub[j+3];
        SnesPPUProbeMath4RGBA<Subtract,Half>(out+j,
            rgba[main[j]], rgba[main[j+1]], rgba[main[j+2]], rgba[main[j+3]],
            flatSub ? flatOperand : (s0 ? rgba[s0] : fixedColor),
            flatSub ? flatOperand : (s1 ? rgba[s1] : fixedColor),
            flatSub ? flatOperand : (s2 ? rgba[s2] : fixedColor),
            flatSub ? flatOperand : (s3 ? rgba[s3] : fixedColor));
    }
}

#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
static inline const Uint32 *SnesPPUProbeLaneMask(unsigned bits)
{
    static const Uint32 enabled[16][4] _ALIGN(16) = {
        {0, 0, 0, 0},
        {~0u, 0, 0, 0},
        {0, ~0u, 0, 0},
        {~0u, ~0u, 0, 0},
        {0, 0, ~0u, 0},
        {~0u, 0, ~0u, 0},
        {0, ~0u, ~0u, 0},
        {~0u, ~0u, ~0u, 0},
        {0, 0, 0, ~0u},
        {~0u, 0, 0, ~0u},
        {0, ~0u, 0, ~0u},
        {~0u, ~0u, 0, ~0u},
        {0, 0, ~0u, ~0u},
        {~0u, 0, ~0u, ~0u},
        {0, ~0u, ~0u, ~0u},
        {~0u, ~0u, ~0u, ~0u},
    };
    return enabled[bits & 15u];
}
#endif

template<bool Subtract, bool Half, bool Masked>
static inline void SnesPPUProbeMath8FixedRGBA(Uint32 *out, const Uint8 *main,
    const Uint32 *rgba, Uint32 flatOperand, unsigned subMask)
{
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
    if (!((unsigned long)out & 15u))
    {
        // One broadcast operand and one mask setup serve both qwords.
        // All source pixels are independently indexed; no alpha or color
        // assumption is made about CGRAM. Half math floors both operands.
        static const Uint32 masks[3][4] _ALIGN(16) = {
            {0x7f7f7f7fu,0x7f7f7f7fu,0x7f7f7f7fu,0x7f7f7f7fu},
            {0x00ffffffu,0x00ffffffu,0x00ffffffu,0x00ffffffu},
            {0x80000000u,0x80000000u,0x80000000u,0x80000000u}
        };
        static_assert(!Masked || !Half, "Masked fixed-color math requires no halving");
        const Uint32 b = Half ? ((flatOperand >> 1) & 0x007f7f7fu) : flatOperand;
        __asm__ __volatile__(
            "pextlw $8,%[b],%[b]\n\t"
            "pcpyld $8,$8,$8\n\t"
            ".if %[masked]\n\t"
            "lq $13,0(%[enableLo])\n\t"
            "pand $8,$8,$13\n\t"
            ".endif\n\t"
            "lq $11,16(%[m])\n\t"
            "lq $12,32(%[m])\n\t"
            ".if %[half]\n\t"
            "lq $13,0(%[m])\n\t"
            ".endif\n\t"
            "pextlw $9,%[a1],%[a0]\n\t"
            "pextlw $10,%[a3],%[a2]\n\t"
            "pcpyld $9,$10,$9\n\t"
            ".if %[half]\n\t"
            "psrlw $9,$9,1\n\t"
            "pand $9,$9,$13\n\t"
            ".endif\n\t"
            ".if %[sub]\n\t"
            "psubub $9,$9,$8\n\t"
            ".else\n\t"
            "paddub $9,$9,$8\n\t"
            ".endif\n\t"
            "pand $9,$9,$11\n\t"
            "por $9,$9,$12\n\t"
            "sq $9,0(%[out])\n\t"
            ".if %[masked]\n\t"
            "pextlw $8,%[b],%[b]\n\t"
            "pcpyld $8,$8,$8\n\t"
            "lq $13,0(%[enableHi])\n\t"
            "pand $8,$8,$13\n\t"
            ".endif\n\t"
            "pextlw $9,%[a5],%[a4]\n\t"
            "pextlw $10,%[a7],%[a6]\n\t"
            "pcpyld $9,$10,$9\n\t"
            ".if %[half]\n\t"
            "psrlw $9,$9,1\n\t"
            "pand $9,$9,$13\n\t"
            ".endif\n\t"
            ".if %[sub]\n\t"
            "psubub $9,$9,$8\n\t"
            ".else\n\t"
            "paddub $9,$9,$8\n\t"
            ".endif\n\t"
            "pand $9,$9,$11\n\t"
            "por $9,$9,$12\n\t"
            "sq $9,16(%[out])"
            : : [out] "r"(out), [m] "r"(masks), [b] "r"(b),
                [a0] "r"(rgba[main[0]]), [a1] "r"(rgba[main[1]]),
                [a2] "r"(rgba[main[2]]), [a3] "r"(rgba[main[3]]),
                [a4] "r"(rgba[main[4]]), [a5] "r"(rgba[main[5]]),
                [a6] "r"(rgba[main[6]]), [a7] "r"(rgba[main[7]]),
                [half] "i"(Half), [sub] "i"(Subtract), [masked] "i"(Masked),
                [enableLo] "r"(Masked ? SnesPPUProbeLaneMask(subMask) : NULL),
                [enableHi] "r"(Masked ? SnesPPUProbeLaneMask(subMask >> 4) : NULL)
            : "$8","$9","$10","$11","$12","$13","memory");
        return;
    }
#endif
    if (Masked)
        for (unsigned j=0;j<8;++j)
            out[j] = SnesPPUProbeBlendPixel(rgba[main[j]],flatOperand,true,
                (subMask & (1u << j)) != 0,false,Subtract,15);
    else
        SnesPPUProbeMath8RGBA<Subtract,Half>(out,main,main,rgba,flatOperand,true,flatOperand);
}

// Process four independent RGBA pixels at a time. Saturate first,
// then expand and scale the byte lanes. Products fit in 16 bits even
// at full brightness (255 * 128), so PMFHL.LH is exact.
template<bool Subtract, bool Half>
static __attribute__((noinline)) void SnesPPUProbeMath8DimFixedRGBA(
    Uint32 *out, const Uint8 *main, const Uint32 *palette, Uint32 fixed,
    unsigned brightness, unsigned mainBits, unsigned subBits, unsigned halfBits)
{
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
    if (!((unsigned long)out & 15u))
    {
        static const Uint32 constants[3][4] _ALIGN(16) = {
            {0x7f7f7f7fu, 0x7f7f7f7fu, 0x7f7f7f7fu, 0x7f7f7f7fu},
            {0x00ffffffu, 0x00ffffffu, 0x00ffffffu, 0x00ffffffu},
            {0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u}
        };
        const Uint32 scale = brightness | (brightness << 16);
        for (unsigned j = 0; j < 8; j += 4)
        {
            __asm__ __volatile__(
                "pextlw $8,%[a1],%[a0]\n\t"
                "pextlw $9,%[a3],%[a2]\n\t"
                "pcpyld $8,$9,$8\n\t"
                "pextlw $9,%[fixed],%[fixed]\n\t"
                "pcpyld $9,$9,$9\n\t"
                "lq $10,0(%[m])\n\t"
                "lq $11,0(%[s])\n\t"
                "pand $8,$8,$10\n\t"
                "pand $9,$9,$11\n\t"
                ".if %[half]\n\t"
                "lq $12,0(%[constants])\n\t"
                "lq $13,0(%[h])\n\t"
                "psrlw $10,$8,1\n\t"
                "psrlw $11,$9,1\n\t"
                "pand $10,$10,$12\n\t"
                "pand $11,$11,$12\n\t"
                "pxor $10,$10,$8\n\t"
                "pxor $11,$11,$9\n\t"
                "pand $10,$10,$13\n\t"
                "pand $11,$11,$13\n\t"
                "pxor $8,$8,$10\n\t"
                "pxor $9,$9,$11\n\t"
                ".endif\n\t"
                ".if %[subtract]\n\t"
                "psubub $8,$8,$9\n\t"
                ".else\n\t"
                "paddub $8,$8,$9\n\t"
                ".endif\n\t"
                "pextlw $11,%[scale],%[scale]\n\t"
                "pcpyld $11,$11,$11\n\t"
                "pextlb $10,$0,$8\n\t"
                "pextub $8,$0,$8\n\t"
                "pmulth $0,$10,$11\n\t"
                "pmfhl.lh $10\n\t"
                "pmulth $0,$8,$11\n\t"
                "pmfhl.lh $8\n\t"
                "psrlh $10,$10,7\n\t"
                "psrlh $8,$8,7\n\t"
                "ppacb $8,$8,$10\n\t"
                "lq $10,16(%[constants])\n\t"
                "lq $11,32(%[constants])\n\t"
                "pand $8,$8,$10\n\t"
                "por $8,$8,$11\n\t"
                "sq $8,0(%[out])"
                : : [out] "r"(out+j), [fixed] "r"(fixed), [scale] "r"(scale),
                    [a0] "r"(palette[main[j]]), [a1] "r"(palette[main[j+1]]),
                    [a2] "r"(palette[main[j+2]]), [a3] "r"(palette[main[j+3]]),
                    [m] "r"(SnesPPUProbeLaneMask(mainBits >> j)),
                    [s] "r"(SnesPPUProbeLaneMask(subBits >> j)),
                    [h] "r"(Half ? SnesPPUProbeLaneMask(halfBits >> j) : NULL),
                    [constants] "r"(constants), [half] "i"(Half),
                    [subtract] "i"(Subtract)
                : "$8","$9","$10","$11","$12","$13","hi","lo","memory");
        }
        return;
    }
#endif
    for (unsigned j = 0; j < 8; ++j)
    {
        const unsigned bit = 1u << j;
        const Uint32 a = (mainBits & bit) ? SnesPPUProbePack(palette[main[j]]) : 0;
        const Uint32 b = (subBits & bit) ? SnesPPUProbePack(fixed) : 0;
        out[j] = SnesPPUProbeFinishPacked<false,false>(
            SnesPPUProbePackedMath<Subtract>(a,b,Half && (halfBits & bit)),brightness);
    }
}

template<bool Subtract, bool Half, bool Carrier16>
static inline void SnesPPUProbeMath8Native(Uint32 *out, const Uint8 *main,
    const Uint8 *sub, const Uint32 *lut, const Uint32 *packed,
    Uint32 fixedColor, bool flatSub, Uint32 flatOperand)
{
    if (Carrier16)
        SnesPPUProbeMath8<Subtract,Half>(out,main,sub,packed,fixedColor,flatSub,flatOperand);
    else if (flatSub)
        SnesPPUProbeMath8FixedRGBA<Subtract,Half>(
            out,main,lut,SnesPPUProbeUnpack(flatOperand));
    else
        SnesPPUProbeMath8RGBA<Subtract,Half>(out,main,sub,lut,
            SnesPPUProbeUnpack(fixedColor),false,0);
}

/* Reuse fixed-color results across scanlines. The key includes the actual
   packed source color, not just its palette index, so CGRAM/HDMA writes
   cannot expose stale output. The complete tag also contains the effect; changing effects needs no table clear. */
struct SnesPPUProbeFixedCache
{
    Uint32 effect;
    // Renderer-owned palette: invalidation is done once per changed
    // index, instead of loading and comparing a 64-bit RGB/effect key
    // for every pixel. Generic callers retain self-validating tags.
    Uint32 boundEpoch, boundEffect;
    bool fullReady, fullSeen;
    Uint32 boundSource[256], boundTag[512], boundPixel[512];
    void BindPaletteEntry(unsigned i, Uint32 source) {
        if (boundSource[i] == source) return;
        boundSource[i] = source;
        fullReady = fullSeen = false;
        boundTag[i] = boundTag[i+256] = 0;
    }
    void PrepareBound() {
        if (boundEffect == effect) return;
        boundEffect = effect;
        fullReady = fullSeen = false;
        if (++boundEpoch == 0) {
            memset(boundTag, 0, sizeof(boundTag));
            boundEpoch = 1;
        }
    }
    Uint64 key[512];
    Uint32 pixel[512];
    Uint64 dimKey[256];
    Uint32 dimPixel[256];
    void Reset() {
        effect = boundEffect = 0xffffffffu;
        boundEpoch = 1;
        fullReady = fullSeen = false;
        memset(boundSource, 0, sizeof(boundSource));
        memset(boundTag, 0, sizeof(boundTag));
        for (unsigned i=0;i<512;++i) key[i]=~(Uint64)0;
        for (unsigned i=0;i<256;++i) dimKey[i]=~(Uint64)0;
    }
    void Prepare(Uint32 fixedColor, unsigned intensity, bool subtract, bool carrier16)
    {
        Uint32 e = (fixedColor & 0xffffffu) | (intensity << 24) |
                   (Uint32(subtract) << 28) | (Uint32(carrier16) << 29);
        if (e == effect) return;
        effect = e;
        // Old entries are rejected by their complete effect/source tag.
    }
};

/* Real subscreen color math often combines the same few palette pairs
   over many neighboring pixels/lines. Index keys are valid only within
   one palette/effect generation; the owner invalidates at CGRAM changes.
   Keep this optional working set at 4 KiB (half of the EE D-cache).
   Back off on high-entropy scenes rather than thrashing the cache. */
struct SnesPPUProbePairCache
{
    enum { Slots = 512, KeyBits = 17 };
    struct Entry { Uint32 tag, pixel; };
    Entry entries[Slots];
    struct Cell {
        Uint64 main, sub;
        Uint32 tag;
        Uint32 pixel[8] _ALIGN(16);
    } _ALIGN(16);
    Cell cells[64];
    Uint32 cellProbes, cellMisses, cellLines, cellCooldown;
    Uint32 totalCellProbes, totalCellMisses, cellSkipped;
    Uint32 epoch, effect, probes, misses, lines, cooldown;
    Uint32 totalProbes, totalMisses, skipped;
    bool dirty;

    void Reset() {
        memset(entries, 0, sizeof(entries));
        memset(cells, 0, sizeof(cells));
        cellProbes = cellMisses = cellLines = cellCooldown = 0;
        totalCellProbes = totalCellMisses = cellSkipped = 0;
        epoch = 0; effect = ~0u; dirty = true;
        probes = misses = lines = cooldown = 0;
        totalProbes = totalMisses = skipped = 0;
    }
    void Invalidate() { dirty = true; }
    bool Prepare(Uint32 fixedColor, unsigned intensity, bool subtract, bool carrier16) {
        const Uint32 e = (fixedColor & 0xffffffu) | (intensity << 24) |
            (Uint32(subtract) << 28) | (Uint32(carrier16) << 29);
        if (dirty || e != effect) {
            effect = e; dirty = false;
            epoch += 1u << KeyBits;
            if (!epoch) {
                memset(entries, 0, sizeof(entries));
                memset(cells, 0, sizeof(cells));
                epoch = 1u << KeyBits;
            }
        }
        if (intensity == 15) {
            if (cellCooldown) { --cellCooldown; ++cellSkipped; return false; }
        } else if (cooldown) { --cooldown; ++skipped; return false; }
        return true;
    }
    void EndLine(bool full) {
        if (full) {
            if (++cellLines < 8) return;
            totalCellProbes += cellProbes; totalCellMisses += cellMisses;
            // Cache of complete groups pays off only for repeated cells.
            if (cellProbes >= 32 && cellMisses * 4 > cellProbes * 3) cellCooldown = 128;
            cellProbes = cellMisses = cellLines = 0;
            return;
        }
        if (++lines < 16) return;
        totalProbes += probes; totalMisses += misses;
        if (probes >= 128 && misses * 2 > probes) cooldown = 64;
        probes = misses = lines = 0;
    }
    static void CopyCell(Uint32 *out, const Uint32 *in) {
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
        if (!(((unsigned long)out | (unsigned long)in) & 15u)) {
            __asm__ __volatile__(
                "lq $8,0(%1)\n\t"
                "lq $9,16(%1)\n\t"
                "sq $8,0(%0)\n\t"
                "sq $9,16(%0)"
                : : "r"(out),"r"(in) : "$8","$9","memory");
            return;
        }
#endif
        memcpy(out,in,32);
    }
    // At full brightness retain MMI for new groups. Repeated groups skip
    // palette gathers, arithmetic, and individual pixel cache tags.
    Cell *ProbeCell(Uint32 *out,const Uint8 *main,const Uint8 *sub,bool half) {
        Uint64 a,b;
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
        memcpy(&a,__builtin_assume_aligned(main,8),8);
        memcpy(&b,__builtin_assume_aligned(sub,8),8);
#else
        memcpy(&a,main,8); memcpy(&b,sub,8);
#endif
        Uint64 folded=a ^ (a>>17) ^ (b<<9) ^ (b>>19);
        unsigned idx=(unsigned(folded) ^ unsigned(folded>>32) ^ (half?31:0))&63;
        Cell &c=cells[idx];
        const Uint32 tag=epoch|unsigned(half);
        ++cellProbes;
        if (c.tag==tag && c.main==a && c.sub==b) {
            CopyCell(out,c.pixel);
            return 0;
        }
        ++cellMisses;
        c.main=a; c.sub=b; c.tag=tag;
        return &c;
    }
    template<bool Subtract, bool Carrier16>
    void ComposeCell(Uint32 *out,const Uint8 *main,const Uint8 *sub,
        const Uint32 *lut,const Uint32 *packed,Uint32 fixedColor,
        bool half,bool flatSub,Uint32 flatOperand) {
        (void)lut; // Native MMI uses the RGBA palette; scalar builds use packed RGB.
        Cell *c=ProbeCell(out,main,sub,half);
        if (!c) return;
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
        if (SnesPPUProbeMmiReady) {
            if (half) SnesPPUProbeMath8Native<Subtract,true,Carrier16>(
                out,main,sub,lut,packed,fixedColor,flatSub,flatOperand);
            else SnesPPUProbeMath8Native<Subtract,false,Carrier16>(
                out,main,sub,lut,packed,fixedColor,flatSub,flatOperand);
        } else
#endif
        for (unsigned j=0;j<8;++j) {
            const unsigned si=sub[j];
            out[j]=SnesPPUProbeFinishPacked<true,Carrier16>(
                SnesPPUProbePackedMath<Subtract>(packed[main[j]],
                    flatSub ? flatOperand : (si ? packed[si] : fixedColor),half),128);
        }
        CopyCell(c->pixel,out);
    }
    template<bool Subtract, bool FullIntensity, bool Carrier16>
    Uint32 Get(unsigned mi, unsigned si, bool half, const Uint32 *packed,
               Uint32 fixedColor, unsigned brightness) {
        const Uint32 key = (mi << 9) | (si << 1) | unsigned(half);
        const Uint32 tag = epoch | key;
        Entry &e = entries[((mi * 33u) ^ (si * 17u) ^ (half ? 256u : 0)) & (Slots-1)];
        if (e.tag == tag) return e.pixel;
        ++misses;
        e.pixel = SnesPPUProbeFinishPacked<FullIntensity, Carrier16>(
            SnesPPUProbePackedMath<Subtract>(packed[mi],
                si ? packed[si] : fixedColor, half), brightness);
        e.tag = tag;
        return e.pixel;
    }
};

/* The two hot tables have the same lifetime and index ordering. On PS2
   they can share the renderer-owned scratchpad, without competing with
   the BG/OBJ/CPU working sets in the EE's 8 KiB data cache. */
struct SnesPPUProbePaletteTables
{
    Uint32 lut[256];
    Uint32 packed[256];

    void Set(unsigned index, Uint32 rgba, bool carrier16,
             SnesPPUProbeFixedCache &cache)
    {
        lut[index] = SnesPPUProbeCarrier(rgba, carrier16);
        packed[index] = SnesPPUProbePack(rgba);
        cache.BindPaletteEntry(index, packed[index]);
    }

    bool RepairBackdrop(Uint32 rgba, bool carrier16, SnesPPUProbeFixedCache &cache)
    {
        if (lut[0] == SnesPPUProbeCarrier(rgba, carrier16) &&
            packed[0] == SnesPPUProbePack(rgba))
            return false;
        Set(0, rgba, carrier16, cache);
        return true;
    }

    void Rebuild(const Uint32 *palette, bool carrier16,
                 SnesPPUProbeFixedCache &cache)
    {
        for (unsigned i = 0; i < 256; ++i)
            Set(i, SnesPPUProbePalette(palette, i), carrier16, cache);
    }
};

/* With backdrop-only unhalved addition and an unclipped main screen,
   every enabled lane has the same main operand (CGRAM[0]). Reuse its
   saturated sum with each possible subscreen entry across scanlines. */
template<bool Carrier16>
struct SnesPPUProbeBackdropLut
{
    Uint32 direct[256];
    Uint32 added[256];
    Uint32 fixed = 0;
    bool ready = false;

    void Invalidate() { ready = false; }

    void PaletteEntry(const SnesPPUProbePaletteTables &palette, unsigned index)
    {
        if (index == 0)
            Invalidate();
        else if (ready)
            Set(palette, index);
    }

    void Compose(Uint32 *out, const Uint8 *main, const Uint8 *sub,
        const Uint8 *subMask, const SnesPPUProbePaletteTables &palette,
        Uint32 fixedColor, const Uint8 *subOpacity = NULL)
    {
        if (!ready)
        {
            fixed = fixedColor;
            for (unsigned index = 0; index < 256; ++index)
                Set(palette, index);
            ready = true;
        }
        else if (fixed != fixedColor)
        {
            fixed = fixedColor;
            Set(palette, 0);
        }

        if (subOpacity)
            ComposeRow<true>(out, main, sub, subMask, subOpacity);
        else
            ComposeRow<false>(out, main, sub, subMask, NULL);
    }

private:
    template<bool Borrowed>
    void ComposeRow(Uint32 *out, const Uint8 *main, const Uint8 *sub,
        const Uint8 *subMask, const Uint8 *subOpacity) const
    {
        // Borrowed rows can start in the middle of a decoded tile.
        const bool subAligned = !Borrowed || ((unsigned long)sub & 7u) == 0;
        for (unsigned x = 0; x < 256; x += 8)
        {
            const unsigned mask = subMask[x >> 3];
            if (!mask)
            {
                if (SnesPPUProbeFlat8(main + x))
                    SnesPPUProbeFill8(out + x, direct[main[x]]);
                else
                    SnesPPUProbeLookup8(out + x, main + x, direct);
                continue;
            }

            const unsigned opaque = Borrowed ? subOpacity[x >> 3] : 255u;
            if (mask == 255 && opaque == 255)
            {
                if (subAligned && SnesPPUProbeFlat8(sub + x))
                    SnesPPUProbeFill8(out + x, added[sub[x]]);
                else
                    SnesPPUProbeLookup8(out + x, sub + x, added);
                continue;
            }
            if (mask == 255 && !opaque)
            {
                SnesPPUProbeFill8(out + x, added[0]);
                continue;
            }

            for (unsigned dot = 0; dot < 8; ++dot)
            {
                const unsigned bit = 1u << dot;
                out[x + dot] = (mask & bit) ?
                    added[(opaque & bit) ? sub[x + dot] : 0] : direct[main[x + dot]];
            }
        }
    }

    void Set(const SnesPPUProbePaletteTables &palette, unsigned index)
    {
        direct[index] = palette.lut[index] | (Carrier16 ? 0x80008000u : 0x80000000u);
        const Uint32 operand = index ? palette.packed[index] : SnesPPUProbePack(fixed);
        added[index] = SnesPPUProbeFinishPacked<true, Carrier16>(
            SnesPPUProbePackedMath<false>(palette.packed[0], operand, false), 128);
    }
};

template<bool Subtract, bool FullIntensity, bool Carrier16, bool Bound = false>
static inline Uint32 SnesPPUProbeFixedPixel(SnesPPUProbeFixedCache *cache,
    unsigned index, const Uint32 *packed, Uint32 fixedColor, bool half,
    unsigned brightness)
{
    unsigned slot = (index & 255u) | (half ? 256u : 0u);
    if (Bound && cache->boundTag[slot] == cache->boundEpoch)
        return cache->boundPixel[slot];
    const Uint32 source = packed[index];
    const Uint64 tag = (Uint64)source | ((Uint64)(cache ? cache->effect : 0) << 32);
    if (!Bound && cache && cache->key[slot] == tag) return cache->pixel[slot];
    Uint32 result = SnesPPUProbeFinishPacked<FullIntensity, Carrier16>(
        SnesPPUProbePackedMath<Subtract>(source, fixedColor, half), brightness);
    if (Bound) { cache->boundTag[slot] = cache->boundEpoch; cache->boundPixel[slot] = result; }
    else if (cache) { cache->key[slot] = tag; cache->pixel[slot] = result; }
    return result;
}

/* Direct brightness is independent of the fixed-color effect. Key by
   actual RGB, brightness and carrier (one carrier per renderer instance).
   CGRAM updates affect only the changed source indices. */
template<bool Carrier16>
static inline Uint32 SnesPPUProbeDimPixel(SnesPPUProbeFixedCache *cache,
    unsigned index, Uint32 source, unsigned brightness)
{
    // Compare the already-packed source before doing RGB extraction/multiply.
    const Uint64 tag = (Uint64)source | ((Uint64)brightness << 32) |
                       ((Uint64)Carrier16 << 40);
    if (cache && cache->dimKey[index] == tag) return cache->dimPixel[index];
    const Uint32 pixel = SnesPPUProbeCarrier(
        SnesPPUProbeScale(SnesPPUProbeUnpack(source),brightness),Carrier16);
    if (cache) { cache->dimKey[index]=tag; cache->dimPixel[index]=pixel; }
    return pixel;
}

static inline void SnesPPUProbeFill8(Uint32 *out, Uint32 color)
{
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
    if (!((unsigned long)out & 15u))
    {
        // Broadcast one word into a native EE qword, then store eight pixels.
        // Fixed MMI registers avoid GCC's split TI-mode store issue.
        __asm__ __volatile__(
            "pextlw $8,%1,%1\n\t"
            "pcpyld $8,$8,$8\n\t"
            "sq $8,0(%0)\n\t"
            "sq $8,16(%0)"
            : : "r"(out), "r"(color) : "$8","memory");
        return;
    }
#endif
    for (unsigned j=0;j<8;++j) out[j]=color;
}

static inline void SnesPPUProbeFill16(Uint32 *out, Uint32 color)
{
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
    if (!((unsigned long)out & 15u))
    {
        __asm__ __volatile__(
            "pextlw $8,%1,%1\n\t"
            "pcpyld $8,$8,$8\n\t"
            "sq $8,0(%0)\n\t"
            "sq $8,16(%0)\n\t"
            "sq $8,32(%0)\n\t"
            "sq $8,48(%0)"
            : : "r"(out), "r"(color) : "$8","memory");
        return;
    }
#endif
    for (unsigned j=0;j<16;++j) out[j]=color;
}

/* Process eight pixels per mask byte. Unaffected groups use the native
   palette directly, and full-intensity math avoids all multiplication.
   Fixed-sub is specialized so no subscreen read is performed. */
template<bool FixedSub, bool Subtract, bool FullIntensity, bool Carrier16, bool Bound = false>
static inline void SnesPPUProbeComposeFastImpl(Uint32 *out,
    const Uint8 *main, const Uint8 *sub, const Uint32 *lut,
    const Uint32 *packed, const Uint8 *mainMask, const Uint8 *subMask,
    const Uint8 *halfMask, Uint32 fixedColor, unsigned brightness,
    SnesPPUProbeFixedCache *cache, SnesPPUProbePairCache *pairs,
    const Uint32 *dimLut)
{
    for (unsigned group = 0; group < 32; ++group)
    {
        unsigned m = mainMask ? mainMask[group] : 255u;
        unsigned b = mainMask ? subMask[group] : 0u;
        unsigned h = mainMask ? halfMask[group] : 0u;
        unsigned x = group * 8;
        const Uint32 alpha = Carrier16 ? 0x80008000u : 0x80000000u;
        if (!(m | b))
        {
            SnesPPUProbeFill8(out+x, alpha);
            continue;
        }
        if (b == 0 && h == 0)
        {
            if (m == 255)
            {
                if (FullIntensity)
                {
                    if (SnesPPUProbeFlat8(main + x))
                        SnesPPUProbeFill8(out+x, lut[main[x]] | alpha);
                    else
                        for (unsigned j=0;j<8;++j) out[x+j] = lut[main[x+j]] | alpha;
                }
                else if (dimLut)
                {
                    if (SnesPPUProbeFlat8(main+x))
                        SnesPPUProbeFill8(out+x,dimLut[main[x]]);
                    else
                        SnesPPUProbeLookup8(out+x,main+x,dimLut);
                }
                else
                    for (unsigned j=0;j<8;++j)
                        out[x+j] = SnesPPUProbeDimPixel<Carrier16>(
                            cache,main[x+j],packed[main[x+j]],brightness);
            }
            else
            {
                // Window edges with no color math need only a visibility
                // test, not the generic two-operand mask/math path.
                for (unsigned j=0;j<8;++j)
                {
                    if (!(m & (1u << j))) out[x+j] = alpha;
                    else if (FullIntensity) out[x+j] = lut[main[x+j]] | alpha;
                    else if (dimLut) out[x+j] = dimLut[main[x+j]];
                    else out[x+j] = SnesPPUProbeDimPixel<Carrier16>(
                        cache,main[x+j],packed[main[x+j]],brightness);
                }
            }
            continue;
        }
        if (Subtract && m == 0)
        {
            // Saturating subtraction from a clipped black main is black
            // for every operand, even with independent half/brightness.
            SnesPPUProbeFill8(out+x, alpha);
            continue;
        }
        if (!Subtract && FixedSub && m == 0 && b == 255 &&
            (h == 0 || h == 255))
        {
            // Entire group selects only fixed color. Compute once.
            SnesPPUProbeFill8(out+x, SnesPPUProbeFinishPacked<FullIntensity, Carrier16>(
                SnesPPUProbePackedMath<false>(0, fixedColor, h != 0), brightness));
            continue;
        }
        /* Fixed-color effects with a uniform mask need no per-pixel
           mask decoding or subscreen reads. Select the half rule once. */
        if (FixedSub && m == 255 && b == 255 && (h == 0 || h == 255))
        {
            // For repeated fixed-color effects, the complete transformed
            // palette is already verified for this CGRAM/effect generation.
            if (Bound && cache->fullReady && !h)
            {
                if (SnesPPUProbeFlat8(main+x))
                    SnesPPUProbeFill8(out+x,cache->boundPixel[main[x]]);
                else
                    SnesPPUProbeLookup8(out+x,main+x,cache->boundPixel);
                continue;
            }
            if (FullIntensity && h == 0 && fixedColor == 0)
            {
                // Adding/subtracting black without halving is identity,
                // but still canonicalize alpha (including backdrop).
                if (SnesPPUProbeFlat8(main+x))
                    SnesPPUProbeFill8(out+x,lut[main[x]]|alpha);
                else
                    for (unsigned j=0;j<8;++j) out[x+j]=lut[main[x+j]]|alpha;
                continue;
            }
            // Flat backgrounds and large tiles often use the same index
            // for the entire cell. One cache lookup, two EE qword stores.
            if (SnesPPUProbeFlat8(main + x))
            {
                SnesPPUProbeFill8(out+x,
                    SnesPPUProbeFixedPixel<Subtract,FullIntensity,Carrier16,Bound>(
                        cache,main[x],packed,fixedColor,h != 0,brightness));
                continue;
            }
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
            // One fixed operand broadcasts through the native saturated
            // byte math. Avoid an indexed-cache tag test for every pixel
            // when HDMA changes the fixed RGB between raster lines.
            if (FullIntensity && SnesPPUProbeMmiReady)
            {
                if (Carrier16)
                {
                    if (h) SnesPPUProbeMath8<Subtract,true>(
                        out+x,main+x,sub,packed,fixedColor,true,fixedColor);
                    else SnesPPUProbeMath8<Subtract,false>(
                        out+x,main+x,sub,packed,fixedColor,true,fixedColor);
                }
                else
                {
                    const Uint32 operand = SnesPPUProbeUnpack(fixedColor);
                    if (h) SnesPPUProbeMath8FixedRGBA<Subtract,true>(out+x,main+x,lut,operand);
                    else SnesPPUProbeMath8FixedRGBA<Subtract,false>(out+x,main+x,lut,operand);
                }
                continue;
            }
#endif
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
            if (!FullIntensity && !Carrier16 && SnesPPUProbeMmiReady)
            {
                const Uint32 operand = SnesPPUProbeUnpack(fixedColor);
                if (h) SnesPPUProbeMath8DimFixedRGBA<Subtract,true>(
                    out+x,main+x,lut,operand,brightness,m,b,h);
                else SnesPPUProbeMath8DimFixedRGBA<Subtract,false>(
                    out+x,main+x,lut,operand,brightness,m,b,h);
                continue;
            }
#endif
            if (h == 0)
                for (unsigned j=0;j<8;++j)
                {
                    unsigned index = main[x+j];
                    out[x+j] = SnesPPUProbeFixedPixel<Subtract,FullIntensity,Carrier16,Bound>(
                        cache,index,packed,fixedColor,false,brightness);
                }
            else
                for (unsigned j=0;j<8;++j)
                {
                    unsigned index = main[x+j];
                    out[x+j] = SnesPPUProbeFixedPixel<Subtract,FullIntensity,Carrier16,Bound>(
                        cache,index,packed,fixedColor,true,brightness);
                }
            continue;
        }
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
        // A fixed operand can be zeroed per lane where a window disables
        // math. Fully visible, unhalved cells need no per-pixel mask walk.
        if (FixedSub && FullIntensity && !Carrier16 && m == 255 && b && !h &&
            SnesPPUProbeMmiReady)
        {
            SnesPPUProbeMath8FixedRGBA<Subtract,false,true>(out+x,main+x,lut,
                SnesPPUProbeUnpack(fixedColor),b);
            continue;
        }
#endif
        if (!FixedSub && m == 255 && b == 255 && (h == 0 || h == 255))
        {
            // Uniform subscreen math: decode only the actual palette indices.
            // Sub index zero still selects fixed color, as in the scalar path.
            const bool half = h != 0;
            if (SnesPPUProbeFlat8(sub + x))
            {
                const unsigned si = sub[x];
                const Uint32 operand = si ? packed[si] : fixedColor;
                if (FullIntensity && !half && operand == 0)
                {
                    if (SnesPPUProbeFlat8(main + x))
                        SnesPPUProbeFill8(out+x, lut[main[x]] | alpha);
                    else
                        for (unsigned j=0;j<8;++j)
                            out[x+j] = lut[main[x+j]] | alpha;
                    continue;
                }
                if (SnesPPUProbeFlat8(main + x))
                {
                    SnesPPUProbeFill8(out+x, SnesPPUProbeFinishPacked<FullIntensity, Carrier16>(
                        SnesPPUProbePackedMath<Subtract>(packed[main[x]],operand,half), brightness));
                    continue;
                }
                if (pairs && FullIntensity) {
                    pairs->ComposeCell<Subtract,Carrier16>(out+x,main+x,sub+x,lut,packed,
                        fixedColor,half,true,operand);
                    continue;
                }
                if (pairs) {
                    pairs->probes += 8;
                    for (unsigned j=0;j<8;++j)
                        out[x+j] = pairs->Get<Subtract,FullIntensity,Carrier16>(
                            main[x+j],si,half,packed,fixedColor,brightness);
                    continue;
                }
                // The operand no longer needs eight palette lookups or
                // transparent-index checks on a uniform subscreen cell.
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
                if (FullIntensity && SnesPPUProbeMmiReady)
                {
                    if (half) SnesPPUProbeMath8Native<Subtract,true,Carrier16>(out+x,main+x,sub+x,lut,packed,fixedColor,true,operand);
                    else SnesPPUProbeMath8Native<Subtract,false,Carrier16>(out+x,main+x,sub+x,lut,packed,fixedColor,true,operand);
                    continue;
                }
#endif
                for (unsigned j=0;j<8;++j)
                {
                    out[x+j] = SnesPPUProbeFinishPacked<FullIntensity, Carrier16>(
                        SnesPPUProbePackedMath<Subtract>(packed[main[x+j]],operand,half), brightness);
                }
                continue;
            }
            if (pairs && FullIntensity) {
                pairs->ComposeCell<Subtract,Carrier16>(out+x,main+x,sub+x,lut,packed,
                    fixedColor,half,false,0);
                continue;
            }
            if (pairs) {
                pairs->probes += 8;
                for (unsigned j=0;j<8;++j)
                    out[x+j] = pairs->Get<Subtract,FullIntensity,Carrier16>(
                        main[x+j],sub[x+j],half,packed,fixedColor,brightness);
                continue;
            }
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
            if (FullIntensity && SnesPPUProbeMmiReady)
            {
                if (half) SnesPPUProbeMath8Native<Subtract,true,Carrier16>(out+x,main+x,sub+x,lut,packed,fixedColor,false,0);
                else SnesPPUProbeMath8Native<Subtract,false,Carrier16>(out+x,main+x,sub+x,lut,packed,fixedColor,false,0);
                continue;
            }
#endif
            for (unsigned j=0;j<8;++j)
            {
                const unsigned si = sub[x+j];
                out[x+j] = SnesPPUProbeFinishPacked<FullIntensity, Carrier16>(
                    SnesPPUProbePackedMath<Subtract>(packed[main[x+j]],
                        si ? packed[si] : fixedColor, half), brightness);
            }
            continue;
        }
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
        // A solid subscreen cell uses the same operand for every enabled
        // lane, even when the color window only enables part of the cell.
        if (!FixedSub && FullIntensity && !Carrier16 && m == 255 && b && !h &&
            SnesPPUProbeMmiReady && SnesPPUProbeFlat8(sub+x))
        {
            const unsigned si = sub[x];
            SnesPPUProbeMath8FixedRGBA<Subtract,false,true>(out+x,main+x,lut,
                si ? lut[si] : SnesPPUProbeUnpack(fixedColor),b);
            continue;
        }
#endif
#if CODE_PLATFORM == CODE_PS2 && defined(__mips__)
        if (!FullIntensity && !Carrier16 && SnesPPUProbeMmiReady &&
            (FixedSub || SnesPPUProbeFlat8(sub+x)))
        {
            const unsigned si = FixedSub ? 0 : sub[x];
            const Uint32 operand = si ? lut[si] : SnesPPUProbeUnpack(fixedColor);
            if (h) SnesPPUProbeMath8DimFixedRGBA<Subtract,true>(
                out+x,main+x,lut,operand,brightness,m,b,h);
            else SnesPPUProbeMath8DimFixedRGBA<Subtract,false>(
                out+x,main+x,lut,operand,brightness,m,b,h);
            continue;
        }
#endif
        for (unsigned j = 0; j < 8; ++j, ++x)
        {
            unsigned bit = 1u << j;
            if (!(b & bit) && !(h & bit))
            {
                if (!(m & bit)) out[x] = alpha;
                else if (FullIntensity) out[x] = lut[main[x]] | alpha;
                else if (dimLut) out[x] = dimLut[main[x]];
                else out[x] = SnesPPUProbeDimPixel<Carrier16>(
                    cache,main[x],packed[main[x]],brightness);
                continue;
            }
            if (FixedSub && (m & bit) && (b & bit))
            {
                unsigned index = main[x];
                out[x] = SnesPPUProbeFixedPixel<Subtract,FullIntensity,Carrier16,Bound>(
                    cache,index,packed,fixedColor,(h & bit) != 0,brightness);
                continue;
            }
            if (!FixedSub && !FullIntensity && pairs && (m & bit) && (b & bit)) {
                ++pairs->probes;
                out[x] = pairs->Get<Subtract,FullIntensity,Carrier16>(
                    main[x],sub[x],(h & bit) != 0,packed,fixedColor,brightness);
                continue;
            }
            Uint32 a = (m & bit) ? packed[main[x]] : 0;
            Uint32 operand = 0;
            if (b & bit)
                operand = (FixedSub || !sub[x]) ? fixedColor : packed[sub[x]];
            out[x] = SnesPPUProbeFinishPacked<FullIntensity, Carrier16>(
                SnesPPUProbePackedMath<Subtract>(a, operand, (h & bit) != 0), brightness);
        }
    }
}

template<bool FixedSub, bool Subtract, bool Carrier16, bool Bound = false>
static inline void SnesPPUProbeComposeFastBrightness(Uint32 *out,
    const Uint8 *main, const Uint8 *sub, const Uint32 *lut,
    const Uint32 *packed, const Uint8 *mainMask, const Uint8 *subMask,
    const Uint8 *halfMask, Uint32 fixedColor, unsigned intensity,
    SnesPPUProbeFixedCache *cache, SnesPPUProbePairCache *pairs,
    const Uint32 *dimLut)
{
    const unsigned brightness = intensity * 128u / 15u;
    if (intensity == 15)
        SnesPPUProbeComposeFastImpl<FixedSub,Subtract,true,Carrier16,Bound>(
            out,main,sub,lut,packed,mainMask,subMask,halfMask,fixedColor,brightness,cache,pairs,dimLut);
    else
        SnesPPUProbeComposeFastImpl<FixedSub,Subtract,false,Carrier16,Bound>(
            out,main,sub,lut,packed,mainMask,subMask,halfMask,fixedColor,brightness,cache,pairs,dimLut);
}
template<bool Carrier16, bool Bound = false>
static inline void SnesPPUProbeComposeFast(Uint32 *out,
    const Uint8 *main, const Uint8 *sub, const Uint32 *lut,
    const Uint32 *packed, const Uint8 *mainMask, const Uint8 *subMask,
    const Uint8 *halfMask, Uint32 fixedColor, bool fixedSub,
    bool subtract, unsigned intensity, SnesPPUProbeFixedCache *cache = 0,
    SnesPPUProbePairCache *pairs = 0, const Uint32 *dimLut = 0)
{
    if (!intensity)
    {
        for (unsigned x = 0; x < 256; x += 8)
            SnesPPUProbeFill8(out+x, Carrier16 ? 0x80008000u : 0x80000000u);
        return;
    }
    // Unmasked dim lines do not need to visit 32 groups or decode masks.
    // Keep alpha semantics identical to the scalar compositor.
    if (!mainMask && intensity < 15)
    {
        const unsigned brightness = intensity * 128u / 15u;
        for (unsigned x=0;x<256;++x)
            out[x] = SnesPPUProbeDimPixel<Carrier16>(
                cache,main[x],packed[main[x]],brightness);
        return;
    }
    if (fixedSub && cache) {
        cache->Prepare(fixedColor, intensity, subtract, Carrier16);
        if (Bound) cache->PrepareBound();
    }
    // Full intensity uses complete repeated cells only; MMI handles misses.
    // Dim math uses palette pairs, where avoiding per-pixel scaling pays.
    if (fixedSub || !mainMask || !pairs ||
        !pairs->Prepare(fixedColor,intensity,subtract,Carrier16))
        pairs = 0;
    fixedColor = SnesPPUProbePack(fixedColor);
    if (Bound && fixedSub && cache && mainMask && intensity == 15 && fixedColor) {
        // When already prepared, the only scanline-level question is
        // whether all 256 dots use the same operation. Collapse four mask
        // bytes per test. Mixed lines use the LUT at eligible group edges.
        Uint32 nonuniform=0;
        for (unsigned g=0;g<32;g+=4) {
            Uint32 m,b,h;
            memcpy(&m,mainMask+g,4);
            memcpy(&b,subMask+g,4);
            memcpy(&h,halfMask+g,4);
            nonuniform |= ~(m&b) | h;
        }
        if (!cache->fullReady) {
            unsigned dense=32;
            if (nonuniform) {
                dense=0;
                for (unsigned g=0;g<32;++g)
                    dense += mainMask[g]==255 && subMask[g]==255 && halfMask[g]==0;
            }
            // Wait for another dense line with the same palette and effect:
            // raster-changing HDMA and sparse math never rebuild a full LUT.
            if (dense>=16) {
                if (cache->fullSeen) {
                    for (unsigned i=0;i<256;++i) {
                        cache->boundPixel[i] = subtract ?
                            SnesPPUProbeFixedPixel<true,true,Carrier16,true>(cache,i,packed,fixedColor,false,128) :
                            SnesPPUProbeFixedPixel<false,true,Carrier16,true>(cache,i,packed,fixedColor,false,128);
                    }
                    cache->fullReady=true;
                } else cache->fullSeen=true;
            }
        }
        if (cache->fullReady && !nonuniform) {
            SnesPPUProbeFastDirect(out,main,cache->boundPixel);
            return;
        }
    }
    if (fixedSub) {
        if (subtract) SnesPPUProbeComposeFastBrightness<true,true,Carrier16,Bound>(out,main,sub,lut,packed,mainMask,subMask,halfMask,fixedColor,intensity,cache,0,dimLut);
        else SnesPPUProbeComposeFastBrightness<true,false,Carrier16,Bound>(out,main,sub,lut,packed,mainMask,subMask,halfMask,fixedColor,intensity,cache,0,dimLut);
    } else {
        if (subtract) SnesPPUProbeComposeFastBrightness<false,true,Carrier16>(out,main,sub,lut,packed,mainMask,subMask,halfMask,fixedColor,intensity,cache,pairs,dimLut);
        else SnesPPUProbeComposeFastBrightness<false,false,Carrier16>(out,main,sub,lut,packed,mainMask,subMask,halfMask,fixedColor,intensity,cache,pairs,dimLut);
        if (pairs) pairs->EndLine(intensity == 15);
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
