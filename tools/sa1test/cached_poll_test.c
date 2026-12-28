/* Differential for the bounded cached SA-1 polling executor.
   The general decoder is the reference; the native ROM fixture separately
   compares both paths against the hand-written R5900 interpreter. */
#include <stdio.h>
#include <string.h>
#include "types.h"
#include "sncpu.h"

static SNCpuT cpu, reference;
static Uint8 rom[65536], iram[2048];
static Uint32 rng = 0x13579bdfu;
static Uint32 next(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

/* Replay a short bus stream with alternating finalization horizons.
   Compare the new inlined single-read path against the old decoder,
   including stronger overlapping I-RAM penalties and future events. */
static int test_bus(void)
{
    static Uint8 expected[13][4][SNCPU_SA1_BUS_UNIT_MAX];
    Uint32 dirty[13][4], fast=0, fallback=0;
    for(unsigned t=0;t<30000;++t) {
        Uint32 info[12], horizon[12], oldEnd[12];
        const unsigned n=1+next()%12;
        Uint32 clock=next()%2000;
        for(unsigned j=0;j<n;++j) {
            clock+=next()%10;
            const Uint32 type=(next()%5)?SNCPU_SA1_BUS_IRAM:1+next()%3;
            const Uint32 bytes=(next()%4)?1:1+next()%3;
            const Uint32 speed=(next()%4)?0:1;
            info[j]=(clock&0xffffu)|(type<<19)|(bytes<<17)|(speed<<16);
            horizon[j]=clock-((next()%4==0 && clock)?1u:0u);
        }
        for(unsigned run=0;run<2;++run) {
            SNCPUSA1BusBeginLine();
            for(unsigned j=0;j<n;++j) {
                SNCPUSA1BusAppendEvent(info[j]&0xffffu,info[j]&~0xffffu);
                if(run && SNCPUSA1BusFinalizeSingleIRAM(horizon[j])) ++fast;
                else { if(run) ++fallback; SNCPUSA1BusFinalize(horizon[j]); }
                if(!run) {
                    oldEnd[j]=g_SNCPU_SA1BusFinalized;
                    memcpy(expected[j],g_SNCPU_SA1BusPenaltyUnits,sizeof(expected[j]));
                    memcpy(dirty[j],g_SNCPU_SA1BusDirtyEnd,sizeof(dirty[j]));
                } else if(oldEnd[j]!=g_SNCPU_SA1BusFinalized ||
                           memcmp(expected[j],g_SNCPU_SA1BusPenaltyUnits,sizeof(expected[j])) ||
                           memcmp(dirty[j],g_SNCPU_SA1BusDirtyEnd,sizeof(dirty[j]))) {
                    fprintf(stderr,"bus finalize index mismatch at %u/%u\n",t,j);return 1;
                }
            }
            if(run && SNCPUSA1BusFinalizeSingleIRAM(0xffffu)) ++fast;
            else SNCPUSA1BusFinalize(0xffffu);
            if(!run) {
                memcpy(expected[n],g_SNCPU_SA1BusPenaltyUnits,sizeof(expected[n]));
                memcpy(dirty[n],g_SNCPU_SA1BusDirtyEnd,sizeof(dirty[n]));
            } else if(memcmp(expected[n],g_SNCPU_SA1BusPenaltyUnits,sizeof(expected[n])) ||
                      memcmp(dirty[n],g_SNCPU_SA1BusDirtyEnd,sizeof(dirty[n])) ||
                      g_SNCPU_SA1BusFinalized!=g_SNCPU_SA1BusEventCount) {
                fprintf(stderr,"bus finalize row mismatch at %u\n",t);return 1;
            }
        }
    }
    SNCPUSA1BusBeginLine();
    if(!fast || !fallback)return 1;
    printf("SA1 single-event finalize differential: 30000 streams, %u inline, %u fallback, zero failures\n",fast,fallback);
    return 0;
}

int main(void)
{
    unsigned cases = 0, admitted = 0, fallback = 0;
    static const Uint32 offsets[] = {0,3,5,8};
    static const Uint8 branch[] = {0x10,0x30,0x50,0x70,0xd0,0xf0};
    g_SNCPU_SA1IRAM = iram;
    for (unsigned t = 0; t < 60000; ++t) {
        const unsigned two = next() & 1u;
        Uint8 code[] = {0x2c,0x10,0,0x10,0xfb,0x2c,0x12,0,0x30,0xf6};
        code[3] = branch[next()%6]; code[8] = branch[next()%6];
        if (two && (next()&1)) code[4] = 5;
        if (!two) code[5] = 0xea;
        memcpy(rom+0x8000,code,sizeof(code));
        memset(&cpu,0,sizeof(cpu));
        cpu.Bank[0].uBankCycle = SNCPU_CYCLE_FAST;
        cpu.Bank[0x8000 >> SNCPU_BANK_SHIFT].uBankCycle = SNCPU_CYCLE_FAST;
        cpu.Bank[0x8000 >> SNCPU_BANK_SHIFT].pMem = rom;
        cpu.Regs.rPC = 0x8000 + offsets[next()%(two?4:2)];
        cpu.Regs.rP = (Uint8)(next() & ~SNCPU_FLAG_M);
        cpu.Regs.rA.w = next(); cpu.Regs.rX.w = next(); cpu.Regs.rY.w = next();
        cpu.uOpenBus = (Uint8)next(); cpu.uCpuCycleCount = next();
        iram[16] = next(); iram[17] = next(); iram[18] = next(); iram[19] = next();

        /* Sparse exact contention rows; include odd clock phase and the
           direct-row boundary. The general decoder only reads live rows. */
        memset(g_SNCPU_SA1BusPenaltyUnits,0,sizeof(g_SNCPU_SA1BusPenaltyUnits));
        const Uint32 clock = (t%7==0) ? SNCPU_SA1_BUS_UNIT_MAX-128+next()%127 : next()%1400;
        for (unsigned row=SNCPU_SA1_BUS_ROM; row<=SNCPU_SA1_BUS_IRAM; row+=2) {
            Uint32 end = 0;
            for (unsigned j=0;j<80;++j) {
                const Uint32 pos=(clock+next()%250)%SNCPU_SA1_BUS_UNIT_MAX;
                g_SNCPU_SA1BusPenaltyUnits[row][pos] = (Uint8)(SNCPU_CYCLE_FAST*(1+((row==SNCPU_SA1_BUS_IRAM)&&(next()&1))));
                if (pos>=end) end=pos+1;
            }
            g_SNCPU_SA1BusDirtyEnd[row]=end;
        }
        const Int32 budget = 1+(next()%240);
        SNCPUAddCycles(&cpu,budget); cpu.Counter[SNCPU_COUNTER_LINE]+=(Int32)clock;
        reference=cpu;
        SNCPUSA1WordPollCache cache={0};
        const Uint32 initial=next();
        g_SNCPU_SA1BusConflictTicks=initial;
        const Uint32 expected=SNCPUSA1ExecuteWordPoll(&reference,&cache);
        const Uint32 conflict=g_SNCPU_SA1BusConflictTicks;
        if (!expected || !cache.mapping) { fprintf(stderr,"decoder rejected fixture %u\n",t); return 1; }
        g_SNCPU_SA1BusConflictTicks=initial;
        Uint32 got=SNCPUSA1ExecuteCachedWordPoll(&cpu,&cache);
        if (got) ++admitted;
        else {
            ++fallback;
            got=SNCPUSA1ExecuteWordPoll(&cpu,&cache);
        }
        ++cases;
        if (got!=expected || memcmp(&cpu,&reference,sizeof(cpu)) || g_SNCPU_SA1BusConflictTicks!=conflict) {
            fprintf(stderr,"cached poll mismatch at %u: clock=%u budget=%d got/expected=%u/%u PC=%06X/%06X\n",
                    t,clock,budget,got,expected,cpu.Regs.rPC,reference.Regs.rPC);
            return 1;
        }
    }
    if (!admitted || !fallback) return 1;
    printf("SA1 cached poll differential: %u cases, %u cached, %u fallback, zero failures\n",cases,admitted,fallback);
    memset(g_SNCPU_SA1BusPenaltyUnits,0,sizeof(g_SNCPU_SA1BusPenaltyUnits));
    memset(g_SNCPU_SA1BusDirtyEnd,0,sizeof(g_SNCPU_SA1BusDirtyEnd));
    return test_bus();
}
