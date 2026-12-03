#ifndef SNESTICLE_FONT_SCALE_H
#define SNESTICLE_FONT_SCALE_H

/* Horizontal source pixels must compensate for the two output scanlines
   covered by each row of an interlaced FRAME source. In compact mode keep
   at least one source pixel per glyph dot in either direction. */
static inline int FontIntegerScale(float sy, int compact, int halfHeightFrame)
{
    int n = (int)(sy + 0.999f);
    if (n < 1) n = 1;
    if (halfHeightFrame) n *= 2;
    if (compact && n > 1) n = (n + 1) / 2;
    return n;
}

#endif
