#include <chrono>
#include <cstdio>
#include "snppudirectprobe.h"
static Uint32 rng=0x12345678;
static Uint32 next(){rng^=rng<<13; rng^=rng>>17; rng^=rng<<5; return rng;}
int main()
{
    Uint32 lut[256], out[256] _ALIGN(16);
    Uint8 index[256] _ALIGN(16);
    for(auto &x:lut) x=next();
    Uint32 digest=0;
    for(unsigned scenario=0;scenario<3;++scenario)
    {
        for(unsigned j=0;j<256;++j)
            index[j]= scenario==0 ? (j>>5) : scenario==1 && j%32<24 ? (j>>3) : next();
        auto start=std::chrono::steady_clock::now();
        for(unsigned i=0;i<180000;++i) {
            lut[i&255]=next();
            SnesPPUProbeFastDirect(out,index,lut);
            digest=digest*33+out[(i+7)&255];
        }
        printf("%u %.6f %08x\n",scenario,
          std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count(),digest);
    }
}
