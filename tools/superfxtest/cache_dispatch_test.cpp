// Exact proof/dispatch regressions. All memory is synthetic.
#include "types.h"
#include "sndbglog.h"
#define private public
#include "sngsu.h"
#undef private
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

extern "C" void DLog(const char *, ...) {}
#if SNDBG_DEEP
Uint32 g_DbgCapturePendingReasons = 0;
#endif
static void require(bool pass, const char *why, unsigned context)
{
    if (!pass) { fprintf(stderr,"%s (case %u)\n",why,context); exit(1); }
}
static void equal(SNGSU &a, SNGSU &b, const Uint8 *ramA, const Uint8 *ramB,
                  unsigned bytes, unsigned context)
{
    Uint8 x[SNGSU::StateBytes], y[SNGSU::StateBytes];
    a.SaveState(x); b.SaveState(y);
    require(!memcmp(x,y,sizeof(x)), "guest state mismatch", context);
    require(!memcmp(ramA,ramB,bytes), "RAM mismatch",context);
#if SNDBG_LOG
    require(a.m_Runaway == b.m_Runaway,"retirement mismatch",context);
#endif
}

static void init(SNGSU &g, Uint8 *rom, Uint8 *ram, unsigned clock)
{
    g.SetMemory(rom,1024,ram,1024);
    g.Reset();
    g.m_CBR=0x8000;
    g.m_CacheValid=~0u;
    memset(g.m_Cache,1,512);
    g.m_CLSR=2-clock;
    g.m_PipelineFetchClocks=clock;
    g.m_bGo=TRUE;
    g.m_R[12]=100;
}

// Warm the decoder, write a suffix byte via the actual cache MMIO path,
// then execute the same live loop again. Cover every byte alignment
// and legal width; a stale key could keep the old INC/DEC register.
static void cacheTrace()
{
    unsigned cases=0;
    for (unsigned clock : {1u,2u})
    for (unsigned off : {0u,1u,2u,3u,4u,5u,6u,7u,504u})
    for (unsigned width=4;width<=8;++width)
    {
        Uint8 rom[1024]={}, ramA[1024]={},ramB[1024]={};
        SNGSU a,b;
        init(a,rom,ramA,clock);init(b,rom,ramB,clock);
        for (auto *g : {&a,&b})
        {
            g->m_R[13]=0x8000+off;
            g->m_R[15]=g->m_R[13]+1;
            g->m_Pipeline=0xd1;
            g->m_Cache[off]=0xd1;
            g->m_Cache[off+width-2]=0x3c;
            g->m_Cache[off+width-1]=0xd2;
        }
        const Int32 budget=3*width*clock;
        require(a.RunCachedWideLoop(budget)==0,"first loop not admitted",cases);
        b.Run(3*width); equal(a,b,ramA,ramB,sizeof(ramA),cases);
        // Change only the final (delay-slot) byte. If it is beyond the
        // first aligned 8-byte word, the old key failed to distinguish it.
        a.WriteReg(0x3100+off+width-1,0xe3);
        b.WriteReg(0x3100+off+width-1,0xe3);
        require(a.RunCachedWideLoop(budget)==0,"second loop not admitted",cases);
        b.Run(3*width); equal(a,b,ramA,ramB,sizeof(ramA),cases);
        ++cases;
    }
    printf("live trace suffix: %u cases, %u matching states\n",cases,2*cases);
}

