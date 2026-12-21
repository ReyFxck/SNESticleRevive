#include <cstdio>
#include <cstring>
#include "snppudirectprobe.h"

static Uint32 rng = 0x72ac951bu;
static Uint32 Next()
{
    rng = rng * 1664525u + 1013904223u;
    return rng >> 8;
}

template<bool Carrier16>
static bool CheckCompose()
{
    Uint8 main[256] _ALIGN(16), sub[256] _ALIGN(16);
    Uint8 m[32], b[32], h[32];
    Uint32 palette[256], expected[256] _ALIGN(16), actual[256] _ALIGN(16);
    SnesPPUProbePaletteTables tables;
    SnesPPUProbeFixedCache cache;
    cache.Reset();
    for (unsigned i=0; i<256; ++i)
        palette[i] = Next() | (i ? 0x80000000u : 0);
    tables.Rebuild(palette,Carrier16,cache);
    for (unsigned n=0; n<4096; ++n)
    {
        // Exercise CGRAM writes without clearing the bound palette cache,
        // including the special backdrop index.
        const unsigned idx = (n % 7 == 0) ? 0 : (Next() & 255);
        const unsigned slot = (idx & ~0x18u) | ((idx & 0x10u)>>1) | ((idx & 8u)<<1);
        palette[slot] = Next() | (idx ? 0x80000000u : 0);
        tables.Set(idx,palette[slot],Carrier16,cache);
        for (unsigned g=0; g<32; ++g)
        {
            unsigned a = Next() & 255, s = Next() & 255;
            for (unsigned j=0; j<8; ++j)
            {
                main[8*g+j] = (g%3 == 0) ? a : Next() & 255;
                sub[8*g+j] = (g%3 == 1) ? s : Next() & 255;
            }
            if (g % 7 == 0) memset(sub+8*g,0,8);
            m[g] = g%6 == 0 ? 0 : g%6 < 4 ? 255 : Next() & 255;
            b[g] = g%5 == 0 ? 0 : g%5 < 4 ? 255 : Next() & 255;
            h[g] = g%4 == 0 ? 0 : g%4 < 3 ? 255 : Next() & 255;
        }
        const bool fixed = (n & 1) != 0, subtract = (n & 2) != 0;
        const unsigned intensity = n%3 == 0 ? 15 : (n>>2)&15;
        const Uint32 fc = Next();
        SnesPPUProbeCompose(expected,main,sub,palette,m,b,h,fc,
                             fixed,subtract,intensity,Carrier16);
        SnesPPUProbeComposeFast<Carrier16,true>(actual,main,sub,tables.lut,tables.packed,
                                         m,b,h,fc,fixed,subtract,intensity,&cache);
        if (memcmp(actual,expected,sizeof(actual)))
        {
            for (unsigned x=0; x<256; ++x) if (actual[x]!=expected[x]) {
                std::printf("FAIL compose carrier=%d case=%u x=%u expected=%08x actual=%08x\n",
                            Carrier16,n,x,expected[x],actual[x]); break;
            }
            return false;
        }
        // Exact direct LUT, including alpha of palette 0 and 16-wide flat spans.
        if (n%3 == 0) memset(main,idx,sizeof(main));
        else if (n%3 == 1) for (unsigned x=0;x<256;x+=16) memset(main+x,Next()&255,16);
        SnesPPUProbeCompose(expected,main,sub,palette,0,0,0,fc,false,false,15,Carrier16);
        SnesPPUProbeFastDirect(actual,main,tables.lut);
        if (memcmp(actual,expected,sizeof(actual))) {
            std::printf("FAIL direct carrier=%d case=%u\n",Carrier16,n);
            return false;
        }
    }
    return true;
}

