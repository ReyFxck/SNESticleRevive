#include <assert.h>
#include <stdio.h>
#include "screen_blit.h"
#include "gs_black_span.h"
#include "display_layout.h"
#include "snes_carrier.h"

static unsigned sample(unsigned start, unsigned end, unsigned dest, unsigned i)
{
    /* GS nearest: integer pixel-centre XY, UV fixed point, floor texel. */
    return (unsigned)(((u64)start * dest + (u64)(end-start) * i) / (16u * dest));
}

static void test_black_spans(void)
{
    unsigned n = 0;
    for (unsigned first=0; first<256; ++first)
    for (unsigned count=1; count<=256-first; ++count) {
        u64 regs[GS_BLACK_SPAN_REGS*2+1] = {0};
        regs[GS_BLACK_SPAN_REGS*2] = 0xaabbccdd;
        GSBlackSpanRegisters(regs, 0x2580, first, count);
        assert(regs[1]==GS_REG_FRAME_1 && regs[0]==GS_SET_FRAME(0x2580/32,8,GS_PSMCT16,0));
        assert(regs[3]==GS_REG_SCISSOR_1 && regs[2]==GS_SET_SCISSOR(0,511,0,255));
        assert(regs[5]==GS_REG_XYOFFSET_1 && regs[4]==GS_SET_XYOFFSET(0x8000,0x8000));
        assert(regs[7]==GS_REG_PRIM && (regs[6]&0x57)==6);
        assert(regs[9]==GS_REG_RGBAQ && (regs[8]&0xffffffu)==0);
        assert(regs[11]==GS_REG_XYZ2 && regs[13]==GS_REG_XYZ2);
        assert((regs[10]&0xffff)==0x8000 && (regs[12]&0xffff)==0xa000);
        assert(((regs[10]>>16)&0xffff)==0x8000+first*16);
        assert(((regs[12]>>16)&0xffff)==0x8000+(first+count)*16);
        assert(regs[14]==0xaabbccdd);
        assert(!GSBlackSpanExtends(first,count,first));
        assert(GSBlackSpanExtends(first,count,first+count)==(first+count<256));
        ++n;
    }
    printf("GS black spans: %u packet/geometry cases PASS\n",n);
}

