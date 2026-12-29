#ifndef _SNPPUVRAMLANE_H
#define _SNPPUVRAMLANE_H

#include "types.h"

/* Contiguous single-port DMA: each byte replaces one lane of a distinct
   VRAM word. The caller has already proved normal mapping, unit increment
   and an accessible VRAM bus. No rendering or other bus owner observes
   an intermediate byte of this staged burst. */
struct SnesPPUVramLaneResult
{
    Uint32 first, end, identical;
};

template <unsigned Shift>
_INLINE SnesPPUVramLaneResult SnesPPUCopyVRAMLane(
    Uint16 *vram, Uint32 address, const Uint8 *data, Uint32 count)
{
    SnesPPUVramLaneResult result = {count, 0, 0};
    const Uint16 lane = (Uint16)(0xffu << Shift);
    const Uint16 keep = (Uint16)~lane;
    Uint32 done = 0;
    while (done < count)
    {
        const Uint32 physical = (address + done) & 0x7fffu;
        Uint32 chunk = 0x8000u - physical;
        if (chunk > count - done) chunk = count - done;
        Uint16 *dst = vram + physical;
        for (Uint32 i = 0; i < chunk; ++i)
        {
            const Uint16 old = dst[i];
            const Uint16 value = (Uint16)((Uint16)data[done + i] << Shift);
            if ((old & lane) == value)
            {
                ++result.identical;
                continue;
            }
            dst[i] = (Uint16)((old & keep) | value);
            if (result.first == count) result.first = done + i;
            result.end = done + i + 1;
        }
        done += chunk;
    }
    return result;
}

#endif