// Exercise every partial math byte with a fully visible main. No half
// math; sub palette zero is deliberately different from the fixed color.
template<bool Carrier16>
static bool CheckPartialMath()
{
    Uint8 main[256] _ALIGN(16), sub[256] _ALIGN(16), m[32], b[32], h[32];
    Uint32 palette[256], expected[256] _ALIGN(16), actual[256] _ALIGN(16);
    SnesPPUProbePaletteTables tables;
    SnesPPUProbeFixedCache cache;
    cache.Reset();
    for (unsigned i=0;i<256;++i) palette[i]=Next() | (i ? 0x80000000u : 0);
    tables.Rebuild(palette,Carrier16,cache);
    memset(m,255,sizeof(m)); memset(h,0,sizeof(h));
    for (unsigned mask=1;mask<255;++mask)
    for (unsigned subtract=0;subtract<2;++subtract)
    for (unsigned intensity=0;intensity<16;++intensity)
    {
        memset(b,mask,sizeof(b));
        for (unsigned x=0;x<256;++x) {
            main[x]=x%7 ? Next()&255 : 0;
            sub[x]=x%3 ? Next()&255 : 0;
        }
        const Uint32 fc=Next();
        SnesPPUProbeCompose(expected,main,sub,palette,m,b,h,fc,false,subtract,intensity,Carrier16);
        SnesPPUProbeComposeFast<Carrier16,true>(actual,main,sub,tables.lut,tables.packed,
            m,b,h,fc,false,subtract,intensity,&cache);
        if (memcmp(actual,expected,sizeof(actual))) {
            printf("FAIL partial sub mask=%02x carrier=%d intensity=%u subtract=%u\n",
                mask,Carrier16,intensity,subtract); return false;
        }
    }
    return true;
}

template<bool Carrier16>
static bool CheckPairCache()
{
    Uint8 main[256] _ALIGN(16), sub[256] _ALIGN(16), m[32], b[32], h[32];
    Uint32 palette[256], expected[256] _ALIGN(16), actual[256] _ALIGN(16);
    SnesPPUProbePaletteTables tables;
    SnesPPUProbeFixedCache cache;
    SnesPPUProbePairCache pairs;
    cache.Reset(); pairs.Reset();
    for (unsigned i=0;i<256;++i) palette[i]=Next();
    tables.Rebuild(palette,Carrier16,cache);
    Uint32 fc=0;
    for (unsigned n=0;n<8192;++n)
    {
        if (!(n%31)) {
            unsigned idx=(n%62) ? 0 : Next()&15;
            unsigned slot=(idx&~0x18u)|((idx&0x10u)>>1)|((idx&8u)<<1);
            palette[slot]=Next();
            tables.Set(idx,palette[slot],Carrier16,cache);
            pairs.Invalidate();
        }
        if (!(n%61)) fc=Next();
        if (n==4096) { pairs.epoch=0xfffe0000u; pairs.Invalidate(); }
        bool subtract=(n/55)&1;
        unsigned intensity=(n/37)&15;
        if ((n/256)%4==2) intensity=15;
        bool dense=(n/512)&1;
        for (unsigned g=0;g<32;++g) {
            m[g]=g%5 ? 255 : Next()&255;
            b[g]=g%7 ? 255 : Next()&255;
            h[g]=g%6 ? ((g&1)?0:255) : Next()&255;
            unsigned ss=Next()&15;
            for(unsigned j=0;j<8;++j) {
                main[g*8+j]=Next()&(dense?255:15);
                sub[g*8+j]=(g%3==0)?ss:Next()&(dense?255:15);
                if (!dense && g%4==1) {
                    main[g*8+j]=(j+g)%4; sub[g*8+j]=(2*j+g)%8;
                }
            }
        }
        const bool fixed=(n/128)%4 == 3;
        SnesPPUProbeCompose(expected,main,sub,palette,m,b,h,fc,fixed,subtract,intensity,Carrier16);
        SnesPPUProbeComposeFast<Carrier16,true>(actual,main,sub,tables.lut,tables.packed,
            m,b,h,fc,fixed,subtract,intensity,&cache,&pairs);
        if (memcmp(actual,expected,sizeof(actual))) {
            printf("FAIL pair cache carrier=%d iteration=%u\n",Carrier16,n); return false;
        }
    }
    if (!pairs.totalProbes || pairs.totalMisses >= pairs.totalProbes || !pairs.skipped || !pairs.totalCellProbes ||
        pairs.totalCellMisses >= pairs.totalCellProbes || !pairs.cellSkipped)
        return false;
    return true;
}