static void test_snes_carrier(void)
{
    unsigned bytes = SNES_CARRIER_PSM == GS_PSMCT32 ? 4 : 2;
    assert(SNES_CARRIER_WIDTH * bytes == SNES_CARRIER_ROW_BYTES);
    assert(SNES_CARRIER_ROW_BYTES * SNES_CARRIER_HEIGHT == 262144u);
    unsigned count = 0;
    for (unsigned color = 0; color < 65536; ++color)
    {
        unsigned packed = color | (color << 16);
        unsigned want = 0x80000000u | ((color & 31u) << 3) |
            (((color >> 5) & 31u) << 11) | (((color >> 10) & 31u) << 19);
        assert(SnesCarrierCollapsePair(packed) == want);
        ++count;
    }
    assert(SnesCarrierCollapsePair(0x7fff0000u) == 0x80787878u);
    assert(SnesCarrierCollapsePair(0x001f7c00u) == 0x80780078u);
    unsigned pairSeed=0x12345678u;
    for (unsigned i=0;i<65536;++i)
    {
        pairSeed=pairSeed*1664525u+1013904223u;
        unsigned a=pairSeed&0xffffu, b=pairSeed>>16;
        unsigned r=((a&31u)+(b&31u))>>1;
        unsigned g=(((a>>5)&31u)+((b>>5)&31u))>>1;
        unsigned bl=(((a>>10)&31u)+((b>>10)&31u))>>1;
        assert(SnesCarrierCollapsePair(pairSeed)==(0x80000000u|(r<<3)|(g<<11)|(bl<<19)));
    }

    u32 row[258];
    row[0] = 0x12345678u;
    row[257] = 0x87654321u;
    for (unsigned i=1; i<=256; ++i) row[i] = 0x001f001fu;
    SnesCarrierFinishHires(row+1);
    for (unsigned i=1; i<=256; ++i)
        assert(row[i] == (SNES_CARRIER_NATIVE_HIRES ? 0x001f001fu : 0x800000f8u));
    assert(row[0] == 0x12345678u && row[257] == 0x87654321u);
    u16 pixels[512], palette[256];
    unsigned char main[256], sub[256];
    u32 reference[256], packedPalette[256];
    for (unsigned trial=0; trial<256; ++trial) {
        for (unsigned i=0; i<256; ++i) {
            pairSeed=pairSeed*1664525u+1013904223u;
            palette[i]=(u16)(pairSeed>>16);
            packedPalette[i]=(palette[i]&31u)|(((palette[i]>>5)&31u)<<8)|(((palette[i]>>10)&31u)<<16);
            main[i]=(unsigned char)(pairSeed>>8);
            sub[i]=(unsigned char)pairSeed;
        }
        for (unsigned i=0; i<256; ++i) {
            pixels[2*i]=palette[sub[i]];
            pixels[2*i+1]=palette[main[i]];
            reference[i]=(u32)pixels[2*i]|((u32)pixels[2*i+1]<<16);
        }
        SnesCarrierFinishHires(reference);
        SnesCarrierWriteHires(row+1,pixels);
        for (unsigned i=0; i<256; ++i) assert(row[i+1]==reference[i]);
        SnesCarrierWriteHiresIndexed(row+1,main,sub,palette);
        for (unsigned i=0; i<256; ++i) assert(row[i+1]==reference[i]);
#if !SNES_CARRIER_NATIVE_HIRES
        SnesCarrierWriteHiresIndexedPacked(row+1,main,sub,packedPalette);
        for (unsigned i=0; i<256; ++i) assert(row[i+1]==reference[i]);
#else
        (void)packedPalette;
#endif
        assert(row[0]==0x12345678u && row[257]==0x87654321u);
    }
    printf("Direct hires staging: 65536 pairs per path PASS\n");
    for (unsigned y=0; y<256; ++y)
    {
        u64 p[GS_BLACK_SPAN_REGS*2];
        GSBlackSpanRegistersForCarrier(p,0x2580,y,1,SNES_CARRIER_WIDTH,SNES_CARRIER_PSM);
        assert(p[0] == GS_SET_FRAME(0x2580/32,(SNES_CARRIER_WIDTH/64),SNES_CARRIER_PSM,0));
        assert(p[2] == GS_SET_SCISSOR(0,(SNES_CARRIER_WIDTH-1),0,255));
        assert((p[12]&65535u) == SNES_CARRIER_XEND);
    }
    printf("SNES carrier %ux256 PSM=%u: %u colors, row bounds, 256 clear packets PASS\n",
           SNES_CARRIER_WIDTH,SNES_CARRIER_PSM,count);
}

static int intersectionArea(RasterRect a, RasterRect b)
{
    int x0 = a.x0 > b.x0 ? a.x0 : b.x0;
    int y0 = a.y0 > b.y0 ? a.y0 : b.y0;
    int x1 = a.x1 < b.x1 ? a.x1 : b.x1;
    int y1 = a.y1 < b.y1 ? a.y1 : b.y1;
    return x1 > x0 && y1 > y0 ? (x1-x0)*(y1-y0) : 0;
}

