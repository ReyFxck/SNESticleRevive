/* Native EE synthetic scheduler digest. Run the same program against
   two Release object directories and compare every fixture digest.
   No commercial ROM, external assets or BIOS are embedded. */
#include <string.h>
#include <stdio.h>
#include <kernel.h>
#include <sio.h>
#include "types.h"
#include "snsa1.h"
#include "sntiming.h"
static Uint8 rom[0x200000], bwram[0x8000];
static SNCpuT host;
static SNSA1 sa1;
static Uint64 digest;
static void hash(const void *data,unsigned n) {
    const Uint8 *p=(const Uint8 *)data;
    while(n--) {digest^=*p++;digest*=1099511628211ULL;}
}
static void report(unsigned fixture,unsigned count) {
    char s[128];snprintf(s,sizeof(s),"SA1 cached scheduler fixture %u slices=%u digest=%016llx\n",fixture,count,(unsigned long long)digest);sio_putsn(s);
}
int main() {
    sio_init(38400,0,0,0,0);
    for(unsigned fixture=0;fixture<12;++fixture) {
        memset(rom,0xea,sizeof(rom));memset(bwram,0,sizeof(bwram));
        // Two tests: leave on a negative first word, repeat on a negative
        // second word. An exiting loop stores a marker before branching back.
        const Uint8 code[]={0x2c,0x10,0x00,0x30,0x05,0x2c,0x12,0x00,0x30,0xf6,
            0xe6,0x20,0x80,0xf2};
        memcpy(rom,code,sizeof(code));
        sa1.SetMemory(rom,sizeof(rom),bwram,sizeof(bwram)); sa1.Reset(TRUE);
        sa1.WriteRegister(0x2204,0x80);sa1.WriteRegister(0x2200,0);
        sa1.WriteRegister(0x2229,0xff);sa1.WriteRegister(0x222a,0xff);
        sa1.GetCpu()->Regs.rE=0;sa1.GetCpu()->Regs.rP=SNCPU_FLAG_I;
        sa1.GetCpu()->Regs.rPC=0x008000+(fixture%4==0?0:fixture%4==1?3:fixture%4==2?5:8);
        sa1.GetCpu()->Regs.rA.w=1;
        sa1.WriteIRAM(0x13,0x80);
        SNCPUNew(&host);SNCPUSA1BusSetHost(&host);
        unsigned count=0;digest=1469598103934665603ULL;
        for(unsigned line=0;line<32;++line) {
            SNCPUSA1BusBeginLine();SNCPUResetCounter(sa1.GetCpu(),SNCPU_COUNTER_LINE);
            unsigned prev=0;
            for (unsigned clock=0;clock<SNES_CYCLESPERLINE;) {
                unsigned delta=1+((clock*17u+line*23u+fixture*29u)%81);
                if(clock+delta>SNES_CYCLESPERLINE)delta=SNES_CYCLESPERLINE-clock;
                clock+=delta;
                host.Counter[SNCPU_COUNTER_LINE]=clock;
                if(fixture%3!=0)SNCPUSA1BusRecord(&host,0xc08000,(fixture&1)?6:8,1);
                if(fixture%3!=1)SNCPUSA1BusRecord(&host,0x003010,(fixture&2)?6:8,1);
                if((count%19)==0)sa1.WriteIRAM(0x11,(count%38)==0?0x80:0);
                if((count%27)==0)sa1.WriteIRAM(0x13,(count%54)==0?0:0x80);
                if(fixture>=8 && count%53==0) {
                    // Cache invalidation through serialization/remapping
                    SA1SaveState checkpoint;sa1.SaveState(&checkpoint);sa1.RestoreState(&checkpoint);
                }
                sa1.StepMasterCycles((Int32)(clock-prev),(Int32)clock);prev=clock;
                SA1SaveState state;sa1.SaveState(&state);
                hash(&state,sizeof(state));hash(&sa1.GetCpu()->uCpuCycleCount,sizeof(Uint32));
                const Uint32 c=SNCPUSA1BusGetConflictTicks();hash(&c,sizeof(c));
                ++count;
            }
        }
        report(fixture,count);SNCPUSA1BusSetHost(NULL);SNCPUDelete(&host);
    }
    sio_putsn("SA1 cached scheduler digest complete\n");SleepThread();return 0;
}
