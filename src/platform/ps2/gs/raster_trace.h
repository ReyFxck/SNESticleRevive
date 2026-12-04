#ifndef SNESTICLE_RASTER_TRACE_H
#define SNESTICLE_RASTER_TRACE_H
#include <string.h>
/* Count destination rows at GIF submission, not merely PPU callbacks.
   This establishes coverage, not successful VRAM writes/readback. */
typedef struct {
    unsigned char hits[256];
    unsigned submits[4], rows[4], invalid;
} RasterTrace;
static inline void RasterTraceReset(RasterTrace *t) { memset(t, 0, sizeof(*t)); }
static inline void RasterTraceMark(RasterTrace *t, int first, unsigned count, unsigned kind)
{
    if (kind >= 4 || first < 0 || first >= 256 || count > 256u - (unsigned)first || !count) {
        ++t->invalid; return;
    }
    ++t->submits[kind]; t->rows[kind] += count;
    for (unsigned i = 0; i < count; ++i)
        if (t->hits[first+i] != 255) ++t->hits[first+i];
}
typedef struct { unsigned missing, duplicate; int firstMissing, firstDuplicate; } RasterCoverage;
static inline RasterCoverage RasterTraceCoverage(const RasterTrace *t, unsigned first, unsigned count)
{
    RasterCoverage c = {0, 0, -1, -1};
    if (first >= 256 || count > 256 - first) return c;
    for (unsigned y = first; y < first+count; ++y) {
        if (!t->hits[y]) { if (!c.missing++) c.firstMissing = (int)y; }
        else if (t->hits[y] > 1) { if (!c.duplicate++) c.firstDuplicate = (int)y; }
    }
    return c;
}
#endif
