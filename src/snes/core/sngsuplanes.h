#ifndef SNGSUPLANES_H
#define SNGSUPLANES_H
#include "types.h"
/* Return plane zero in the high byte, plane seven in the low byte.
   This orientation allows a native little-endian 64-bit load, without
   eight separate byte loads and a byte-order reversal. The anti-diagonal
   transpose maps color[p].bit[b] to bit (7-b)*8+(7-p).
   No alignment assumption: the original pixel cache layout is unchanged. */
_INLINE Uint64 SNGSUPackPixelPlanesMSB(const Uint8 *colors)
{
    Uint64 bits;
#if defined(__GNUC__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    __builtin_memcpy(&bits, colors, sizeof(bits));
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
_INLINE Uint8 SNGSUPixelCoverage(Uint8 flags)
{
    Uint32 bits = ((flags & 0xF0) >> 4) | ((flags & 0x0F) << 4);
    bits = ((bits & 0xCC) >> 2) | ((bits & 0x33) << 2);
    return (Uint8)(((bits & 0xAA) >> 1) | ((bits & 0x55) << 1));
}
#endif
