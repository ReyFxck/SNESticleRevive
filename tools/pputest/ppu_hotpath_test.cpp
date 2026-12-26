/* Differential tests of the actual normal-resolution BG hot paths. */
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <initializer_list>
#include "snppupalettedirty.h"
#include "snppudirectcolor.h"
#include "../../src/snes/ppu/snppurender8.cpp"
#include "../../src/snes/ppu/snppubg.cpp"

SnesChrLookupT _SnesPPU_PlaneLookup[2] _ALIGN(32);
Uint8 _SnesPPU_HFlipLookup[2][256] _ALIGN(32);
static Uint32 rng = 0x8913a72bu;
static Uint32 Next() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static void Check(bool ok, const char *why) { if (!ok) { std::fprintf(stderr, "FAIL %s\n", why); std::exit(1); } }
static void InitLookup()
{
    for (unsigned v=0; v<256; ++v) {
        unsigned flip=0;
        for (unsigned x=0; x<8; ++x) {
            ((Uint8*)_SnesPPU_PlaneLookup[0][v])[x]=(v>>(7-x))&1;
            ((Uint8*)_SnesPPU_PlaneLookup[1][v])[x]=(v>>x)&1;
            flip |= ((v>>x)&1)<<(7-x);
        }
        _SnesPPU_HFlipLookup[0][v]=v;
        _SnesPPU_HFlipLookup[1][v]=flip;
    }
}
static void TestOptDependencies()
{
    for (unsigned pass=0;pass<8192;++pass)
    {
        SnesPPUVramStampT stamps;
        SnesBGInfoT bg={}, opt={};
        bg.uScrAddr=(Next()&31)*1024u; opt.uScrAddr=(Next()&31)*1024u;
        bg.uScrSize=Next()&3; opt.uScrSize=Next()&3;
        bg.uChrAddr=(Next()&7)*4096u;
        bg.uScrollX=Next()&1023; bg.uScrollY=Next()&1023;
        opt.uScrollX=Next()&1023; opt.uScrollY=Next()&1023;
        opt.uChrSize=Next()&1;
        SnesRenderTileT tiles[33]={};
        for(auto &tile:tiles) tile.uTile=Next()&1023;
        SnesPPUOptLineEntry e={};
        const Bool active = (pass & 1) != 0;
        e.key=SnesPPUOptMakeKey(bg,opt,active); e.epoch=stamps.uEpoch;
        e.SetDependencies(bg,opt,tiles,active);
        Check(!e.SameKey(SnesPPUOptMakeKey(bg,opt,!active)), "Mode 2 OPT transition");
        SnesBGInfoT changedOpt=opt; changedOpt.uScrollX^=1;
        if(!active) {
            SnesBGInfoT shifted=bg; shifted.uScrollY+=13;
            Check(e.SameKey(SnesPPUOptMakeKey(shifted,opt,FALSE,499)),"Mode 2 world row reuse/wrap");
        }
        Check(bool(e.SameKey(SnesPPUOptMakeKey(bg,changedOpt,active)))==!active,"Mode 2 irrelevant offset scroll");
        unsigned word=Next()&32767, n=1+Next()%64;
        if(pass%3==0) word=(bg.uChrAddr+16u*tiles[pass%33].uTile)&32767;
        if(pass%3==1) word=(opt.uScrAddr+(Next()&1023))&32767;
        bool dirty=false;
        for(unsigned j=0;j<n;++j) {
            unsigned w=(word+j)&32767;
            auto mapContains=[&](const SnesBGInfoT &v) {
                unsigned count=v.uScrSize==3?4:v.uScrSize?2:1;
                for(unsigned k=0;k<count;++k)
                    if((w>>10)==(((v.uScrAddr>>10)+k)&31)) return true;
                return false;
            };
            dirty|=mapContains(bg)||(active&&mapContains(opt));
            for(auto &tile:tiles)
                dirty|=(w>>4)==(((bg.uChrAddr+16u*tile.uTile)>>4)&2047);
        }
        stamps.Invalidate(word,n);
        SnesPPUOptPageMemo memo={};
        Uint32 mask=0;
        Check(!memo.TryGet(stamps,e.epoch,mask),"page memo cold");
        Check(memo.TryGet(stamps,e.epoch,mask),"page memo warm");
        for(unsigned i=0;i<32;++i)
            Check(((mask>>i)&1)==(stamps.uPages[i]>e.epoch),"page memo exact mask");
        Check(bool(e.Matches(e.key,stamps,&memo))==!dirty,"OPT dependency validity");
        stamps.Invalidate(Next()&32767,1);
        Check(!memo.TryGet(stamps,1,mask),"page memo epoch transition");
        auto changed=e.key; changed.scroll^=1;
        Check(!e.Matches(changed,stamps),"OPT exact scroll key");
    }
    // A write to the adjacent 4bpp character must not evict a stable line.
    SnesPPUOptLineEntry adjacent={};
    SnesBGInfoT bg={}, opt={};
    bg.uScrAddr=0x4000; opt.uScrAddr=0x6000;
    SnesRenderTileT tiles[33]={};
    SnesPPUVramStampT stamps;
    adjacent.key=SnesPPUOptMakeKey(bg,opt,FALSE);
    adjacent.SetDependencies(bg,opt,tiles,FALSE);
    adjacent.epoch=stamps.uEpoch;
    stamps.Invalidate(16,16);
    Check(adjacent.Matches(adjacent.key,stamps),"adjacent CHR tile remains reusable");
    stamps.Invalidate(15,1);
    Check(!adjacent.Matches(adjacent.key,stamps),"actual CHR tile invalidated");
    SnesPPUOptLineEntry e={};
    SnesPPUOptLineKey key={};
    Check(!e.ShouldStore(key),"OPT first observation");
    Check(e.ShouldStore(key)&&e.ShouldStore(key)&&!e.ShouldStore(key),"OPT backoff begins");
    for(unsigned i=0;i<3;++i) Check(!e.ShouldStore(key),"OPT backoff duration");
    Check(e.ShouldStore(key),"OPT backoff recovery");
    Check(e.ShouldStore(key)&&!e.ShouldStore(key),"OPT second backoff begins");
    for(unsigned i=0;i<7;++i) Check(!e.ShouldStore(key),"OPT extended backoff duration");
    Check(e.ShouldStore(key)&&e.ShouldStore(key)&&!e.ShouldStore(key),"OPT third backoff begins");
    for(unsigned i=0;i<15;++i) Check(!e.ShouldStore(key),"OPT capped backoff duration");
    Check(e.ShouldStore(key),"OPT capped backoff recovers");
    puts("OPT dependency and backoff: 8192 exact randomized cases PASS");
}
static void TestMode2DependencyMemo()
{
    for (unsigned pass=0;pass<4096;++pass)
    {
        SnesPPUOptDependencyMemo memo={};
        SnesBGInfoT bg={}, offset={};
        bg.uScrAddr=(Next()&31)*1024; bg.uScrSize=Next()&3;
        bg.uChrAddr=(Next()&7)*4096;
        bg.uScrollX=Next()&504; bg.uScrollY=Next()&504;
        SnesRenderTileT tiles[33]={};
        for(auto &tile:tiles) tile.uTile=Next()&1023;
        for(unsigned fine=0;fine<10;++fine)
        {
            if(fine==8) tiles[0].uTile^=1; // new stamp, same map coordinates
            const Uint32 epoch=fine<8?1:2;
            const Bool opt=fine==9;
            SnesPPUOptLineEntry expected={}, got={};
            got.key=SnesPPUOptMakeKey(bg,offset,opt,fine&7);
            expected.SetDependencies(bg,offset,tiles,opt);
            memo.Set(got,bg,offset,tiles,opt,epoch);
            Check(got.mapPages==expected.mapPages && got.chrPages==expected.chrPages &&
                got.count==expected.count && !memcmp(got.blocks,expected.blocks,got.count*sizeof(Uint16)),
                "Mode 2 dependency row memo");
        }
    }
    puts("Mode 2 dependency row memo: 40960 exact cases PASS");
}

