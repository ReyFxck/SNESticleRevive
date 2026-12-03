#ifndef SNESTICLE_DISPLAY_LAYOUT_H
#define SNESTICLE_DISPLAY_LAYOUT_H

/* NTSC/PAL interlaced FRAME mode, progressive SNES source.
   Five video clocks per source pixel preserve the old 640 * 4 aperture. */
#define SD_FRAME_SOURCE_WIDTH 512
#define SD_FRAME_SOURCE_HEIGHT 240
#define SD_FRAME_VCK 5

/* gsKit independently rounds its interlaced offset down to an even number.
   Precombine the overscan origin and offset, then program this even origin
   with zero offset. This also works when the sum is negative. */
static inline int DisplayAlignInterlacedY(int origin, int offset)
{
    return (origin + offset) & ~1;
}

#endif