static void movePairs()
{
    unsigned cases=0,hits=0;
    for (unsigned clock : {1u,2u})
    for (unsigned off : {0u,15u,510u,511u})
    for (unsigned pre=0;pre<8;++pre)
    for (unsigned n=0;n<16;++n)
    for (unsigned m=0;m<16;++m)
    for (unsigned kind : {0x10u,0xb0u})
    {
        Uint8 rom[1024],ramA[1024]={},ramB[1024]={};
        memset(rom,1,sizeof(rom));
        SNGSU a,b;
        init(a,rom,ramA,clock);init(b,rom,ramB,clock);
        for (auto *g : {&a,&b})
        {
            for(unsigned r=0;r<14;++r) g->m_R[r]=(Uint16)(r*0x3217+n*0x1187+m);
            g->m_R[12]=100; g->m_R[13]=0x8000+0x120;
            g->m_R[14]=0x100;g->m_R[15]=0x8000+off;
            g->m_Pipeline=0x20+n;
            g->m_Cache[off]=kind+m;
            g->m_bAlt1=pre&1;g->m_bAlt2=(pre>>1)&1;g->m_bB=(pre>>2)&1;
            g->m_Sreg=9;g->m_Dreg=8;
            g->m_bCY=TRUE;g->m_bOV=TRUE;
            g->m_RomDelay=(n+m)%7; g->m_bRomRead=g->m_RomDelay!=0;
            g->m_RomPendingBank=0;g->m_RomPendingAddr=m;
            g->m_RamDelay=(n+pre)%7;g->m_RamBufValid=g->m_RamDelay!=0;
            g->m_RamPendingAddr=off;g->m_RamPendingData=n^m;
        }
        a.RunCycles(2*clock); b.Run(2);
        equal(a,b,ramA,ramB,sizeof(ramA),cases);
#if SNDBG_LOG
        hits+=a.m_FusedInstructions;
#endif
        ++cases;
    }
#if SNDBG_LOG && SNGSU_MOVE_PAIR && !SNDBG_DEEP
    require(hits>1000,"MOVE pair never admitted",hits);
#endif
    printf("MOVE/MOVES pair: %u cases, %u fast admissions\n",cases,hits);
}

// Persisted fetch proofs must remain correct across CPU-side cache writes,
// clock select, bank rebinding and state load. Reference Run(1) creates an
// independent exact boundary for every tested instruction.
static void fetchMutation()
{
    unsigned cases=0;
    for (unsigned bank : {0u,0x40u,0x70u})
    for (unsigned start : {0u,15u,63u,255u,511u,512u,1023u,65535u})
    for (unsigned clock : {1u,2u})
    {
        Uint8 romA[1024],romB[1024],ramA[1024],ramB[1024];
        memset(romA,1,sizeof(romA));memset(romB,1,sizeof(romB));
        memset(ramA,1,sizeof(ramA));memset(ramB,1,sizeof(ramB));
        SNGSU a,b;
        init(a,romA,ramA,clock);init(b,romB,ramB,clock);
        for (auto *g : {&a,&b}) {
            g->m_CBR=0xfff0; // wrap into the low PC half
            g->m_PBR=bank; g->BindProgramBank();
            g->m_R[15]=(Uint16)(g->m_CBR+start);
            g->m_Pipeline=1;
        }
        for (unsigned step=0;step<20;++step)
        {
            // Execute one full instruction per slice. The persistent
            // proof must survive this boundary without stale latency.
            const Int32 cost=b.m_PipelineFetchClocks;
            b.m_FetchProofLine=0x10000u; // independent, uncached host proof
            a.RunCycles(cost); b.Run(1);
            equal(a,b,ramA,ramB,sizeof(ramA),cases);
            if (step==1) {
                a.WriteReg(0x3039,clock-1);b.WriteReg(0x3039,clock-1);
            }
            if (step==3) {
                const Uint16 pc=a.m_R[15];
                const Uint16 off=(Uint16)(pc-a.m_CBR);
                if(off<512) {
                    // Offset of port such that (port + (CBR&511))&511 = off.
                    const Uint16 port=0x3100+((off-(a.m_CBR&511))&511);
                    a.WriteReg(port,0xd1);b.WriteReg(port,0xd1);
                } else {
                    // A PBR=RAM proof points to live RAM, not an old copy.
                    ramA[pc&1023]=ramB[pc&1023]=0xd1;
                    romA[pc&1023]=romB[pc&1023]=0xd1;
                }
            }
            if (step==7) {
                a.WriteReg(0x3034,bank==0x70?0:0x70);
                b.WriteReg(0x3034,bank==0x70?0:0x70);
            }
            if (step==11) {
                Uint8 state[SNGSU::StateBytes];
                a.SaveState(state);require(a.RestoreState(state),"restore rejected",cases);
                b.SaveState(state);require(b.RestoreState(state),"reference restore rejected",cases);
            }
            ++cases;
        }
    }
    printf("fetch proof mutation: %u matching slice checkpoints\n",cases);
}