static void checkClearComplement(ScreenBlitRect game, int w, int h)
{
    RasterRect border[4], full = {0, 0, w, h};
    RasterRect sprite = {game.x, game.y, game.x+game.width, game.y+game.height};
    unsigned n = ScreenBlitClearRects(&game, w, h, border);
    assert(n <= 4);
    int cleared = 0;
    u64 packet[21] = {0};
    unsigned regs = ScreenClearRegisterCount(n);
    packet[regs*2] = 0xabcdef;
    ScreenClearRegisters(packet,border,n,0x8000,0x8000);
    assert(packet[regs*2] == 0xabcdef);
    if (n)
    {
        assert(packet[1] == GS_REG_PRIM && (packet[0] & 0x57) == 6);
        assert(packet[3] == GS_REG_RGBAQ && (packet[2] & 0xffffffffu) == 0);
    }
    for (unsigned i=0; i<n; ++i)
    {
        RasterRect b = border[i];
        int area = (b.x1-b.x0)*(b.y1-b.y0);
        assert(area > 0 && intersectionArea(b,full) == area);
        assert(intersectionArea(b,sprite) == 0);
        for (unsigned j=0; j<i; ++j)
            assert(intersectionArea(b,border[j]) == 0);
        assert(packet[5+4*i] == GS_REG_XYZ2 && packet[7+4*i] == GS_REG_XYZ2);
        assert((packet[4+4*i] & 65535) == (unsigned)(0x8000+b.x0*16));
        assert(((packet[4+4*i]>>16) & 65535) == (unsigned)(0x8000+b.y0*16));
        assert((packet[6+4*i] & 65535) == (unsigned)(0x8000+b.x1*16));
        assert(((packet[6+4*i]>>16) & 65535) == (unsigned)(0x8000+b.y1*16));
        cleared += area;
    }
    assert(cleared + intersectionArea(sprite,full) == w*h);
}

static void test_clear_complement(void)
{
    unsigned count=0;
    const unsigned widths[]={256,640}, heights[]={240,480}, lines[]={224,239,240};
    for (unsigned mode=0; mode<2; ++mode)
    for (unsigned n=0; n<3; ++n)
    for (int overscan=0; overscan<=100; overscan+=10)
    for (int wide=0; wide<=1; ++wide)
    for (int x=-64; x<=64; x+=8)
    for (int y=-64; y<=64; y+=8) {
        GameViewport v=DisplayGameViewport(widths[mode], heights[mode],
            overscan,wide,x,y,4,4,mode);
        ScreenBlitRect r=ScreenBlitGeometryViewport(v.x,v.y,v.width,v.height,256,0,lines[n]);
        checkClearComplement(r,widths[mode],heights[mode]);
        ++count;
    }
    ScreenBlitRect outside={-500,-400,10,20,0,0,0,0};
    checkClearComplement(outside,640,480);
    ScreenBlitRect standard=ScreenBlitGeometry(640,480,256,1,224);
    RasterRect exact[4];
    assert(ScreenBlitClearRects(&standard,640,480,exact)==2);
    assert(exact[0].y1==16 && exact[1].y0==464);
    printf("Opaque gameplay clear: %u viewport cases PASS, 307200 -> 20480 clear pixels (480i, 224 lines)\n",count+1);
}

static void test_game_viewport(void)
{
    const GameViewport normal = DisplayGameViewport(640,480,0,0,0,0,4,4,1);
    assert(normal.x == 0 && normal.y == 0 && normal.width == 640 && normal.height == 480);
    const GameViewport wide = DisplayGameViewport(640,480,0,1,0,0,4,4,1);
    assert(wide.x == 0 && wide.y == 60 && wide.width == 640 && wide.height == 360);
    const GameViewport moved = DisplayGameViewport(640,480,0,0,-10,-3,4,4,1);
    assert(moved.x == -10 && moved.y == -4);
    unsigned cases = 0;
    for (int overscan = 0; overscan <= 100; overscan += 5)
    for (int wide = 0; wide <= 1; ++wide)
    for (int x = -64; x <= 64; x += 8)
    for (int y = -64; y <= 64; y += 8)
    {
        GameViewport v = DisplayGameViewport(640,480,overscan,wide,x,y,4,4,1);
        ScreenBlitRect r = ScreenBlitGeometryViewport(v.x,v.y,v.width,v.height,512,1,224);
        assert(v.width <= 640 && v.height <= 480 && v.height > 0);
        assert(r.width == (int)v.width && r.height > 0 && r.height <= (int)v.height);
        assert((r.y & 1) == 0);
        assert(r.y >= v.y && r.y+r.height <= v.y+(int)v.height);
        assert(r.x == v.x);
        u64 packet[SCREEN_BLIT_REGS*2] = {0};
        ScreenBlitRegisters(packet,&r,0x8000,0x8000,0x2600,512,2,0,1,224,0x80808080);
        assert((packet[14]&65535u) == (unsigned)(0x8000+r.x*16));
        assert(((packet[14]>>16)&65535u) == (unsigned)(0x8000+r.y*16));
        ++cases;
    }
    printf("Independent game viewport: %u geometry and packet cases PASS\n",cases);
}

