#ifndef SNESTICLE_RASTER_RECT_H
#define SNESTICLE_RASTER_RECT_H
typedef struct { int x0, y0, x1, y1; } RasterRect;
static inline int RasterClamp(int value, int limit)
{ return value < 0 ? 0 : value > limit ? limit : value; }
/* Partition the complement of an opaque blit into disjoint rectangles. */
static inline unsigned RasterBorders(RasterRect *out, int w, int h, RasterRect r)
{
    int x0 = RasterClamp(r.x0,w), x1 = RasterClamp(r.x1,w);
    int y0 = RasterClamp(r.y0,h), y1 = RasterClamp(r.y1,h);
    RasterRect candidates[4] = {{0,0,w,y0},{0,y1,w,h},{0,y0,x0,y1},{x1,y0,w,y1}};
    unsigned n = 0;
    if (x0 >= x1 || y0 >= y1) { RasterRect full={0,0,w,h}; out[0]=full; return 1; }
    for (unsigned i=0;i<4;++i)
        if (candidates[i].x0 < candidates[i].x1 && candidates[i].y0 < candidates[i].y1)
            out[n++] = candidates[i];
    return n;
}
#endif
