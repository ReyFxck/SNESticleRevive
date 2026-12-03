#ifndef SNESTICLE_GS_BLACK_SPAN_H
#define SNESTICLE_GS_BLACK_SPAN_H
#include "gs.h"

/* A+D data/address pairs. Coordinates are exact integer boundaries;
   SCISSOR matches the carrier, not the video mode. PRIM has TME/ABE off. */
#define GS_BLACK_SPAN_REGS 7
static inline int GSBlackSpanExtends(unsigned first, unsigned count, unsigned line)
{
    return count != 0 && line < 256 && line == first + count;
}
static inline void GSBlackSpanRegisters(u64 *p, unsigned tbp,
                                       unsigned first, unsigned count)
{
    *p++ = GS_SET_FRAME(tbp / 32, 8, GS_PSMCT16, 0); *p++ = GS_REG_FRAME_1;
    *p++ = GS_SET_SCISSOR(0, 511, 0, 255); *p++ = GS_REG_SCISSOR_1;
    *p++ = GS_SET_XYOFFSET(0x8000, 0x8000); *p++ = GS_REG_XYOFFSET_1;
    *p++ = GS_SET_PRIM(6, 0, 0, 0, 0, 0, 1, 0, 0); *p++ = GS_REG_PRIM;
    *p++ = 0x3f80000000000000ULL; *p++ = GS_REG_RGBAQ;
    *p++ = GS_SET_XYZ(0x8000, (0x8000 + (first << 4)), 0); *p++ = GS_REG_XYZ2;
    *p++ = GS_SET_XYZ(0xa000, (0x8000 + ((first + count) << 4)), 0); *p++ = GS_REG_XYZ2;
}
#endif
