#ifndef SNGSUPLANES_H
#define SNGSUPLANES_H
#include "types.h"
#include <stdint.h>
/* Return plane zero in the high byte, plane seven in the low byte.
   This orientation allows a native little-endian 64-bit load, without
   eight separate byte loads and a byte-order reversal. The anti-diagonal
   transpose maps color[p].bit[b] to bit (7-b)*8+(7-p).
   No alignment assumption: the original pixel cache layout is unchanged. */
template<bool aligned> _INLINE Uint64 SNGSUPackPixelPlanesImpl(const Uint8 *colors)
{
    Uint64 bits;
#if defined(__GNUC__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#if defined(__mips__) && CODE_PLATFORM == CODE_PS2
    if (aligned) {
        // The two pixel-cache rows are explicitly eight-byte aligned.
        // Use the same GNU alias type as the GSU prefix reset, avoiding
        // byte-wise memcpy expansion by the EE compiler.
        typedef Uint64 __attribute__((may_alias)) AlignedRow;
        bits = *reinterpret_cast<const AlignedRow *>(colors);
    } else
#endif
    {
        if (aligned) colors = (const Uint8 *)__builtin_assume_aligned(colors, 8);
        __builtin_memcpy(&bits, colors, sizeof(bits));
    }
#else
    bits = 0;
    for (unsigned i = 0; i < 8; ++i) bits |= (Uint64)colors[i] << (8 * i);
#endif
    Uint64 swap = (bits ^ (bits >> 9)) & 0x0055005500550055ULL;
    bits ^= swap ^ (swap << 9);
    swap = (bits ^ (bits >> 18)) & 0x0000333300003333ULL;
    bits ^= swap ^ (swap << 18);
    swap = (bits ^ (bits >> 36)) & 0x000000000F0F0F0FULL;
    return bits ^ swap ^ (swap << 36);
}
_INLINE Uint64 SNGSUPackPixelPlanesMSB(const Uint8 *colors)
{ return SNGSUPackPixelPlanesImpl<false>(colors); }
_INLINE Uint64 SNGSUPackAlignedPixelPlanesMSB(const Uint8 *colors)
{
    return SNGSUPackPixelPlanesImpl<true>(colors);
}
_INLINE Uint64 SNGSUPackPixelPlanes(const Uint8 *colors)
{
    // Compatibility/test API: plane zero in the low byte.
    Uint64 bits = SNGSUPackPixelPlanesMSB(colors);
#if defined(__GNUC__)
    return __builtin_bswap64(bits);
#else
    Uint64 reversed = 0;
    for (unsigned i = 0; i < 8; ++i) { reversed = (reversed << 8) | (Uint8)bits; bits >>= 8; }
    return reversed;
#endif
}
// Replace only the interior pixels. Bytes outside the covered range remain
// stale exactly as in scalar PLOT (important for state comparisons).
_INLINE void SNGSUFillAlignedPixelSpan(Uint8 *row, unsigned start, unsigned count,
                                      Uint8 even, Uint8 odd)
{
#if defined(__GNUC__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (!count) return;
    row = (Uint8 *)__builtin_assume_aligned(row, 8);
    Uint64 bits;
#if defined(__mips__) && CODE_PLATFORM == CODE_PS2
    typedef Uint64 __attribute__((may_alias)) AlignedRow;
    AlignedRow *nativeRow = reinterpret_cast<AlignedRow *>(row);
    bits = *nativeRow;
#else
    __builtin_memcpy(&bits, row, 8);
#endif
    const Uint32 pair = (Uint32)even | ((Uint32)odd << 8);
    const Uint32 pattern32 = pair | (pair << 16);
    const Uint64 pattern = (Uint64)pattern32 | ((Uint64)pattern32 << 32);
    const Uint64 mask = count == 8 ? ~(Uint64)0 :
        ((((Uint64)1 << (count * 8)) - 1) << (start * 8));
    bits = (bits & ~mask) | (pattern & mask);
#if defined(__mips__) && CODE_PLATFORM == CODE_PS2
    *nativeRow = bits;
#else
    __builtin_memcpy(row, &bits, 8);
#endif
#else
    for (unsigned i = start; i < start + count; ++i)
        row[i] = (i & 1) ? odd : even;
#endif
}

// Read two adjacent plane bytes from a non-wrapping mirror.
_INLINE Uint16 SNGSUReadPlanePair(const Uint8 *p, unsigned shift)
{
#if defined(__GNUC__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    Uint16 word;
    __builtin_memcpy(&word, p, 2);
    const Uint32 bits = word >> shift;
    return (Uint16)((bits & 1) | ((bits >> 7) & 2));
#else
    return (Uint16)(((p[0] >> shift) & 1) | (((p[1] >> shift) & 1) << 1));
#endif
}
_INLINE Uint8 SNGSUPixelCoverage(Uint8 flags)
{
    Uint32 bits = ((flags & 0xF0) >> 4) | ((flags & 0x0F) << 4);
    bits = ((bits & 0xCC) >> 2) | ((bits & 0x33) << 2);
    return (Uint8)(((bits & 0xAA) >> 1) | ((bits & 0x55) << 1));
}
#endif