// Prove the horizon against a chip whose next instruction after each
// synthetic loop is STOP, with IRQ unmasked. Every possible entry
// rotation, pending event and dirty prefix is exercised.
static void stopFreeProof()
{
    unsigned cases=0,hits=0;
    static const Uint8 code[][4] = {
        {0x31,0xd1,0x3c,0xd1}, {0x3c,0x4c,0,0},
        {0x3c,0x31,0,0}, {0x3c,0xd3,0,0}, {0x3c,1,0,0}
    };
    for(unsigned kind=0;kind<5;++kind)
    for(unsigned clock:{1u,2u})
    for(unsigned off:{0u,14u,507u})
    for(unsigned r12:{1u,3u,4u,17u,63u})
    for(unsigned prefix=0;prefix<8;++prefix)
    for(unsigned rotation=0;rotation<(kind==0?4u:2u);++rotation)
    {
        Uint8 rom[1024]={},ram[1024]={};
        SNGSU g;init(g,rom,ram,clock);
        const unsigned width=kind==0?4:2;
        const unsigned slot=width-1;
        memset(g.m_Cache,0,sizeof(g.m_Cache));
        memcpy(g.m_Cache+off,code[kind],width);
        g.m_R[12]=r12;g.m_R[13]=0x8000+off;
        g.m_R[15]=g.m_R[13]+(rotation==slot?0:rotation+1);
        g.m_Pipeline=code[kind][rotation];
        g.m_bAlt1=prefix&1;g.m_bAlt2=(prefix>>1)&1;g.m_bB=(prefix>>2)&1;
        g.m_Sreg=15;g.m_Dreg=15; // catches a wrongly admitted RPIX
        g.m_SCMR=0x18;g.m_POR=1;
        g.m_RomDelay=(off+prefix)%7;g.m_bRomRead=g.m_RomDelay!=0;
        g.m_RamDelay=(r12+prefix)%7;g.m_RamBufValid=g.m_RamDelay!=0;
        g.m_RamPendingAddr=0;g.m_RamPendingData=0x33;
        const Int32 bound=g.StopFreeClocks();
        if (bound) {
            ++hits;
            g.RunCycles(bound);
            require(g.m_bGo && !g.m_bIrq,"STOP inside proven horizon",cases);
        }
        if(kind==1 && rotation==slot && (prefix&1))
            require(!bound,"RPIX admitted as PLOT",cases);
        ++cases;
    }
    require(hits>500,"insufficient horizon admissions",hits);
    printf("STOP-free horizon: %u cases, %u proven intervals\n",cases,hits);
}

// Every valid pair of bus delays must be detected independently of the
// neighbouring latch-valid bytes, including after snapshot restoration.
static void packedBusEvents()
{
    unsigned cases=0;
    for (unsigned romDelay=0;romDelay<=6;++romDelay)
    for (unsigned ramDelay=0;ramDelay<=6;++ramDelay)
    for (unsigned valid=0;valid<4;++valid)
    {
        Uint8 rom[1024]={},ram[1024]={};
        SNGSU g; init(g,rom,ram,2);
        g.m_RomDelay=romDelay;g.m_RamDelay=ramDelay;
        g.m_RomBufValid=valid&1;g.m_RamBufValid=(valid>>1)&1;
        g.m_bRomRead=romDelay!=0;
        g.m_RomPendingAddr=0x1234;g.m_RamPendingAddr=0x4567;
        g.m_RamPendingData=0x5a;
        const bool events=romDelay||ramDelay;
        require(g.HasBusEvents()==events,"packed event predicate mismatch",cases);
        Uint8 snapshot[SNGSU::StateBytes], restored[SNGSU::StateBytes];
        g.SaveState(snapshot);
        require(g.RestoreState(snapshot),"packed event restore rejected",cases);
        require(g.HasBusEvents()==events,"restored event predicate mismatch",cases);
        g.SaveState(restored);
        require(!memcmp(snapshot,restored,sizeof(snapshot)),"packed event snapshot changed",cases);
        ++cases;
    }
    printf("packed bus events: %u matching snapshot cases\n",cases);
}

int main()
{
    cacheTrace(); movePairs(); fetchMutation(); stopFreeProof(); packedBusEvents();
    return 0;
}
