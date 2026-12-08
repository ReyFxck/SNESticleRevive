#include <initializer_list>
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
    // Exercise color math, saturation, clipping, subtraction, brightness,
    // fixed-color/backdrop fallback and byte-boundary mask order.
    assert(SnesPPUProbeBlendPixel(0xf8f8f8,0x808080,true,true,false,false,15)==0x80ffffffu);
    assert(SnesPPUProbeBlendPixel(0x102040,0x204010,true,true,false,true,15)==0x80000030u);
    assert(SnesPPUProbeBlendPixel(0x112233,0x112233,true,true,true,false,15)==0x80102232u);
    assert(SnesPPUProbeBlendPixel(0xffffff,0,false,false,false,false,15)==0x80000000u);
    assert(SnesPPUProbeBlendPixel(0x808080,0,true,false,false,false,7)==0x803b3b3bu);
    Uint8 sub[256] = {}, on[32], math[32] = {}, half[32] = {};
    for (unsigned i=0;i<32;++i) on[i]=255;
    for (unsigned i=0;i<256;++i) index[i]=1;
    palette[1]=0x80001020; palette[2]=0x80004080;
    sub[7]=2; sub[8]=2;
    math[0]=0x80; math[1]=1; math[31]=0x80;
    half[1]=1;
    SnesPPUProbeCompose(out+1,index,sub,palette,on,math,half,0x00000808,false,false,15,false);
    assert(out[1]==0x80001020u);
    assert(out[8]==0x800050a0u);
    assert(out[9]==0x80002850u);
    assert(out[256]==0x80001828u);
    SnesPPUProbeCompose(out+1,index,sub,palette,on,math,half,0x00000808,true,false,15,false);
    assert(out[8]==0x80001828u);
    SnesPPUProbeCompose(out+1,index,sub,palette,0,0,0,0,false,false,15,true);
    assert(out[1]==0x80448044u);
    SnesPPUProbeCompose(out+1,index,sub,palette,0,0,0,0,false,false,15,false);
    assert(out[256]==0x80001020u);
    assert(out[0]==0x12345678 && out[257]==0x87654321);
    Uint32 lut[256], reference[256];
    for(unsigned i=0;i<256;++i) index[i]=(Uint8)i;
    for(unsigned carrier=0;carrier<2;++carrier) {
        SnesPPUProbeBuildLut(lut,palette,carrier!=0);
        SnesPPUProbeFastDirect(out+1,index,lut);
        SnesPPUProbeCompose(reference,index,sub,palette,0,0,0,0,
                            false,false,15,carrier!=0);
        for(unsigned x=0;x<256;++x) assert(out[x+1]==reference[x]);
        assert(out[0]==0x12345678 && out[257]==0x87654321);
    }
    // Mixed uniform and nonuniform eight-pixel cells, unaligned input
    // and output, arbitrary palette values. Check guard words.
    Uint8 offsetIndices[257];
    for (unsigned pass=0; pass<4096; ++pass) {
        for(unsigned x=0;x<256;++x)
            offsetIndices[x+1]=(Uint8)((x/8+pass)%3 ? (x*17+pass*3) : x/8+pass);
        for(unsigned j=0;j<256;++j) lut[j]=j*0x1234567u+pass;
        SnesPPUProbeFastDirect(out+1,offsetIndices+1,lut);
        for(unsigned x=0;x<256;++x) assert(out[x+1]==lut[offsetIndices[x+1]]);
        assert(out[0]==0x12345678 && out[257]==0x87654321);
    }
    std::puts("fast palette LUT: both carrier formats, exact reference match PASS");
    // Exhaust all per-channel pairs and compare complete mixed-mask lines
    // against the scalar probe, including palette index zero and brightness.
    for(unsigned a=0;a<256;++a) for(unsigned b=0;b<256;++b)
    for(unsigned halfFlag=0;halfFlag<2;++halfFlag) {
        Uint32 rgbA=a*0x010101u, rgbB=b*0x010101u;
        Uint32 pa=SnesPPUProbePack(rgbA), pb=SnesPPUProbePack(rgbB);
        assert(SnesPPUProbeUnpack(SnesPPUProbePackedMath<false>(pa,pb,halfFlag))==
             SnesPPUProbeBlendPixel(rgbA,rgbB,true,true,halfFlag,false,15));
        assert(SnesPPUProbeUnpack(SnesPPUProbePackedMath<true>(pa,pb,halfFlag))==
             SnesPPUProbeBlendPixel(rgbA,rgbB,true,true,halfFlag,true,15));
    }
    Uint32 packed[256], seed=1234567;
    for(unsigned scenario=0;scenario<128;++scenario) {
        for(unsigned j=0;j<256;++j) {
            seed=seed*1664525u+1013904223u;
            palette[j]=(seed&0xffffffu)| (j?0x80000000u:0u);
            index[j]=(Uint8)(seed>>24);
            sub[j]=(Uint8)(seed>>16);
        }
        for(unsigned j=0;j<32;++j) {
            seed=seed*1664525u+1013904223u;
            on[j]=(Uint8)seed; math[j]=(Uint8)(seed>>8); half[j]=(Uint8)(seed>>16);
            if(j%8==0) {on[j]=255; math[j]=0; half[j]=0;}
            if(j%8==1) {on[j]=0; math[j]=0;}
            if(j%8==2) {on[j]=255; math[j]=255; half[j]=0;}
            if(j%8==3) {on[j]=255; math[j]=255; half[j]=255;}
        }
        // Exercise uniform transparent/opaque subscreen cells, mixed
        // main indices, flat main cells and zero operands at all levels.
        palette[0] = 0x00000000;
        palette[1] = 0x80000000;
        for (unsigned j=0; (scenario&2) && j<32;++j)
        {
            if (j%4 == 0 || j%4 == 2)
                memset(index+j*8, (j+scenario)&255u, 8);
            if (j%4 != 1)
                memset(sub+j*8, j%3 == 0 ? 0 : j%3 == 1 ? 1 : 9, 8);
            if (j%4 == 2 || j%4 == 3)
            {
                on[j]=math[j]=255;
                half[j]=(scenario&1)?255:0;
            }
        }
        for(unsigned j=0;j<256;++j) packed[j]=SnesPPUProbePack(SnesPPUProbePalette(palette,j));
        for(unsigned carrier=0;carrier<2;++carrier)
        for(unsigned fixed=0;fixed<2;++fixed)
        for(unsigned subtract=0;subtract<2;++subtract)
        for(unsigned intensity=0;intensity<16;++intensity) {
            SnesPPUProbeBuildLut(lut,palette,carrier!=0);
            SnesPPUProbeCompose(reference,index,sub,palette,on,math,half,
                seed&0xffffffu,fixed,subtract,intensity,carrier);
            if(carrier) SnesPPUProbeComposeFast<true>(out+1,index,sub,lut,packed,on,math,half,seed&0xffffffu,fixed,subtract,intensity);
            else SnesPPUProbeComposeFast<false>(out+1,index,sub,lut,packed,on,math,half,seed&0xffffffu,fixed,subtract,intensity);
            for(unsigned x=0;x<256;++x) assert(out[x+1]==reference[x]);
            assert(out[0]==0x12345678 && out[257]==0x87654321);
        }
    }
    for(unsigned intensity=0;intensity<15;++intensity)
    for(unsigned carrier=0;carrier<2;++carrier) {
        SnesPPUProbeBuildLut(lut,palette,carrier!=0);
        SnesPPUProbeCompose(reference,index,sub,palette,0,0,0,0,false,false,intensity,carrier);
        if(carrier) SnesPPUProbeComposeFast<true>(out+1,index,sub,lut,packed,0,0,0,0,false,false,intensity);
        else SnesPPUProbeComposeFast<false>(out+1,index,sub,lut,packed,0,0,0,0,false,false,intensity);
        for(unsigned x=0;x<256;++x) assert(out[x+1]==reference[x]);
    }
    // A corrupted shadow LUT must restore the actual backdrop, including
    // intentionally blue/nonblack skies, never force palette index zero to black.
    for(unsigned carrier=0;carrier<2;++carrier)
    {
        SnesPPUProbePaletteTables tables;
        SnesPPUProbeFixedCache bound;
        bound.Reset();
        tables.Rebuild(palette,carrier,bound);
        const Uint32 colors[] = {0,0x00fa3234u,0x00123456u};
        for(Uint32 c : colors)
        {
            tables.Set(0,c,carrier,bound);
            assert(!tables.RepairBackdrop(c,carrier,bound));
            tables.lut[0] ^= 0x1234;
            assert(tables.RepairBackdrop(c,carrier,bound));
            assert(tables.lut[0] == SnesPPUProbeCarrier(c,carrier));
            tables.packed[0] ^= 0x1234;
            assert(tables.RepairBackdrop(c,carrier,bound));
            assert(tables.packed[0] == SnesPPUProbePack(c));
            assert(!tables.RepairBackdrop(c,carrier,bound));
        }
    }
    std::puts("backdrop shadow coherence: both carriers, black and colored backgrounds PASS");
    // Persistent effect cache: repeated lines, same palette index after
    // CGRAM changes, collisions, half flag, effect and format changes.
    SnesPPUProbeFixedCache cache;
    cache.Reset();
    for(unsigned trial=0;trial<512;++trial) {
        unsigned carrier=(trial/64)&1, subtract=(trial/32)&1;
        unsigned intensity=(trial/8)&15;
        Uint32 fixedColor=(trial/4)*0x010203u & 0xffffffu;
        for(unsigned i=0;i<256;++i) {
            index[i]=(Uint8)((i%8)*16 + (trial&7));
            sub[i]=0;
        }
        // Modify source colors on each line without invalidating the cache.
        palette[(trial&7)]=0x80000000u | ((trial*733u)&0xffffffu);
        for(unsigned i=0;i<256;++i)
            packed[i]=SnesPPUProbePack(SnesPPUProbePalette(palette,i));
        SnesPPUProbeBuildLut(lut,palette,carrier!=0);
        SnesPPUProbeCompose(reference,index,sub,palette,on,math,half,
                            fixedColor,true,subtract,intensity,carrier);
        for(unsigned repeat=0;repeat<2;++repeat) {
            if(carrier) SnesPPUProbeComposeFast<true>(out+1,index,sub,lut,packed,on,math,half,fixedColor,true,subtract,intensity,&cache);
            else SnesPPUProbeComposeFast<false>(out+1,index,sub,lut,packed,on,math,half,fixedColor,true,subtract,intensity,&cache);
            for(unsigned x=0;x<256;++x) assert(out[x+1]==reference[x]);
            assert(out[0]==0x12345678 && out[257]==0x87654321);
        }
    }
    // Direct dim cache remains correct with changing brightness, CGRAM,
    // carrier and mixed masks, without a fixed-color Prepare call.
    for(unsigned trial=0;trial<1024;++trial) {
        const unsigned carrier=(trial/19)&1, intensity=trial%15;
        seed=seed*1664525u+1013904223u;
        const unsigned idx=trial&255;
        palette[(idx&~0x18u)|((idx&0x10u)>>1)|((idx&8u)<<1)]=seed&0xffffffu;
        for(unsigned j=0;j<256;++j) {
            packed[j]=SnesPPUProbePack(SnesPPUProbePalette(palette,j));
            index[j]=(Uint8)(j+trial);
        }
        SnesPPUProbeBuildLut(lut,palette,carrier!=0);
        for(unsigned j=0;j<32;++j) {
            on[j]=j%3==0?255u:(j%3==1?0u:0xa5u);
            math[j]=half[j]=0;
        }
        SnesPPUProbeCompose(reference,index,sub,palette,on,math,half,0,false,false,intensity,carrier);
        for(unsigned repeat=0;repeat<2;++repeat) {
            if(carrier) SnesPPUProbeComposeFast<true>(out+1,index,sub,lut,packed,on,math,half,0,false,false,intensity,&cache);
            else SnesPPUProbeComposeFast<false>(out+1,index,sub,lut,packed,on,math,half,0,false,false,intensity,&cache);
            for(unsigned j=0;j<256;++j) assert(out[j+1]==reference[j]);
            assert(out[0]==0x12345678 && out[257]==0x87654321);
        }
    }
    // Exhaust all 256 main-window edge masks and the uniform fixed-only,
    // subtract-from-black shortcuts with independent half and brightness.
    for(unsigned carrier=0;carrier<2;++carrier)
    for(unsigned subMode=0;subMode<2;++subMode)
    for(unsigned subtract=0;subtract<2;++subtract)
    for(unsigned brightness: {0u,7u,15u})
    for(unsigned variant=0;variant<4;++variant)
    for(unsigned mask=0;mask<256;++mask)
    {
        for(unsigned x=0;x<256;++x) {
            index[x]=(Uint8)(x+mask);
            sub[x]=(Uint8)(x*3u);
        }
        for(unsigned j=0;j<32;++j) {
            on[j]=variant==0?mask:0;
            math[j]=variant==0?0:255;
            half[j]=variant==2?255:variant==3?mask:0;
        }
        const Uint32 fixed=0xfedcabu;
        for(unsigned j=0;j<256;++j) packed[j]=SnesPPUProbePack(SnesPPUProbePalette(palette,j));
        SnesPPUProbeBuildLut(lut,palette,carrier!=0);
        SnesPPUProbeCompose(reference,index,sub,palette,on,math,half,fixed,subMode,subtract,brightness,carrier);
        if(carrier) SnesPPUProbeComposeFast<true>(out+1,index,sub,lut,packed,on,math,half,fixed,subMode,subtract,brightness,&cache);
        else SnesPPUProbeComposeFast<false>(out+1,index,sub,lut,packed,on,math,half,fixed,subMode,subtract,brightness,&cache);
        for(unsigned x=0;x<256;++x) assert(out[x+1]==reference[x]);
    }
    // Trusted renderer-owned palette: rebuild, per-index CGRAM changes,
    // independent half masks, frame-to-frame effect reuse and epoch wrap.
    SnesPPUProbeFixedCache bound;
    bound.Reset();
    for(unsigned trial=0;trial<4096;++trial) {
        const unsigned carrier=(trial/53)&1, subtract=(trial/17)&1;
        const unsigned intensity=(trial/7)&15;
        const Uint32 fixedColor=((trial/11)*0x010203u)&0xffffffu;
        if (trial==2048) {
            bound.boundEpoch=0xffffffffu;
            bound.boundEffect=0xffffffffu;
        }
        for(unsigned j=0;j<256;++j) {
            seed=seed*1664525u+1013904223u;
            if ((trial&31)==0 || j==(trial&255)) palette[j]=(seed&0xffffffu)|(j?0x80000000u:0u);
            index[j]=(Uint8)(seed>>24);
            sub[j]=(Uint8)(seed>>16);
        }
        for(unsigned j=0;j<256;++j) {
            packed[j]=SnesPPUProbePack(SnesPPUProbePalette(palette,j));
            bound.BindPaletteEntry(j,packed[j]);
        }
        for(unsigned j=0;j<32;++j) {
            seed=seed*1664525u+1013904223u;
            on[j]=j%4==0?0:j%4==1?(Uint8)seed:255;
            math[j]=j%4==1?(Uint8)(seed>>8):255;
            half[j]=j%4==1?(Uint8)(seed>>16):j%4==2?0:255;
        }
        SnesPPUProbeBuildLut(lut,palette,carrier!=0);
        SnesPPUProbeCompose(reference,index,sub,palette,on,math,half,
            fixedColor,true,subtract,intensity,carrier);
        for(unsigned repetition=0;repetition<2;++repetition) {
            if(carrier) SnesPPUProbeComposeFast<true,true>(out+1,index,sub,lut,packed,on,math,half,fixedColor,true,subtract,intensity,&bound);
            else SnesPPUProbeComposeFast<false,true>(out+1,index,sub,lut,packed,on,math,half,fixedColor,true,subtract,intensity,&bound);
            for(unsigned x=0;x<256;++x) assert(out[x+1]==reference[x]);
            assert(out[0]==0x12345678 && out[257]==0x87654321);
        }
    }
    // Exercise the exact GS palette-table build/update API with a scratchpad
    // lifetime: poison the 2 KiB tables between rendered frames, but keep
    // the cache in EE RAM. A complete rebuild must restore every entry.
    struct PaletteScratch {
        Uint32 before[16];
        SnesPPUProbePaletteTables tables;
        Uint32 after[16];
    } scratch;
    static_assert(sizeof(SnesPPUProbePaletteTables)==2048, "scratch layout");
    memset(scratch.before, 0x63, sizeof(scratch.before));
    memset(scratch.after, 0x9a, sizeof(scratch.after));
    bound.Reset();
    for (unsigned frame=0;frame<128;++frame) {
        bool carrier=(frame/16)&1;
        memset(&scratch.tables, 0xed, sizeof(scratch.tables));
        scratch.tables.Rebuild(palette,carrier,bound);
        for (unsigned change=0;change<32;++change) {
            unsigned idx=(frame*32+change)&255;
            unsigned slot=(idx&~0x18u)|((idx&0x10u)>>1)|((idx&8u)<<1);
            seed=seed*1664525u+1013904223u;
            palette[slot]=(seed&0xffffffu)|(idx?0x80000000u:0);
            scratch.tables.Set(idx,palette[slot],carrier,bound);
            SnesPPUProbeBuildLut(lut,palette,carrier);
            for(unsigned x=0;x<256;++x) {
                index[x]=(Uint8)(x+idx);
                assert(scratch.tables.lut[x]==lut[x]);
                assert(scratch.tables.packed[x]==SnesPPUProbePack(SnesPPUProbePalette(palette,x)));
            }
            SnesPPUProbeFastDirect(out+1,index,scratch.tables.lut);
            for(unsigned x=0;x<256;++x) assert(out[x+1]==lut[index[x]]);
            SnesPPUProbeCompose(reference,index,sub,palette,on,math,half,
                0x834256,true,false,15,carrier);
            if(carrier) SnesPPUProbeComposeFast<true,true>(out+1,index,sub,scratch.tables.lut,scratch.tables.packed,on,math,half,0x834256,true,false,15,&bound);
            else SnesPPUProbeComposeFast<false,true>(out+1,index,sub,scratch.tables.lut,scratch.tables.packed,on,math,half,0x834256,true,false,15,&bound);
            for(unsigned x=0;x<256;++x) assert(out[x+1]==reference[x]);
        }
        for(unsigned x=0;x<16;++x) {
            assert(scratch.before[x]==0x63636363u);
            assert(scratch.after[x]==0x9a9a9a9au);
        }
    }
    // Compare the new dim direct table against the old scalar compositor,
    // including index zero alpha, both carriers, partial identity math,
    // raster CGRAM writes and a full palette replacement between frames.
    SnesPPUProbeDimLut dim;
    for (unsigned frame=0;frame<64;++frame) {
        const bool carrier = (frame / 16) & 1;
        dim.Reset();
        scratch.tables.Rebuild(palette,carrier,bound);
        for (unsigned level=0;level<15;++level) {
            for (unsigned change=0;change<4;++change) {
                const unsigned idx = (frame*13+level*7+change)&255;
                const unsigned slot=(idx&~0x18u)|((idx&0x10u)>>1)|((idx&8u)<<1);
                seed=seed*1664525u+1013904223u;
                palette[slot]=(seed&0xffffffu)|(idx?0x80000000u:0);
                scratch.tables.Set(idx,palette[slot],carrier,bound);
                dim.Set(idx,scratch.tables.packed[idx]);
                for(unsigned x=0;x<256;++x) index[x]=Uint8(x+idx);
                const Uint32 *dimLut = dim.TryGet(scratch.tables.packed,level,carrier);
                assert((dimLut != 0) == (change != 0));
                if (dimLut) SnesPPUProbeFastDirect(out+1,index,dimLut);
                else if (carrier) SnesPPUProbeComposeFast<true>(out+1,index,sub,scratch.tables.lut,scratch.tables.packed,0,0,0,0,false,false,level,&bound);
                else SnesPPUProbeComposeFast<false>(out+1,index,sub,scratch.tables.lut,scratch.tables.packed,0,0,0,0,false,false,level,&bound);
                SnesPPUProbeCompose(reference,index,sub,palette,0,0,0,0,false,false,level,carrier);
                for(unsigned x=0;x<256;++x) assert(out[x+1]==reference[x]);
                memset(on,0xff,sizeof(on));
                memset(math,0xa5,sizeof(math));
                memset(half,0,sizeof(half));
                SnesPPUProbeCompose(reference,index,sub,palette,on,math,half,0,true,change&1,level,carrier);
                for(unsigned x=0;x<256;++x) assert(out[x+1]==reference[x]);
            }
        }
    }
    std::puts("dim direct LUT: 3840 lines, all dim levels, both carriers and live palette writes PASS");
    std::puts("GS scratch palette tables: 128 rebuilds, 4096 live mutations, exact carriers and guards PASS");
    std::puts("bound fixed palette cache: 8192 lines, HDMA/CGRAM and epoch wrap PASS");
    std::puts("window special cases: 24576 exact lines PASS");
    std::puts("dim cache: 2048 lines with CGRAM/brightness/carrier changes PASS");
    std::puts("fixed color cache: 1024 lines, palette mutations and effect transitions PASS");
    std::puts("packed math: exhaustive channel pairs and 16384 mixed lines PASS");
    std::puts("full CPU raster probe: color math, brightness, masks, carriers PASS");
    std::puts("direct carrier probe: 65536 colors, 256 CLUT indices, bounds PASS");
}
