#include <chrono>
#include <cstdio>
#include <cstdlib>
#include "snppudirectprobe.h"
static Uint32 state=0x61230abc;
static Uint32 next(){ state^=state<<13; state^=state>>17; state^=state<<5; return state; }
int main(){
    Uint32 palette[256], packed[256], lut[256], out[256];
    Uint8 main[256], sub[256], on[32], math[32], half[32];
    Uint32 digest=0;
    for(unsigned j=0;j<256;++j) palette[j]=next()|0x80000000u;
    for(unsigned j=0;j<256;++j) packed[j]=SnesPPUProbePack(SnesPPUProbePalette(palette,j));
    SnesPPUProbeBuildLut(lut,palette,true);
    SnesPPUProbeFixedCache cache;
    for(unsigned scenario=0;scenario<10;++scenario){
        cache.Reset();
#if defined(SNPPU_BOUND_FIXED_CACHE)
        for(unsigned j=0;j<256;++j) cache.BindPaletteEntry(j,packed[j]);
#endif
        for(unsigned j=0;j<256;++j){main[j]=next();sub[j]=next();}
        for(unsigned j=0;j<32;++j){
            if(scenario==0){on[j]=j<7?0:j<12?255:j<18?0xa5:255;math[j]=j<18?0:255;half[j]=0;}
            if(scenario==1){on[j]=j<20?0:255;math[j]=255;half[j]=j%3?0:255;}
            if(scenario==2){on[j]=next();math[j]=next();half[j]=next();}
            if(scenario>=3){on[j]=255;math[j]=255;half[j]=j%2?255:0;}
        }
        // Large flat regions with detailed tiles between them. Subscreen
        // index zero uses fixed color, not the backdrop palette entry.
        if(scenario>=7) for(unsigned j=0;j<32;++j) {
            if(j%4!=3) memset(main+j*8,j,8);
            if(j%3!=2) memset(sub+j*8,j%2?0:9,8);
        }
        auto start=std::chrono::steady_clock::now();
        for(unsigned n=0;n<120000;++n){
            main[n&255]=(Uint8)(n>>4);
            Uint32 color=0x123456;
            if(scenario==8) color=0;
            if(scenario==4) color=(n*127u)&0xffffffu;
            if(scenario==5 && (n&31)==0) {
                unsigned j=(n>>5)&255;
                packed[j]=SnesPPUProbePack((n*127u)&0xffffffu);
#if defined(SNPPU_BOUND_FIXED_CACHE)
                cache.BindPaletteEntry(j,packed[j]);
#endif
            }
            if(scenario==6) color=((n>>4)*127u)&0xffffffu;
#if defined(SNPPU_BOUND_FIXED_CACHE)
            SnesPPUProbeComposeFast<true,true>(out
#else
            SnesPPUProbeComposeFast<true>(out
#endif
            ,main,sub,lut,packed,on,math,half,color,scenario!=2 && scenario!=8 && scenario!=9,scenario==1,15,&cache);
            digest=digest*33u+out[n&255];
        }
        printf("%u %.6f %08x\n",scenario,std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count(),digest);
    }
}
