#ifndef SNESTICLE_DISPLAY_LAYOUT_H
#define SNESTICLE_DISPLAY_LAYOUT_H

typedef struct {
    int x, y;
    unsigned width, height;
} GameViewport;

static inline int DisplayAlignInterlacedY(int origin, int offset)
{
    return (origin + offset) & ~1;
}

/* The UI always covers the physical framebuffer. The game rectangle alone
   is affected by game options. Widescreen is letterboxed inside the fixed
   4:3 raster, so the menu is never stretched or cropped. Offsets retain
   the old display-clock units; an offset may clip at the screen edges. */
static inline GameViewport DisplayGameViewport(unsigned fbWidth, unsigned fbHeight,
    int overscan, int wide, int offsetX, int offsetY,
    int vck, int magh, int interlaced)
{
    GameViewport v;
    if (overscan < 0) overscan = 0;
    if (overscan > 100) overscan = 100;
    if (offsetX < -64) offsetX = -64;
    if (offsetX > 64) offsetX = 64;
    if (offsetY < -64) offsetY = -64;
    if (offsetY > 64) offsetY = 64;
    v.width = fbWidth - 2 * (fbWidth * (unsigned)overscan / 1300);
    v.height = fbHeight - 2 * (fbHeight * (unsigned)overscan / 1300);
    if (wide) v.height = v.height * 3 / 4;
    if (interlaced) v.height &= ~1u;
    v.x = (int)(fbWidth - v.width) / 2 + offsetX * vck / (magh > 0 ? magh : 1);
    v.y = (int)(fbHeight - v.height) / 2 + offsetY;
    if (interlaced) v.y = DisplayAlignInterlacedY(v.y, 0);
    return v;
}

#endif
