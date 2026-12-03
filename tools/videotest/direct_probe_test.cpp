#include <cassert>
#include <cstdio>
#include "snppudirectprobe.h"
int main()
{
    for (unsigned c=0;c<65536;++c) {
        Uint32 rgba = ((c & 31u)<<3) | ((c & 0x3e0u)<<6) |
                      ((c & 0x7c00u)<<9) | ((c & 0x8000u)<<16);
        assert(SnesPPUProbeColor(rgba)==c);
    }
    Uint32 palette[256], out[258];
    Uint8 index[256];
    for (unsigned i=0;i<256;++i) {
        unsigned slot=(i&~0x18u)|((i&0x10u)>>1)|((i&8u)<<1);
        palette[slot]=((i&31u)<<3)|(((i>>3)&31u)<<11)|
                      (((i^0x15u)&31u)<<19)|0x80000000u;
        index[i]=(Uint8)i;
    }
    out[0]=0x12345678; out[257]=0x87654321;
    SnesPPUProbeExpandDirect(out+1,index,palette);
    for(unsigned i=0;i<256;++i) {
        Uint32 v=0x8000u|(i&31u)|(((i>>3)&31u)<<5)|(((i^0x15u)&31u)<<10);
        assert(out[i+1]==(v|(v<<16)));
    }
    assert(out[0]==0x12345678 && out[257]==0x87654321);
    std::puts("direct carrier probe: 65536 colors, 256 CLUT indices, bounds PASS");
}
