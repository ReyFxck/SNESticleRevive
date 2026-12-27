#ifndef REVIVE_VU1_QUAD_PACKET_H
#define REVIVE_VU1_QUAD_PACKET_H
#include <stdint.h>
enum { REVIVE_QUAD_MAX=176, REVIVE_VU1_OUTPUT=512 };
typedef struct { uint32_t w[4]; } ReviveQuad;
static inline ReviveQuad ReviveQuadMake(int x, int y, unsigned slot, unsigned flip)
{
    uint32_t u=(slot&31u)*128u, v=(slot>>5)*128u;
    uint32_t u0=u+(flip&1u?128u:0u), u1=u+(flip&1u?0u:128u);
    uint32_t v0=v+(flip&2u?128u:0u), v1=v+(flip&2u?0u:128u);
    uint32_t x0=(uint16_t)(0x8000+x*16), y0=(uint16_t)(0x8000+y*16);
    uint32_t x1=(uint16_t)(x0+128u), y1=(uint16_t)(y0+128u);
    ReviveQuad q={{u0|(v0<<16), x0|(y0<<16), u1|(v1<<16), x1|(y1<<16)}};
    return q;
}
static inline ReviveQuad ReviveQuadTag(unsigned n)
{
    // NLOOP, EOP, FLG=REGLIST, NREG=4, registers UV XYZ2 UV XYZ2.
    ReviveQuad q={{0x8000u|n,0x44000000u,0x5353u,0}};
    return q;
}
static inline void ReviveQuadExpand(ReviveQuad q, ReviveQuad *out)
{
    ReviveQuad a={{q.w[0],0,q.w[1],0}}, b={{q.w[2],0,q.w[3],0}};
    out[0]=a; out[1]=b;
}
#endif