static void TestOffset8()
{
    static Uint16 screen[4][1024];
    SnesPPUScreenT *screens[4];
    for (unsigned i=0;i<4;++i) {
        screens[i]=(SnesPPUScreenT*)screen[i];
        for (auto &word:screen[i]) word=(Uint16)Next();
    }
    unsigned cases=0;
    for (unsigned mode: {2u,4u})
    for (unsigned pass=0;pass<16384;++pass)
    {
        Uint32 sx=Next(), sy=Next();
        Int32 line=(Int32)(Next()%625)-100;
        Uint32 mask=(pass&1)?0x2000:0x4000;
        unsigned count=1+Next()%33;
        Uint16 offsets[66];
        for (auto &v:offsets) v=(Uint16)Next();
        SnesRenderTileT actual[33]={}, expected[33]={};
        if (mode==2) _FetchBG8x8Offset(sx,sy,line,actual,count,screens,offsets,mask);
        else _FetchBG8x8Offset2(sx,sy,line,actual,count,screens,offsets,mask);
        for (unsigned col=0;col<count;++col)
        {
            Uint32 x=sx,y=sy;
            Uint16 h=offsets[2*col], v=offsets[2*col+1];
            if (mode==2) {
                if (h&mask) x=(sx&7)|(h&0x3f8);
                if (v&mask) y=v&0x3ff;
            } else if (h&mask) {
                if (h&0x8000) y=h&0x3ff;
                else x=(sx&7)|(h&0x3f8);
            }
            x+=col*8; y+=line;
            Uint32 tx=(x>>3)&63, ty=(y>>3)&63;
            Uint32 addr=(tx&31)|((ty&31)<<5)|((tx>>5)<<10)|((ty>>5)<<11);
            Uint16 word=screen[(addr>>10)&3][addr&1023];
            expected[col].uTile=word&1023;
            expected[col].uPal=(word>>10)&15;
            expected[col].uFlip=(word>>14)&3;
            expected[col].uOffsetY=y&7;
        }
        Check(!memcmp(actual,expected,sizeof(actual)), "8x8 OPT mapping");
        ++cases;
    }
    printf("8x8 OPT map: %u exact Mode 2/4 cases\n",cases);
}
static void TestCHR()
{
    static Uint16 vram[0x8000];
    for (unsigned i=0;i<0x8000;++i) vram[i]=(Next()%4==0)?0:(Uint16)Next();
    unsigned cases=0;
    for (unsigned depth=2; depth<=8; depth*=2)
    for (unsigned run=0; run<8192; ++run) {
        const unsigned base=(Next()&7)*0x1000u;
        const unsigned scroll=Next()&7;
        const unsigned palBase=Next()&3;
        const unsigned count=1+Next()%33;
        SnesRenderTileT tiles[33]={};
        Uint8 data[272] _ALIGN(16), masks[96] _ALIGN(8);
        Uint8 expected[272], expectedMask[96];
        std::memset(data,0xA5,sizeof(data)); std::memset(expected,0xA5,sizeof(expected));
        std::memset(masks,0xA5,sizeof(masks)); std::memset(expectedMask,0xA5,sizeof(expectedMask));
        if ((run&63)==0) {
#if SNPPU_BG_CHR_CACHE || SNPPU_OBJ_CACHE
            SnesPPUChrCacheInvalidateAll(&_SnesPPU_ChrCache);
#endif
            for (unsigned j=0;j<64;++j) vram[Next()&0x7fff]=(Uint16)Next();
        }
        for (unsigned i=0;i<count;++i) {
            if (i && Next()%3==0) { tiles[i]=tiles[i-1]; if (Next()&1) tiles[i].uPal=Next()&15; }
            else { tiles[i].uTile=Next()%1041; tiles[i].uPal=Next()&15; tiles[i].uFlip=Next()&3;
                tiles[i].uOffsetY=(scroll==0)?(Next()&7):0; }
            const SnesRenderTileT &t=tiles[i];
            const unsigned row=(base+t.uTile*depth*4+((scroll+t.uOffsetY)^((t.uFlip&2)?7:0)))&0x7fff;
            unsigned planes[8]={};
            for(unsigned j=0;j<depth/2;++j) { unsigned w=vram[(row+j*8)&0x7fff]; planes[j*2]=w&255; planes[j*2+1]=w>>8; }
            Uint8 pix[8], mask=0;
            const unsigned pal=depth==8?0:(t.uPal&7)*(1u<<depth)+(depth==2?palBase*32:0);
            for (unsigned x=0;x<8;++x) {
                unsigned color=0, bit=(t.uFlip&1)?x:7-x;
                for (unsigned p=0;p<depth;++p) color|=((planes[p]>>bit)&1)<<p;
                if(color) mask|=1u<<x;
                pix[x]=(Uint8)(pal|color);
            }
            expectedMask[i]=mask; expectedMask[48+i]=(t.uPal&8)?mask:0;
            if(mask || depth==8) std::memcpy(expected+i*8,pix,8);
        }
        if(depth==2) _FetchCHR2_64(vram,base,tiles,count,scroll,data,masks,_SnesPPU_Tile2PalLookup64[palBase]);
        else if(depth==4) _FetchCHR4_64(vram,base,tiles,count,scroll,data,masks);
        else _FetchCHR8_64(vram,base,tiles,count,scroll,data,masks);
        Check(!std::memcmp(data,expected,sizeof(data)),"CHR palette/pixels/guards");
        Check(!std::memcmp(masks,expectedMask,sizeof(masks)),"CHR opacity/priority/guards");
        ++cases;
    }
    std::printf("CHR: %u randomized scanlines PASS\n",cases);
}
static void TestMap()
{
    static Uint16 map[4][1024]; SnesPPUScreenT *screens[4];
    for(unsigned s=0;s<4;++s) { screens[s]=(SnesPPUScreenT*)map[s]; for(unsigned i=0;i<1024;++i) map[s][i]=(Uint16)Next(); }
    unsigned cases=0;
    for(unsigned start=0;start<4096;++start) for(unsigned count: {1u,2u,17u,32u,33u,34u}) {
        SnesRenderTileT out[35], expected[35];
        std::memset(out,0xA5,sizeof(out)); std::memset(expected,0xA5,sizeof(expected));
        unsigned addr=start;
        for(unsigned i=0;i<count;++i) {
            unsigned word=map[(addr>>10)&3][addr&1023];
            expected[i].uTile=word&1023; expected[i].uPal=(word>>10)&15;
            expected[i].uFlip=(word>>14)&3; expected[i].uOffsetY=0;
            ++addr; if(!(addr&31)) addr=(addr-32)^1024;
        }
        _FetchBG8x8(start,out,count,screens);
        Check(!std::memcmp(out,expected,sizeof(out)),"map decode / row wrap / guards"); ++cases;
    }
    std::printf("Tilemap: %u cases PASS\n",cases);
}
static void TestLargeMapAndOffset()
{
    static Uint16 map[4][1024]; SnesPPUScreenT *screens[4];
    for (unsigned s=0; s<4; ++s) {
        screens[s]=(SnesPPUScreenT*)map[s];
        for (auto &word:map[s]) word=(Uint16)Next();
    }
    unsigned largeCases=0, offsetCases=0;
    for (unsigned start=0; start<4096; ++start)
    for (unsigned count: {1u,2u,3u,17u,32u,33u,34u})
    {
        for (unsigned phase=0; phase<4; ++phase)
        {
            SnesRenderTileT out[35], expected[35];
            memset(out,0xa5,sizeof(out)); memset(expected,0xa5,sizeof(expected));
            for (unsigned i=0; i<count; ++i)
            {
                const unsigned half=(phase&1)+i;
                const unsigned column=(start&31)+(half>>1);
                const unsigned addr=(start&~31u) ^ ((column>>5)&1u)*1024u;
                const unsigned word=map[(addr>>10)&3][(addr&1023)|(column&31)];
                const unsigned flip=word>>14;
                const unsigned x=(half&1)^(flip&1), y=((phase>>1)^(flip>>1))&1;
                expected[i].uTile=(word&1023)+x+16*y;
                expected[i].uPal=(word>>10)&15;
                expected[i].uFlip=flip;
                expected[i].uOffsetY=0;
            }
            _FetchBG16x16(start,out,count,screens,phase);
            Check(!memcmp(out,expected,sizeof(out)),"16x16 map/half/guards"); ++largeCases;
        }
        for (unsigned stream=0; stream<2; ++stream)
        {
            Uint16 out[72], expected[72];
            memset(out,0xa5,sizeof(out)); memset(expected,0xa5,sizeof(expected));
            expected[stream]=0;
            unsigned total=0;
            for (unsigned i=1; i<count; ++i) {
                const unsigned column=(start&31)+i-1;
                const unsigned addr=(start&~31u) ^ ((column>>5)&1u)*1024u;
                const unsigned word=map[(addr>>10)&3][(addr&1023)|(column&31)];
                expected[stream+2*i]=(Uint16)word; total|=word;
            }
            Check(_FetchOffset(start,out+stream,count,screens)==total,"OPT combined flags");
            Check(!memcmp(out,expected,sizeof(out)),"OPT stream wrap / other stream / guards"); ++offsetCases;
        }
    }
    printf("16x16 map: %u cases; OPT stream: %u cases PASS\n",largeCases,offsetCases);
}
static void TestMasks()
{
    for(unsigned i=0;i<65536;++i) {
        SNMaskT a,b,c,expected,got;
        for(unsigned j=0;j<8;++j) { a.uMask32[j]=Next(); b.uMask32[j]=Next(); c.uMask32[j]=Next(); }
        SNMaskANDN(&expected,&a,&b); SNMaskOR(&expected,&expected,&c);
        SNMaskAndNotOr(&got,&a,&b,&c); Check(!std::memcmp(&got,&expected,32),"fused mask");
        got=a; SNMaskAndNotOr(&got,&got,&b,&c); Check(!std::memcmp(&got,&expected,32),"alias A");
        got=b; SNMaskAndNotOr(&got,&a,&got,&c); Check(!std::memcmp(&got,&expected,32),"alias B");
        got=c; SNMaskAndNotOr(&got,&a,&b,&got); Check(!std::memcmp(&got,&expected,32),"alias C");
        for(unsigned j=0;j<8;++j) expected.uMask32[j]=a.uMask32[j]&~(b.uMask32[j]|c.uMask32[j]);
        SNMaskAndNot2(&got,&a,&b,&c); Check(!std::memcmp(&got,&expected,32),"fused ANDNOT2");
        got=a; SNMaskAndNot2(&got,&got,&b,&c); Check(!std::memcmp(&got,&expected,32),"ANDNOT2 alias A");
        got=b; SNMaskAndNot2(&got,&a,&got,&c); Check(!std::memcmp(&got,&expected,32),"ANDNOT2 alias B");
        got=c; SNMaskAndNot2(&got,&a,&b,&got); Check(!std::memcmp(&got,&expected,32),"ANDNOT2 alias C");
    }
    for(unsigned i=0;i<4096;++i) {
        Uint8 src[33],dst[48],expected[48];
        for(unsigned j=0;j<33;++j) src[j]=Next();
        std::memset(dst,0xA5,sizeof(dst)); std::memset(expected,0xA5,sizeof(expected));
        std::memcpy(expected,src,33); std::memset(expected+33,0,7);
        SnesPPUBGLineCacheStoreMask(dst,src);
        Check(!std::memcmp(dst,expected,sizeof(dst)),"cache mask padding and guards");
    }
    std::puts("Masks: 65536 fused cases + 4096 stores PASS");
}
static void TestMosaicAndKey()
{
    unsigned cases=0;
    for(unsigned mosaic=0;mosaic<16;++mosaic)
    for(unsigned scroll=0;scroll<8;++scroll)
    for(unsigned pattern=0;pattern<4;++pattern)
    for(unsigned trial=0;trial<32;++trial) {
        Uint8 src[48] _ALIGN(16) = {}, pri[48] _ALIGN(16) = {};
        SNMaskT op, pr;
        for(unsigned j=0;j<33;++j) {
            src[j]=pattern?Next():0;
            pri[j]=pattern==2?src[j]:pattern==3?(src[j]&Next()):0;
        }
        _SnesPPURestoreCachedMasks(&op,&pr,src,pri,scroll,
            _SnesPPUClassifyBGLineMasks(src,pri),mosaic);
        for(unsigned x=0;x<256;++x) {
            unsigned bit=(x/(mosaic+1))*(mosaic+1)+scroll;
            Check(((op.uMask8[x/8]>>(x&7))&1)==((src[bit/8]>>(bit&7))&1),"mosaic opaque");
            Check(((pr.uMask8[x/8]>>(x&7))&1)==((pri[bit/8]>>(bit&7))&1),"mosaic priority");
        }
        ++cases;
    }
    SnesBGInfoT info={}; info.uBitDepth=4;
    SnesPPUBGLineCacheKeyT key;
    for(unsigned m=0;m<16;++m) {
        info.uMosaic=m;
        SnesPPUBGLineCacheSetKey(&key,99,0x10000,0,1,&info);
        Check(SnesPPUBGLineCacheKeyMatches(&key,99,0x10000,0,1,&info),"same dependency/key");
        Check(!SnesPPUBGLineCacheKeyMatches(&key,100,0x10000,0,1,&info),"changed dependency generation");
        Check(!SnesPPUBGLineCacheKeyMatches(&key,99,0x10001,0,1,&info),"changed tile");
        Check(bool(SnesPPUBGLineCacheKeyMatches(&key,99,0x20000,0,1,&info))==(m==0),"mosaic phase key");
    }
    std::printf("Mosaic masks: %u cases; cache key: 64 checks PASS\n",cases);
}
static void TestUniformCachedMasks()
{
    unsigned cases=0;
    for(unsigned mosaic=0;mosaic<16;++mosaic)
    for(unsigned scroll=0;scroll<8;++scroll)
    for(unsigned pattern=0;pattern<6;++pattern) {
        Uint8 opaque[40] _ALIGN(16)={}, priority[40] _ALIGN(16)={};
        if(pattern) std::memset(opaque,255,33);
        if(pattern==2 || pattern==4) std::memset(priority,255,33);
        if(pattern==3) for(unsigned i=0;i<33;++i) priority[i]=Next();
        if(pattern==4 || pattern==5) { opaque[32]=0x01; priority[32]&=0x01; }
        Uint8 cls=_SnesPPUClassifyBGLineMasks(opaque,priority);
        Check(bool(cls & SNPPU_BG_MASKCLASS_OPAQUE_ALL)==(pattern>=1 && pattern<=3),"full mask includes carrier byte");
        SNMaskT op,pr;
        _SnesPPURestoreCachedMasks(&op,&pr,opaque,priority,scroll,cls,mosaic);
        for(unsigned x=0;x<256;++x) {
            unsigned bit=(x/(mosaic+1))*(mosaic+1)+scroll;
            Check(((op.uMask8[x/8]>>(x&7))&1)==((opaque[bit/8]>>(bit&7))&1),"uniform opacity oracle");
            Check(((pr.uMask8[x/8]>>(x&7))&1)==((priority[bit/8]>>(bit&7))&1),"uniform priority oracle");
        }
        ++cases;
    }
    std::printf("Uniform cached masks: %u lines PASS\n",cases);
}
static void TestPaletteGroups()
{
    SnesPPUPaletteGroups groups;
    for (unsigned run=0;run<4096;++run) {
        bool dirty[256]={};
        groups.Clear();
        Check(groups.Bits()==0,"palette group reset");
        for (unsigned j=0;j<256;++j) {
            unsigned entry=(run==0)?j:(Next()&255);
            dirty[entry]=true;
            groups.Mark(entry);
            Uint64 expected=0;
            for (unsigned k=0;k<256;++k) if (dirty[k]) expected |= (Uint64)1 << (k/4);
            Check(groups.Bits()==expected,"palette group bitmap");
        }
        groups.All();
        Check(groups.Bits()==~(Uint64)0,"all palette groups dirty");
    }
    std::puts("Palette groups: 1048576 incremental marks PASS");
}
/* Production fetch-layer finishing and composition; independent pixel oracle.
   Layer code 0 lets OBJ0 through, 1 blocks OBJ0, 2 blocks OBJ0/1. */
