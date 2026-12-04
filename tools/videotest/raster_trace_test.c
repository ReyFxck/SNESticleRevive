#include <assert.h>
#include <stdio.h>
#include "raster_trace.h"
#include "raster_rect.h"

int main(void)
{
    RasterTrace t;
    RasterTraceReset(&t);
    RasterTraceMark(&t,1,16,1);
    RasterTraceMark(&t,17,1,0);
    RasterTraceMark(&t,18,1,2);
    RasterTraceMark(&t,19,206,3);
    RasterCoverage c=RasterTraceCoverage(&t,1,224);
    assert(c.missing==0 && c.duplicate==0 && t.invalid==0);
    assert(t.rows[0]==1 && t.rows[1]==16 && t.rows[2]==1 && t.rows[3]==206);
    RasterTraceMark(&t,5,1,0);
    RasterTraceMark(&t,-1,1,0);
    RasterTraceMark(&t,250,7,1);
    RasterTraceMark(&t,1,0,0);
    RasterTraceMark(&t,1,1,4);
    c=RasterTraceCoverage(&t,1,239);
    assert(c.missing==15 && c.firstMissing==225 && c.duplicate==1 && c.firstDuplicate==5 && t.invalid==4);
    RasterTraceReset(&t);
    c=RasterTraceCoverage(&t,1,239);
    assert(c.missing==239 && c.firstMissing==1 && !c.duplicate);
    unsigned cases=0;
    /* Exhaustively enumerate clipped/empty/reversed blits on a tiny raster;
       every physical pixel must be painted exactly once by opaque blit
       OR one of the clear rectangles. */
    for(int x0=-3;x0<=10;++x0)
    for(int x1=-3;x1<=10;++x1)
    for(int y0=-3;y0<=8;++y0)
    for(int y1=-3;y1<=8;++y1)
    {
        RasterRect r={x0,y0,x1,y1}, out[4];
        unsigned n=RasterBorders(out,8,6,r);
        assert(n<=4);
        for(int y=0;y<6;++y)
        for(int x=0;x<8;++x)
        {
            unsigned hits=x>=x0 && x<x1 && y>=y0 && y<y1;
            for(unsigned i=0;i<n;++i)
                hits += x>=out[i].x0 && x<out[i].x1 && y>=out[i].y0 && y<out[i].y1;
            assert(hits==1);
        }
        ++cases;
    }
    RasterRect r={0,16,640,464}, out[4];
    unsigned n=RasterBorders(out,640,480,r), area=0;
    for(unsigned i=0;i<n;++i) area+=(out[i].x1-out[i].x0)*(out[i].y1-out[i].y0);
    assert(area==20480);
    printf("Raster submit accounting and %u border partitions PASS; clear 307200 -> %u pixels\n",cases,area);
}
