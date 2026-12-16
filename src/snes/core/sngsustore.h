#ifndef SNGSUSTORE_H
#define SNGSUSTORE_H
#include "types.h"
#include <stdint.h>
#include <string.h>

#ifndef SNGSU_MMI_STORE
#define SNGSU_MMI_STORE 0
#endif

// Cache fill only, called with an aligned cache destination. Source is
// arbitrary cartridge memory; a native quad load is legal only if aligned.
_INLINE void SNGSUCopyCodeLine(Uint8 *dst, const Uint8 *src)
{
#if defined(__GNUC__)
    dst = (Uint8 *)__builtin_assume_aligned(dst, 16);
    if (!((uintptr_t)src & 15u))
    {
#if SNGSU_MMI_STORE && CODE_PLATFORM == CODE_PS2 && defined(__mips__)
        __asm__ volatile("lq $8,0(%1)\n\tsq $8,0(%0)"
            : : "r"(dst), "r"(src) : "$8", "memory");
#else
        __builtin_memcpy(dst, __builtin_assume_aligned(src, 16), 16);
#endif
        return;
    }
#endif
    memcpy(dst, src, 16);
}

// Complete word stores only: caller proves no guest observer or pending ROM
// event can distinguish the writes. The final pending byte is not included.
// Works on arbitrary host pointer alignment and never crosses a mirror edge.
_INLINE void SNGSUStoreCompleteWords(Uint8 *dst, Uint32 count, Uint16 value)
{
#if defined(__GNUC__) && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (!((uintptr_t)dst & 1))
    {
        const Uint32 pair = (Uint32)value | ((Uint32)value << 16);
        const Uint64 quad = (Uint64)pair | ((Uint64)pair << 32);
        // A long run that starts at an odd word offset can still use wide
        // stores after a short scalar prefix. Never align down or write
        // beyond count: the caller excluded the final pending-byte latch.
#if SNGSU_MMI_STORE && CODE_PLATFORM == CODE_PS2 && defined(__mips__)
        const unsigned align = 16;
        const unsigned threshold = 16;
#else
        const unsigned align = 8;
        const unsigned threshold = 8;
#endif
        if (count >= threshold)
        {
            unsigned head = ((align - ((uintptr_t)dst & (align - 1))) & (align - 1)) >> 1;
            count -= head;
            while (head--)
            {
                __builtin_memcpy(__builtin_assume_aligned(dst, 2), &value, 2);
                dst += 2;
            }
        }
#if SNGSU_MMI_STORE && CODE_PLATFORM == CODE_PS2 && defined(__mips__)
        // SQ aligns down on EE, so the explicit 16-byte guard is mandatory.
        // Eat complete 8-word groups only; the tail retains scalar ordering.
        if (count >= 8 && !((uintptr_t)dst & 15))
        {
            do {
                __asm__ volatile("pcpyld $8,%1,%1\n\tsq $8,0(%0)"
                    : : "r"(dst), "r"(quad) : "$8", "memory");
                dst += 16; count -= 8;
            } while (count >= 8);
        }
#endif
        if (count >= 4 && !((uintptr_t)dst & 7))
        {
            do {
                __builtin_memcpy(__builtin_assume_aligned(dst, 8), &quad, 8);
                dst += 8; count -= 4;
            } while (count >= 4);
        }
        if (count >= 2 && !((uintptr_t)dst & 3))
        {
            do {
                __builtin_memcpy(__builtin_assume_aligned(dst, 4), &pair, 4);
                dst += 4; count -= 2;
            } while (count >= 2);
        }
        while (count--)
        {
            __builtin_memcpy(__builtin_assume_aligned(dst, 2), &value, 2);
            dst += 2;
        }
        return;
    }
#endif
    while (count--)
    {
        dst[0] = (Uint8)value;
        dst[1] = (Uint8)(value >> 8);
        dst += 2;
    }
}
#endif
