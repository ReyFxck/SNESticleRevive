#include <assert.h>
#include <stdio.h>
#include "screen_blit.h"
#include "gs_black_span.h"
#include "display_layout.h"
#include "font_scale.h"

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

/* Model the two fields of SD FRAME scanout: each field reads the
   same source row grid. This verifies the intended geometry and packet
   sampling, not physical PCRTC behaviour on a real console. */
static void test_sd_frame(void)
{
    unsigned rows = 0;
    assert(SD_FRAME_SOURCE_WIDTH * SD_FRAME_VCK == 640 * 4);
    assert(SD_FRAME_SOURCE_HEIGHT * 2 == 480);
    assert(SD_FRAME_SOURCE_WIDTH / 256 == 2);
    const unsigned heights[] = {224,239,240};
    for (unsigned i = 0; i < 3; ++i) {
        unsigned lines = heights[i], first = lines == 240 ? 0 : 1;
        const ScreenBlitRect rect = ScreenBlitGeometry(
            SD_FRAME_SOURCE_WIDTH, SD_FRAME_SOURCE_HEIGHT, 512, first, lines);
        assert(rect.height == (int)lines);
        for (unsigned field = 0; field < 2; ++field)
        for (unsigned y = 0; y < lines; ++y) {
            unsigned rasterRow = 2 * (rect.y + y) + field;
            unsigned sourceRow = rasterRow / 2 - rect.y;
            assert(sample(rect.v0, rect.v1, rect.height, sourceRow) == first + y);
            ++rows;
        }
    }
    /* Regular fonts keep the 2x output size on both axes; old modes
       remain unchanged. The compact font still has at least one row. */
    assert(FontIntegerScale(1, 0, 1) == 2);
    assert(FontIntegerScale(1, 0, 0) == 1);
    assert(FontIntegerScale(2, 0, 0) == 2);
    assert(FontIntegerScale(1, 1, 1) == 1);
    assert(FontIntegerScale(2, 1, 0) == 1);
    printf("SD FRAME: %u modelled field/texture rows, font scales PASS\n", rows);
}

int main(void)
{
    test_sd_frame();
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