template<bool Subtract, bool Half, bool Carrier16>
static bool CheckMath8()
{
    Uint32 colors[256], packed[256], actual[8] _ALIGN(16);
    for (unsigned i=0;i<256;++i) { colors[i]=Next(); packed[i]=SnesPPUProbePack(colors[i]); }
    for (unsigned n=0;n<1024;++n)
    {
        Uint8 main[8], sub[8];
        for (unsigned j=0;j<8;++j) {
            main[j]=Next()&255; sub[j]=(j%3) ? Next()&255 : 0;
        }
        Uint32 fixed=Next(), uniform=Next();
        bool flat=(n&1)!=0;
        SnesPPUProbeMath8Native<Subtract,Half,Carrier16>(actual,main,sub,colors,packed,SnesPPUProbePack(fixed),
                                         flat,SnesPPUProbePack(uniform));
        for (unsigned j=0;j<8;++j)
            if (actual[j]!=SnesPPUProbeCarrier(SnesPPUProbeBlendPixel(colors[main[j]],
                        flat ? uniform : sub[j] ? colors[sub[j]] : fixed,
                        true,true,Half,Subtract,15),Carrier16)) return false;
    }
    return true;
}

template<bool Carrier16>
static bool CheckFixedFullLut()
{
    Uint8 main[256] _ALIGN(16), sub[256], m[32], b[32], h[32];
    Uint32 palette[256], expected[256] _ALIGN(16), actual[256] _ALIGN(16);
    SnesPPUProbePaletteTables tables;
    SnesPPUProbeFixedCache cache;
    cache.Reset();
    for (unsigned i=0;i<256;++i) palette[i]=Next();
    tables.Rebuild(palette,Carrier16,cache);
    for (unsigned n=0;n<512;++n) {
        if (!(n%16)) {
            unsigned idx=n%32 ? Next()&255 : 0;
            unsigned slot=(idx&~0x18u)|((idx&0x10u)>>1)|((idx&8u)<<1);
            palette[slot]=Next();
            tables.Set(idx,palette[slot],Carrier16,cache);
        }
        memset(m,255,sizeof(m)); memset(b,255,sizeof(b)); memset(h,0,sizeof(h));
        if ((n%16)>=8) { b[2]=0x39; h[3]=255; m[4]=0; }
        for(unsigned i=0;i<256;++i) { main[i]=Next()&255; sub[i]=Next()&255; }
        Uint32 fixed=(n/32)*0x10203u+0x514312u;
        bool subtract=(n/64)&1;
        SnesPPUProbeCompose(expected,main,sub,palette,m,b,h,fixed,true,subtract,15,Carrier16);
        SnesPPUProbeComposeFast<Carrier16,true>(actual,main,sub,tables.lut,tables.packed,
            m,b,h,fixed,true,subtract,15,&cache);
        if (memcmp(actual,expected,sizeof(actual))) return false;
        if (n%16==4 && !cache.fullReady) return false;
    }
    return true;
}

int main()
{
    if (!SnesPPUProbeCheckNativeMath()) {
        std::puts("FAIL packed four-lane math"); return 1;
    }
    if (!CheckMath8<false,false,true>() || !CheckMath8<false,true,true>() ||
        !CheckMath8<true,false,true>() || !CheckMath8<true,true,true>() ||
        !CheckMath8<false,false,false>() || !CheckMath8<false,true,false>() ||
        !CheckMath8<true,false,false>() || !CheckMath8<true,true,false>()) {
        std::puts("FAIL 8-pixel indexed math"); return 1;
    }
    if (!CheckFixedFullLut<false>() || !CheckFixedFullLut<true>()) {
        puts("FAIL stable fixed-color palette"); return 1;
    }
    puts("PASS 262144 stable fixed-color LUT pixels with CGRAM/effect/window changes");
    if (!CheckCompose<false>() || !CheckCompose<true>()) return 1;
    if (!CheckPairCache<false>() || !CheckPairCache<true>()) return 1;
    puts("PASS 4194304 adaptive pair/cell cache pixels with CGRAM/effect changes and generation wrap");
    if (!CheckPartialMath<false>() || !CheckPartialMath<true>()) return 1;
    puts("PASS 4161536 partial math pixels (all 254 mask patterns, all brightness levels)");
    std::puts("PASS 4096 math vectors, 65536 indexed math pixels and 4194304 composed/direct pixels, exact RGBA and native carrier");
    return 0;
}
