// Synthetic texture-loop benchmark. Build against either revision of
// sngsu.cpp/h. Compares timings only when all state/RAM hashes match.
#include "types.h"
#include "sndbglog.h"
#define private public
#include "sngsu.h"
#undef private
#include <chrono>
#include <cstdio>
#include <cstring>
#include <initializer_list>

extern "C" void DLog(const char *, ...) {}

int main()
{
    static Uint8 rom[32768], ram[32768];
    for (unsigned i=0;i<sizeof(rom);++i) rom[i]=(i*17+i/31)&255;
    for (unsigned clock:{1u,2u})
    for (unsigned por:{0u,2u,1u})
    {
        memset(ram,0,sizeof(ram));
        SNGSU g;
        g.SetMemory(rom,sizeof(rom),ram,sizeof(ram));
        g.Reset();
        g.m_CBR=0x8000; g.m_CacheValid=~0u;
        g.m_CLSR=2-clock; g.m_SCMR=0x19; g.m_POR=por;
        g.m_bGo=TRUE; g.m_R[12]=65535;
        g.m_R[13]=g.m_R[15]=0x8000;
        g.m_R[3]=0x2000; g.m_R[5]=0x0011;
        g.m_R[7]=0x0101; g.m_R[1]=0x00ff;
        g.m_Pipeline=0x4c; g.m_PipelineFetchClocks=clock;
        const Uint8 code[]={0x70,0x71,0x1e,0x53,0x24,0x55,
                           0x26,0x57,0xdf,0x3c,0x4c};
        memcpy(g.m_Cache,code,sizeof(code));
        const auto start=std::chrono::steady_clock::now();
        for (unsigned n=0;n<500000;++n)
        {
            // Keep the synthetic workload running without timing a reset.
            if (g.m_R[12]<64) g.m_R[12]=65535;
            g.RunCycles(128);
        }
        const double sec=std::chrono::duration<double>(
            std::chrono::steady_clock::now()-start).count();
        Uint8 state[SNGSU::StateBytes];
        g.SaveState(state);
        Uint64 hash=14695981039346656037ULL;
        for (auto value:state) { hash^=value; hash*=1099511628211ULL; }
        for (auto value:ram) { hash^=value; hash*=1099511628211ULL; }
        printf("%u %u %.6f %016llx %u\n",clock,por,sec,
               (unsigned long long)hash,(unsigned)g.IsRunning());
    }
}
