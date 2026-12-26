#ifndef SNESTICLE_SCREEN_BLIT_H
#define SNESTICLE_SCREEN_BLIT_H

#include "gs.h"
#include "raster_rect.h"

/* Pure geometry for the final GS sprite. GS raster pixel centres are at
   integer XY, while texel centres are at n+0.5. UV endpoints are exclusive
   and must not be clamped to the last texel. The sampling phase is half a
   DESTINATION pixel expressed in source texels (10.4 fixed point). */
typedef struct {
    int x, y, width, height;
    unsigned u0, v0, u1, v1;
} ScreenBlitRect;

static inline unsigned ScreenBlitPhase(unsigned source, unsigned dest)
{
    return (8u * source + dest / 2u) / dest;
}

static inline ScreenBlitRect ScreenBlitGeometryViewport(int x, int y, unsigned dstWidth,
    unsigned canvasHeight, unsigned texWidth, unsigned firstLine, unsigned lines)
{
    ScreenBlitRect r;
    const unsigned height = lines * canvasHeight / 240u;
    const unsigned phaseU = ScreenBlitPhase(texWidth, dstWidth);
    const unsigned phaseV = ScreenBlitPhase(lines, height);
    r.x = x;
    /* Preserve the original integer row centering at native heights.
       At custom heights, align the first line to the field grid. */
    if (canvasHeight % 240u == 0)
        r.y = y + (int)(((240u - lines) / 2u) * (canvasHeight / 240u));
    else
        r.y = y + (int)((canvasHeight - height) / 2u);
    if (canvasHeight > 240u) r.y &= ~1;
    r.width = (int)dstWidth;
    r.height = (int)height;
    r.u0 = phaseU;
    r.u1 = (texWidth << 4) + phaseU;
    r.v0 = (firstLine << 4) + phaseV;
    r.v1 = ((firstLine + lines) << 4) + phaseV;
    return r;
}

static inline ScreenBlitRect ScreenBlitGeometry(unsigned dstWidth,
    unsigned fbHeight, unsigned texWidth, unsigned firstLine, unsigned lines)
{
    return ScreenBlitGeometryViewport(0, 0, dstWidth, fbHeight, texWidth, firstLine, lines);
}

/* Rectangles use half-open pixel bounds, exactly like the screen sprite.
   Clear the complement every frame (including HUD/status remnants), not
   just when the viewport changes: the framebuffer is double-buffered. */
static inline unsigned ScreenBlitClearRects(const ScreenBlitRect *r,
    int width, int height, RasterRect out[4])
{
    RasterRect game = {r->x, r->y, r->x + r->width, r->y + r->height};
    return RasterBorders(out, width, height, game);
}

static inline unsigned ScreenClearRegisterCount(unsigned count)
{
    return count ? 2u + 2u * count : 0u;
}

/* Flat untextured, unblended zero-RGBA sprites, with the same integer
   GS coordinates as the opaque blit. No register changes if no border. */
static inline void ScreenClearRegisters(u64 *p, const RasterRect *r,
    unsigned count, unsigned offsetX, unsigned offsetY)
{
    if (!count) return;
    *p++ = GS_SET_PRIM(6, 0, 0, 0, 0, 0, 1, 0, 0); *p++ = GS_REG_PRIM;
    *p++ = 0x3f80000000000000ULL; *p++ = GS_REG_RGBAQ;
    for (unsigned i = 0; i < count; ++i)
    {
        *p++ = GS_SET_XYZ((offsetX + r[i].x0 * 16), (offsetY + r[i].y0 * 16), 0);
        *p++ = GS_REG_XYZ2;
        *p++ = GS_SET_XYZ((offsetX + r[i].x1 * 16), (offsetY + r[i].y1 * 16), 0);
        *p++ = GS_REG_XYZ2;
    }
}

#define SCREEN_BLIT_REGS 11

/* Actual A+D payload, also exercised by the host regression test. TEX1
   is written explicitly because the raw SNES blender can alter it
   without updating gsKit's state. The caller also sets gsKit's filter. */
static inline void ScreenBlitRegisters(u64 *p, const ScreenBlitRect *r,
    unsigned offsetX, unsigned offsetY, unsigned tbp, unsigned texWidth,
    unsigned psm, int linear, unsigned firstLine, unsigned lines, unsigned rgba)
{
    const unsigned x0 = offsetX + (r->x * 16);
    const unsigned y0 = offsetY + (r->y * 16);
    const unsigned x1 = x0 + (r->width << 4);
    const unsigned y1 = y0 + (r->height << 4);
    *p++ = 0; *p++ = GS_REG_TEXFLUSH;
    *p++ = GS_SET_TEX0(tbp, texWidth / 64, psm, texWidth == 512 ? 9 : 8,
                       8, 0, 0, 0, 0, 0, 0, 0);
    *p++ = GS_REG_TEX0_1;
    /* LCM=1, no mipmaps, MMAG/MMIN either nearest or linear. */
    *p++ = linear ? 0x61u : 1u; *p++ = GS_REG_TEX1_1;
    *p++ = GS_SET_CLAMP(2, 2, 0, texWidth - 1, firstLine, firstLine + lines - 1);
    *p++ = GS_REG_CLAMP_1;
    *p++ = GS_SET_PRIM(6, 0, 1, 0, 0, 0, 1, 0, 0);
    *p++ = GS_REG_PRIM;
    *p++ = (u64)rgba | (0x3f800000ULL << 32); *p++ = GS_REG_RGBAQ;
    *p++ = GS_SET_UV(r->u0, r->v0); *p++ = GS_REG_UV;
    *p++ = GS_SET_XYZ(x0, y0, 160); *p++ = GS_REG_XYZ2;
    *p++ = GS_SET_UV(r->u1, r->v1); *p++ = GS_REG_UV;
    *p++ = GS_SET_XYZ(x1, y1, 160); *p++ = GS_REG_XYZ2;
    /* The generic gsKit and legacy blender paths expect REPEAT. */
    *p++ = GS_SET_CLAMP(0, 0, 0, 0, 0, 0); *p++ = GS_REG_CLAMP_1;
}

#endif
