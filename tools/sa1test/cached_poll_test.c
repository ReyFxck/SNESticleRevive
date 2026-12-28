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

/* Straight instruction-by-instruction model for a single LDA absolute
   loop. It does not use the decoder, cached pair, or production kernel. */
static Uint32 load_reference(SNCpuT *c, Uint8 op)
{
    Uint32 clock=(Uint32)SNCPUGetCounter(c,SNCPU_COUNTER_LINE), start=clock;
    const Uint32 limit=clock+(Uint32)c->Cycles;
    Uint32 machine=0, conflict=0;
    while (clock<limit) {
        if (c->Regs.rPC==0x8000) {
            for (unsigned i=0;i<5;++i) {
                const Uint32 type=i<3?SNCPU_SA1_BUS_ROM:SNCPU_SA1_BUS_IRAM;
                const Uint32 penalty=g_SNCPU_SA1BusPenaltyUnits[type][clock];
                clock+=SNCPU_CYCLE_FAST+penalty; conflict+=penalty; ++machine;
            }
            const Uint16 data=(Uint16)(iram[16]|((Uint16)iram[17]<<8));
            c->Regs.rA.w=data; c->uOpenBus=(Uint8)(data>>8);
            c->Regs.rP=(c->Regs.rP&~(SNCPU_FLAG_N|SNCPU_FLAG_Z)) |
                (data&0x8000?SNCPU_FLAG_N:0) | (data==0?SNCPU_FLAG_Z:0);
            c->Regs.rPC=0x8003;
            if(clock>=limit) break;
        }
        for (unsigned i=0;i<2;++i) {
            const Uint32 penalty=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_ROM][clock];
            clock+=SNCPU_CYCLE_FAST+penalty; conflict+=penalty; ++machine;
        }
        c->uOpenBus=0xfb;
        const Bool isSet=(c->Regs.rP&((op==0x10||op==0x30)?SNCPU_FLAG_N:SNCPU_FLAG_Z))!=0;
        if(isSet!=(op==0x30||op==0xf0)) {c->Regs.rPC=0x8005;break;}
        c->Regs.rPC=0x8000; clock+=SNCPU_CYCLE_FAST; ++machine;
    }
    c->Cycles-=(Int32)(clock-start);
    c->uCpuCycleCount+=machine;
    if(c->Regs.rP&SNCPU_FLAG_X) {c->Regs.rX.w &=0xff;c->Regs.rY.w &=0xff;}
    g_SNCPU_SA1BusConflictTicks+=conflict/SNCPU_CYCLE_FAST;
    return machine;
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

    static const Uint8 loadBranches[]={0x10,0x30,0xd0,0xf0};
    for(unsigned t=0;t<30000;++t) {
        const Uint8 op=loadBranches[next()%4];
        Uint8 program[]={0xad,0x10,0,op,0xfb,0xea};
        memcpy(rom+0x8000,program,sizeof(program));
        memset(&cpu,0,sizeof(cpu));
        cpu.Bank[0].uBankCycle=SNCPU_CYCLE_FAST;
        cpu.Bank[0x8000>>SNCPU_BANK_SHIFT].uBankCycle=SNCPU_CYCLE_FAST;
        cpu.Bank[0x8000>>SNCPU_BANK_SHIFT].pMem=rom;
        cpu.Regs.rPC=0x8000+((next()&1)?3:0);
        cpu.Regs.rP=(Uint8)(next()&~SNCPU_FLAG_M);
        cpu.Regs.rA.w=next();cpu.Regs.rX.w=next();cpu.Regs.rY.w=next();
        cpu.uOpenBus=next();cpu.uCpuCycleCount=next();
        iram[16]=(t%3)?next():0;iram[17]=(t%3)?next():0;
        const Uint32 clock=next()%1400;
        const Int32 budget=1+(next()%192);
        SNCPUAddCycles(&cpu,budget);cpu.Counter[SNCPU_COUNTER_LINE]+=clock;
        memset(g_SNCPU_SA1BusPenaltyUnits,0,sizeof(g_SNCPU_SA1BusPenaltyUnits));
        for(unsigned row=SNCPU_SA1_BUS_ROM;row<=SNCPU_SA1_BUS_IRAM;row+=2) {
            Uint32 end=0;
            for(unsigned j=0;j<80;++j) {
                const Uint32 pos=clock+next()%250;
                g_SNCPU_SA1BusPenaltyUnits[row][pos]=(Uint8)(6*(1+((row==SNCPU_SA1_BUS_IRAM)&&(next()&1))));
                if(pos>=end)end=pos+1;
            }
            g_SNCPU_SA1BusDirtyEnd[row]=end;
        }
        reference=cpu;
        const Uint32 initial=next();
        g_SNCPU_SA1BusConflictTicks=initial;
        const Uint32 expected=load_reference(&reference,op), conflict=g_SNCPU_SA1BusConflictTicks;
        static SNCpuT fresh;fresh=cpu;
        SNCPUSA1WordPollCache cache={0};
        g_SNCPU_SA1BusConflictTicks=initial;
        const Uint32 cold=SNCPUSA1ExecuteWordPoll(&fresh,&cache);
        if(cold!=expected || memcmp(&fresh,&reference,sizeof(cpu)) ||
           g_SNCPU_SA1BusConflictTicks!=conflict || !cache.pair[0].loadAccumulator) {
            fprintf(stderr,"cold LDA poll mismatch at %u\n",t);return 1;
        }
        g_SNCPU_SA1BusConflictTicks=initial;
        const Uint32 got=SNCPUSA1ExecuteCachedWordPoll(&cpu,&cache);
        if(got!=expected || memcmp(&cpu,&reference,sizeof(cpu)) || g_SNCPU_SA1BusConflictTicks!=conflict) {
            fprintf(stderr,"cached LDA poll mismatch at %u\n",t);return 1;
        }
    }
    puts("SA1 LDA poll differential: 30000 cold and cached cases, zero failures");
    return 0;
}
