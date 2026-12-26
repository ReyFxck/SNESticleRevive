#include <assert.h>
#include <stdio.h>
#include "types.h"
#include "tamtypes.h"
#include "gslist.h"
#include "gpfifo.h"
#include "gskit_backend.h"
#include "ps2dma.h"

static Uint128 lists[512] __attribute__((aligned(64)));
static unsigned drains, syncs, kicks, full, range, invalid;
static Uint128 *rangeStart, *rangeEnd, *lastDma;
static int waited;

void GSK_DrainAndWait(void) { ++drains; waited=0; }
void DmaSyncGIF(void) { ++syncs; waited=1; }
void DmaExecGIFChain(Uint128 *p) {
    assert(waited); assert(p==lists || p==lists+256);
    lastDma=p; ++kicks;
}
void GSK_InvalidateTextureCache(void) { ++invalid; }
void FlushCache(int op) { assert(op==0); ++full; }
void SyncDCache(void *start, void *end) {
    rangeStart=start; rangeEnd=end;
    assert(rangeStart==lists || rangeStart==lists+256);
    assert(rangeEnd>rangeStart && rangeEnd<=rangeStart+256);
    ++range;
}

static void inline_regs(unsigned n)
{
    GSGifTagOpenAD();
    for (unsigned i=0; i<n; ++i) GSGifRegAD(0x40+i,i);
    GSGifTagCloseAD();
}
int main(void)
{
    GPFifoInit(lists,sizeof lists);
    GPFifoFlush(); // only a CNT tag
    assert(drains==1 && !kicks && !full && !range && !invalid);
    assert(GSListGetSize()==1);
    inline_regs(5); GPFifoPause();
    assert(kicks==1 && range==1 && !full && invalid==1 &&
           rangeStart==lastDma && rangeEnd-rangeStart==8);
    assert(lastDma==lists);
    assert(((DmaTagT*)lastDma)->qwc==6 && ((DmaTagT*)(lastDma+7))->id==DMA_TAG_END);
    // A PPU private builder must still be allowed between pause and resume.
    Uint128 privateList[12];
    GSListBegin(privateList,12,NULL); GSDmaCntOpen(); inline_regs(1);
    GSDmaCntClose(); GSDmaEnd(); GSListEnd();
    GPFifoResume(); inline_regs(3); GPFifoFlush();
    assert(kicks==2 && range==2 && !full && rangeEnd-rangeStart==8);
    assert(lastDma==lists+256);
    // Explicit REF, NEXT and opaque raw words retain the conservative path.
    GSDmaCntClose(); GSDmaRef(privateList,1); GSDmaCntOpen(); GPFifoFlush();
    assert(kicks==3 && range==2 && full==1);
    GSDmaCntClose(); GSDmaNext(privateList); GSDmaCntOpen(); GPFifoFlush();
    assert(kicks==4 && full==2);
    Uint64 *opaque=GPFifoOpen(1);
    opaque[0]=0; opaque[1]=0;
    GPFifoClose(opaque+2); GPFifoFlush();
    assert(kicks==5 && full==3 && invalid==5);
    GPFifoFlush(); assert(kicks==5 && full==3 && range==2);
    inline_regs(3); GPFifoFlush();
    assert(kicks==6 && range==3 && full==3);
    assert(drains==8 && syncs==6 && invalid==6);
    // PPU End now resumes with an empty list: the frontend queue owns
    // the draw-state restore. A subsequent flush must only drain gsKit.
    inline_regs(5); GPFifoPause();
    GSListBegin(privateList,12,NULL); GSDmaCntOpen(); inline_regs(1);
    GSDmaCntClose(); GSDmaEnd(); GSListEnd();
    GPFifoResume();
    const unsigned k=kicks, r=range, f=full, v=invalid, d=drains, s=syncs;
    GPFifoFlush();
    assert(kicks==k && range==r && full==f && invalid==v && drains==d+1 && syncs==s);
    puts("GIF FIFO cache policy: empty / inline range / REF / NEXT / raw / builder handoff PASS");
    return 0;
}
