// Differential coverage of the newly admitted live-cache GSU loops.
// No cartridge images are used. Compare with every new kernel disabled.
#define main unused_hotpath_main
#include "hotpath_diff.cpp"
#undef main

int main()
{
    guestStateOnly = true;
    static const Uint8 bodies[][12] = {
        {0x70,0x1e,0x53,0x28,0x64,0xdf,0x0a,0xf8,0x4c,0},
        {0x70,0x1e,0x53,0x28,0x54,0xb5,0x68,0xdf,0x0a,0xf6,0x4c,0},
        {0x41,0x3a,0xd1,0xd1,0xda,0x3c,0xda,0},
        {0x53,0x0c,0x03,0x01,0x4c,0xe1,0xe6,0x08,0xf7,0xd1,0},
        {0x4e,0x4c,0xb4,0x4e,0x3c,0x4c,0},
        {0x4c,0x4c,0x4c,0x3c,0x4c,0}
    };
    unsigned hits[6]={};
    unsigned cases=0;
    for (unsigned kind=0;kind<6;++kind)
    for (unsigned speed:{0u,1u})
    for (unsigned off:{0u,13u,31u,490u})
    for (unsigned budget:{1u,12u,39u,96u,191u,512u})
    for (unsigned trial=0;trial<16;++trial) {
        Uint8 rom[1024],ram[1024];
        for(auto &v:rom)v=(Uint8)next();
        for(auto &v:ram)v=(Uint8)next();
        alignas(SNGSU) Uint8 storage[sizeof(SNGSU)]={};
        SNGSU &g=*new(storage) SNGSU();
        g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));g.Reset();
        g.m_CBR=0x8000;g.m_CacheValid=~0u;
        const Uint16 base=(Uint16)(g.m_CBR+off);
        memset(g.m_Cache,0,sizeof(g.m_Cache));
        memcpy(g.m_Cache+off,bodies[kind],sizeof(bodies[kind]));
        for(auto &v:g.m_R)v=(Uint16)next();
        g.m_R[13]=base;
        g.m_R[12]=(Uint16)(2+trial*2);
        g.m_R[1]=(Uint16)(trial*7);g.m_R[2]=(Uint16)(trial+3);
        g.m_R[3]=0x100;g.m_R[4]=0x20;g.m_R[5]=0x100;
        g.m_R[6]=(Uint16)(2+trial);g.m_R[7]=0x0100;g.m_R[8]=0x1000;
        g.m_R[10]=0x1200;
        g.m_CLSR=speed;g.m_PipelineFetchClocks=2-speed;
        g.m_bGo=TRUE;g.m_SCMR=0x18|(trial&3);g.m_POR=(trial&4)?1:0;
        g.m_Color=(Uint8)(trial?next():0x65);
        g.m_ROMBR=0;g.m_RAMBR=0;g.BindProgramBank();
        g.m_Pipeline=kind==2?0xda:kind==3?0x53:0x4c;
        g.m_R[15]=(Uint16)(base+(kind==3?1:0));
        if(kind<2 && (trial&1)) {g.m_Pipeline=0x70;g.m_R[15]=(Uint16)(base+1);}
        if(kind==2 && (trial&1)) {g.m_Pipeline=0x41;g.m_R[15]=(Uint16)(base+1);}
        if(trial==5)g.m_CacheValid&=~(1u<<(off>>4));
        if(trial==6){g.m_bAlt1=TRUE;g.m_Sreg=1;}
        if(trial&8) {
            g.m_PixFlags[0]=(Uint8)next();g.m_PixFlags[1]=(Uint8)next();
            g.m_PixOffset[0]=(Uint16)((g.m_R[2]&255)*32+((g.m_R[1]&255)>>3));
            g.m_PixOffset[1]=next()&8191;
            for(auto &row:g.m_PixColor) for(auto &v:row)v=(Uint8)next();
            g.m_RamBufValid=TRUE;g.m_RamDelay=1+trial%5;
            g.m_RamPendingAddr=next()&1023;g.m_RamPendingData=(Uint8)next();
        }
        const Uint64 prior=hash;
        if (getenv("GSU_TRACE_CASES")) hash=14695981039346656037ULL;
        g.RunCycles(budget);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));
        const Uint64 firstHash=hash;
        g.RunCycles(63);state(g,ram,sizeof(ram));digest(rom,sizeof(rom));
#if SNDBG_LOG && !SNDBG_DEEP
#if SNGSU_ISLAND_KERNEL
        if(kind<2)hits[kind]+=g.IslandRuns();
#endif
#if SNGSU_LDW_KERNEL
        if(kind==2)hits[kind]+=g.LdwRuns();
#endif
#if SNGSU_FILL_EDGE_KERNEL
        if(kind==3)hits[kind]+=g.FillEdgeRuns();
#endif
#if SNGSU_DOOM_PLOT_KERNEL
        if(kind==4)hits[kind]+=g.DoomPlotRuns();
#endif
#if SNGSU_PLOT_SPAN_KERNEL
        if(kind==5)hits[kind]+=g.PlotSpanRuns();
#endif
#endif
        if (getenv("GSU_TRACE_CASES")) {
            printf("%u %u %u %u %u %016llx %016llx\n",kind,speed,off,budget,trial,
                   (unsigned long long)firstHash,(unsigned long long)hash);
            hash=prior;
        }
        ++cases;
    }
#if SNDBG_LOG && !SNDBG_DEEP && SNGSU_ISLAND_KERNEL && SNGSU_LDW_KERNEL && SNGSU_FILL_EDGE_KERNEL && SNGSU_DOOM_PLOT_KERNEL && SNGSU_PLOT_SPAN_KERNEL
    for(unsigned i=0;i<6;++i) {
        fprintf(stderr,"kernel family %u: %u admissions\n",i,hits[i]);
        if(!hits[i])return 1;
    }
#endif
    printf("new exact kernels: %u cases, %u snapshots, %016llx\n",cases,cases*2,(unsigned long long)hash);
}
