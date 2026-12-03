#ifndef SNESTICLE_DISPLAY_LAYOUT_H
#define SNESTICLE_DISPLAY_LAYOUT_H

/* gsKit independently rounds its interlaced offset down to an even number.
   Precombine the overscan origin and offset, then program this even origin
   with zero offset. This also works when the sum is negative. */
static inline int DisplayAlignInterlacedY(int origin, int offset)
{
    return (origin + offset) & ~1;
}

#endif