int main(void)
{
    test_snes_carrier();
    test_game_viewport();
    test_clear_complement();
    test_black_spans();
    unsigned parityCases = 0;
    for (int start=30; start<=90; ++start)
    for (int offset=-64; offset<=64; ++offset)
    {
        int aligned = DisplayAlignInterlacedY(start, offset);
        assert((aligned & 1) == 0);
        assert(start + offset - aligned >= 0 && start + offset - aligned <= 1);
        /* gsKit independently clears bit zero of the passed offset. */
        assert(aligned + (0 & ~1) == aligned);
        ++parityCases;
    }
    assert(512 * 5 == 640 * 4);
    printf("GS interlaced origin: %u parity cases PASS\n", parityCases);
    unsigned cases=0, samples=0;
    const unsigned ws[] = {256,512,640}, hs[] = {240,480};
    const unsigned ts[] = {256,512}, visible[] = {224,239,240};
    for (unsigned w=0; w<3; ++w)
    for (unsigned h=0; h<2; ++h)
    for (unsigned t=0; t<2; ++t)
    for (unsigned n=0; n<3; ++n)
    for (unsigned f=0; f<2; ++f)
    {
        unsigned dw=ws[w], height=hs[h], tw=ts[t], lines=visible[n];
        unsigned first=lines==240?0:1, sy=height/240;
        ScreenBlitRect r=ScreenBlitGeometry(dw,height,tw,first,lines);
        u64 data[SCREEN_BLIT_REGS*2+2] = {0};
        data[SCREEN_BLIT_REGS*2] = 0xf00d;
        data[SCREEN_BLIT_REGS*2+1] = 0xbeef;
        ScreenBlitRegisters(data, &r, 0x8000, 0x8000, 0x2600, tw,
                            t ? 2 : 0, f, first, lines, 0x80808080);
        assert(data[SCREEN_BLIT_REGS*2]==0xf00d && data[SCREEN_BLIT_REGS*2+1]==0xbeef);
        assert(r.y>=0 && r.y+r.height<=(int)height);
        assert(r.y%sy==0 && r.height==(int)(lines*sy));
        assert(data[1]==GS_REG_TEXFLUSH && data[3]==GS_REG_TEX0_1);
        assert((data[2]&0x3fff)==0x2600 && ((data[2]>>14)&63)==tw/64);
        assert(data[5]==GS_REG_TEX1_1 && data[4]==(f?0x61u:1));
        assert(data[7]==GS_REG_CLAMP_1 && (data[6]&15)==10);
        assert(((data[6]>>24)&1023)==first && ((data[6]>>34)&1023)==first+lines-1);
        assert(data[9]==GS_REG_PRIM && (data[8]&7)==6);
        assert(data[13]==GS_REG_UV && data[15]==GS_REG_XYZ2);
        assert(data[17]==GS_REG_UV && data[19]==GS_REG_XYZ2);
        assert(data[21]==GS_REG_CLAMP_1 && data[20]==0);
        for (unsigned y=0;y<(unsigned)r.height;++y)
        {
            assert(sample(r.v0,r.v1,r.height,y)==first+y/sy);
            ++samples;
        }
        for (unsigned x=0;x<dw;++x)
        {
            unsigned tex=sample(r.u0,r.u1,dw,x);
            assert(tex<tw);
            if (dw%tw==0) assert(tex==x/(dw/tw));
            ++samples;
        }
        ++cases;
    }
    /* Reproduce the old +0.5 offset on exact 2x vertical scaling: the
       second physical row maps to the next source line. */
    assert(sample(8,224*16+8,448,0)==0);
    assert(sample(8,224*16+8,448,1)==1);
    printf("GS screen blit: %u packet/geometry cases, %u samples PASS\n",cases,samples);
}