static void TestMode7Compose()
{
    unsigned cases=0;
    for (unsigned run=0; run<4096; ++run)
    {
        SNMaskT bg1[SNPPU_BGPLANE_NUM]={}, bg2[SNPPU_BGPLANE_NUM]={};
        SNMaskT output[SNPPU_BGPLANE_NUM]={}, w1={}, w2={}, math={};
        Uint8 raw[256], pixels[256] _ALIGN(16);
        const bool ext=(run&1)!=0, en1=(run&2)!=0, en2=ext&&(run&4)!=0;
        const bool clip1=(run&8)!=0, clip2=(run&16)!=0;
        const bool math1=(run&32)!=0, math2=(run&64)!=0, backdrop=(run&128)!=0;
        const Uint8 mosaic=(Uint8)(Next()&255);
        for (unsigned x=0;x<256;++x) raw[x]=(x&7)==0?0:(x&7)==1?0x80:(Uint8)Next();
        for (unsigned i=0;i<32;++i) {w1.uMask8[i]=(Uint8)Next(); w2.uMask8[i]=(Uint8)Next();}
        memcpy(bg1,raw,256);
        _FinishMode7Layers((Uint8*)bg1,&bg1[SNPPU_BGPLANE_PRI],&bg1[SNPPU_BGPLANE_OPAQUE],en2?bg2:NULL,mosaic);
        if (backdrop) SNMaskSet(&math);
        Bool rendered=FALSE;
        if (en2) _RenderBG8(pixels,output,bg2,(const Uint8*)bg2,clip2?&w2:NULL,7,&math,math2,NULL,NULL,4,rendered,0,0);
        if (en1) _RenderBG8(pixels,output,bg1,(const Uint8*)bg1,clip1?&w1:NULL,8,&math,math1,NULL,NULL,ext?8:7,rendered,0,0);
        if (!rendered) memset(pixels,0,256);
        unsigned size=(mosaic>>4)+1;
        for (unsigned x=0;x<256;++x)
        {
            const unsigned bit=1u<<(x&7);
            unsigned v1=raw[(mosaic&1)?x-x%size:x];
            unsigned v2=raw[(mosaic&2)?x-x%size:x];
            bool a=en1&&v1&&(!clip1||!(w1.uMask8[x/8]&bit));
            bool b=en2&&(v2&127)&&(!clip2||!(w2.uMask8[x/8]&bit));
            bool hi=b&&(v2&128);
            unsigned expected=hi?(v2&127):a?v1:b?(v2&127):0;
            unsigned pri=hi?2:a?1:0;
            bool wantMath=hi?math2:a?math1:b?math2:backdrop;
            unsigned actualPri=!!(output[SNPPU_BGPLANE_LAYER0].uMask8[x/8]&bit) + 2*!!(output[SNPPU_BGPLANE_LAYER1].uMask8[x/8]&bit);
            Check(pixels[x]==expected,"Mode7 composited pixel");
            Check(actualPri==pri,"Mode7 OBJ priority code");
            Check(!!(math.uMask8[x/8]&bit)==wantMath,"Mode7 color math selection");
        }
        /* Exercise actual OBJ renderer on the composed BG masks, with a
           different window per screen. The mask represents each BG rank. */
        for (unsigned pr=0;pr<4;++pr)
        {
            SnesRenderObj8T obj={};
            obj.iPosX=(Int32)(Next()%263)-7; obj.uPri=pr; obj.uPal=4;
            for (unsigned i=0;i<8;++i) obj.uData[i]=0xF1;
            obj.uData[SNPPU_BGPLANE_OPAQUE]=0xFF;
            Uint8 actual[256] _ALIGN(16); memcpy(actual,pixels,256);
            const SNMaskT *window=(run&256)?&w1:NULL;
            SNMaskT drawn={};
            _SnesPPURenderOBJ8(actual,output,&obj,1,window,NULL,NULL,FALSE,&drawn);
            for (unsigned x=0;x<256;++x)
            {
                unsigned bit=1u<<(x&7);
                unsigned rank=!!(output[SNPPU_BGPLANE_LAYER0].uMask8[x/8]&bit)+2*!!(output[SNPPU_BGPLANE_LAYER1].uMask8[x/8]&bit);
                bool visible=(Int32)x>=obj.iPosX && (Int32)x<obj.iPosX+8 && pr>=rank && (!window||!(window->uMask8[x/8]&bit));
                Check(actual[x]==(visible?0xF1:pixels[x]),"Mode7 actual OBJ draw/window");
                Check(!!(drawn.uMask8[x/8]&bit)==visible,"Mode7 actual OBJ coverage");
            }
        }
        ++cases;
    }
    std::printf("Mode7 BG1/EXTBG composition: %u randomized lines PASS\n",cases);
}
static void TestRound12()
{
    // Exhaust every direct-color byte, all brightness levels and all three
    // source classifications; then test the integrated line expansion.
    Uint16 cgram[256], out[512]; Uint8 indices[256];
    Uint32 rank[8], drawn[8];
    for (unsigned i=0;i<256;++i) { cgram[i]=(Uint16)(Next()&32767); indices[i]=(Uint8)i; }
    for(unsigned intensity=0;intensity<16;++intensity)
    for(unsigned kind=0;kind<3;++kind) {
        for(unsigned k=0;k<8;++k) {rank[k]=kind?~0u:0; drawn[k]=kind==2?~0u:0;}
        SnesPPUMode7DirectLine(out,indices,rank,drawn,cgram,intensity);
        for(unsigned i=0;i<256;++i) {
            unsigned r=(i%8)*4,g=((i/8)%8)*4,b=(i/64)*8;
            Uint16 ref=(Uint16)(r+32*g+1024*b);
            Check(SnesPPUMode7Direct15(i)==ref,"direct RGB bits");
            if(kind!=1 || !i) ref=cgram[i];
            unsigned rr=(ref%32)*intensity/15,gg=((ref/32)%32)*intensity/15,bb=(ref/1024)*intensity/15;
            Uint16 expected=(Uint16)(0x8000+rr+32*gg+1024*bb);
            Check(out[2*i]==expected && out[2*i+1]==expected,"direct source + brightness");
        }
    }
    // Compare the actual shared iterator to the former 16-row loop.
    for(unsigned t=0;t<65536;++t) {
        Uint64 bits=((Uint64)Next()<<32)|Next();
        if(t<64) bits=(Uint64)1<<t;
        Uint32 actual[16]={};
        for(unsigned h=0;h<2;++h) {
            Uint32 half=(Uint32)(bits>>(32*h));
            while(half) {Uint32 row; Uint32 v=SnesPPUPopPaletteRow(half,row); Check(!actual[row+8*h],"palette no duplicate row"); actual[row+8*h]=v;}
        }
        for(unsigned r=0;r<16;++r) Check(actual[r]==((bits>>(4*r))&15),"sparse GIF row coverage");
    }
    // Full-mask fast path at every fine X, overlay/first layer, all pixel bytes.
    for(unsigned fine=0;fine<8;++fine) for(unsigned overlay=0;overlay<2;++overlay) for(unsigned borrowed=0;borrowed<2;++borrowed) {
        SNMaskT bg[SNPPU_BGPLANE_NUM]={}, screen[SNPPU_BGPLANE_NUM]={}, math={};
        Uint8 external[272] _ALIGN(16);
        Uint8 *src=borrowed?external:(Uint8*)bg; Uint8 dst[256] _ALIGN(16);
        for(unsigned i=0;i<264;++i) src[i]=(Uint8)Next();
        SNMaskSet(&bg[SNPPU_BGPLANE_OPAQUE]);
        memset(dst,0xCC,256); Bool rendered=overlay;
        _RenderBG8(dst,screen,bg,src,NULL,4,&math,1,NULL,NULL,0,rendered,fine,0);
        Check(!memcmp(dst,src+fine,256),"fully opaque BG copy");
        Check(rendered && math.uMask64[0]==~0ull && math.uMask64[3]==~0ull,"full BG math");
    }
    std::puts("Round12 direct colors: 12288; sparse rows: 65536; opaque BG: 32 PASS (resident/borrowed)");
}
int main() {
    TestOptDependencies();
    TestMode2DependencyMemo();
    TestOffset8(); InitLookup(); TestCHR(); TestMap(); TestLargeMapAndOffset(); TestMasks(); TestMosaicAndKey(); TestUniformCachedMasks(); TestPaletteGroups(); TestMode7Compose(); TestRound12(); }
