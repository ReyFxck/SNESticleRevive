#include "quad_packet.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
    unsigned n=0;
    for (unsigned slot=0;slot<1024;slot++)
        for(unsigned flip=0;flip<4;flip++)
            for(int x=-8;x<=256;x+=8) {
                int y=(int)(slot%264)-8;
                ReviveQuad q=ReviveQuadMake(x,y,slot,flip), out[2];
                ReviveQuadExpand(q,out);
                unsigned su=(slot%32)*8,sv=(slot/32)*8;
                unsigned u0=su+((flip&1)?8:0),u1=su+((flip&1)?0:8);
                unsigned v0=sv+((flip&2)?8:0),v1=sv+((flip&2)?0:8);
                assert(out[0].w[0]==((u0*16)|((v0*16)<<16)));
                assert(out[1].w[0]==((u1*16)|((v1*16)<<16)));
                assert(out[0].w[2]==((uint32_t)(0x8000+x*16)|((uint32_t)(0x8000+y*16)<<16)));
                assert(out[1].w[2]==((uint32_t)(0x8000+(x+8)*16)|((uint32_t)(0x8000+(y+8)*16)<<16)));
                assert(!(out[0].w[1]|out[0].w[3]|out[1].w[1]|out[1].w[3]));
                n++;
            }
    for(unsigned i=1;i<=REVIVE_QUAD_MAX;i++){
        ReviveQuad t=ReviveQuadTag(i);
        assert(t.w[0]==(0x8000u|i) && t.w[1]==0x44000000u && t.w[2]==0x5353u && !t.w[3]);
        assert(REVIVE_VU1_OUTPUT+1+2*i<=1024 && 2+i<REVIVE_VU1_OUTPUT);
    }
    printf("VU1 packet model: %u quads, %u tag/length cases PASS (not VU execution)\n",n,REVIVE_QUAD_MAX);
}
