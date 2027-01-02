/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements sncpu behavior for SNES CPU emulation.
 */

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "types.h"
#include "sndisasm.h"
#include "sncpu.h"
#include "sntargetprofile.h"

volatile Uint32 g_SNCPU_SA1BusTrackEnabled = 0;
volatile Uint32 g_SNCPU_SA1BusEventCount = 0;
Uint8 g_SNCPU_SA1HostBusPage[0x1000000u / SNCPU_BANK_SIZE];
Uint32 g_SNCPU_SA1BusEventInfo[SNCPU_SA1_BUS_EVENT_MAX];
SNCpuT *g_SNCPU_SA1BusHostCpu = NULL;
SNCpuT *g_SNCPU_SA1ExecCpu = NULL;
Uint8 *g_SNCPU_SA1IRAM = NULL;
Uint8 g_SNCPU_SA1CIWP = 0;
Uint8 *g_SNCPU_SA1BWRAM = NULL;
Uint32 g_SNCPU_SA1BWRAMMask = 0xFFFFFFFFu;
Uint32 g_SNCPU_SA1BWRAMWriteEnabled = 0;
Uint32 g_SNCPU_SA1BWRAMProtectedBytes = 0xFFFFFFFFu;
Uint32 g_SNCPU_SA1BWRAMMap = 0;
Uint8 g_SNCPU_SA1BusPenaltyUnits[4][SNCPU_SA1_BUS_UNIT_MAX];
static Uint32 g_SNCPU_SA1BusFinalized = 0;
static Bool g_SNCPU_SA1BusLazyHistory=FALSE;
/* ROM and I-RAM penalty rows encode exact occupancy (and I-RAM speed).
   Only BW-RAM needs a separate true-occupancy map: its CPU penalty row
   intentionally also marks the preceding tick for a two-tick access. */
static Uint32 g_SNCPU_SA1BusBWBits[SNCPU_SA1_BUS_TICK_MAX / 32];
/* Exclusive high-water mark of bytes written in each penalty row. */
Uint32 g_SNCPU_SA1BusDirtyEnd[4];
Uint32 g_SNCPU_SA1BusConflictTicks = 0;
/* Also incremented by the S-CPU R5900 event recorder. */
Uint32 g_SNCPU_SA1BusDroppedEvents = 0;

static Uint8 SNCPUSA1BusType(Uint32 uAddr, Bool bSA1Side)
{
	Uint8 uBank=(Uint8)((uAddr>>16)&0xFF); Uint16 uLow=(Uint16)uAddr;
	Bool bSystem=(uBank<=0x3F || (uBank>=0x80 && uBank<=0xBF));
	if (bSystem) {
		if (bSA1Side && (uLow<0x0800 || (uLow>=0x3000 && uLow<0x3800))) return SNCPU_SA1_BUS_IRAM;
		if (!bSA1Side && uLow>=0x3000 && uLow<0x3800) return SNCPU_SA1_BUS_IRAM;
		if (uLow>=0x6000 && uLow<=0x7FFF) return SNCPU_SA1_BUS_BWRAM;
		if (uLow>=0x8000) return SNCPU_SA1_BUS_ROM;
	}
	if (bSA1Side) { if (uBank>=0x40 && uBank<=0x6F) return SNCPU_SA1_BUS_BWRAM; }
	else if (uBank>=0x40 && uBank<=0x4F) return SNCPU_SA1_BUS_BWRAM;
	if (uBank>=0xC0) return SNCPU_SA1_BUS_ROM;
	return SNCPU_SA1_BUS_NONE;
}

#if defined(__mips__) || defined(SNCPU_SA1_WORD_POLL_TEST)
/* Immutable ROM decoding is cached, never the shared I-RAM data. On a
   slice boundary the scheduler has materialized all host accesses for
   that slice. A pure BIT/conditional-branch loop may therefore execute
   with a local bus clock and live I-RAM snapshot, with the *same* per-byte
   penalties as the R5900 interpreter. No emulated time is dropped. */
static Bool SNCPUSA1DecodeWordPollPair(SNCpuT *cpu, const Uint8 *code,
                                    Uint32 pc, SNCPUSA1WordPollPair *pair)
{
    Uint32 addr,low;
    const Bool load=code[0]==0xadu;
    const Bool byte=(cpu->Regs.rP&SNCPU_FLAG_M)!=0;
    if (!load && (code[0]!=0x2c || byte)) return FALSE;
    switch (code[3]) {
    case 0x10:case 0x30:case 0x50:case 0x70:case 0xd0:case 0xf0:break;
    default:return FALSE;
    }
    if (load && (code[3]==0x50u || code[3]==0x70u)) return FALSE;
    addr=cpu->Regs.rDB|code[1]|((Uint32)code[2]<<8);
    low=addr&0xffffu;
    if (SNCPUSA1BusType(addr,TRUE)!=SNCPU_SA1_BUS_IRAM ||
        !((low<=0x7ffu-!byte)||(low>=0x3000u&&low<=0x37ffu-!byte)) ||
        cpu->Bank[addr>>SNCPU_BANK_SHIFT].uBankCycle!=SNCPU_CYCLE_FAST)
        return FALSE;
    pair->addr=low&0x7ffu;
    pair->target=(pc&0xff0000u)|((pc+5+(Int8)code[4])&0xffffu);
    pair->branch=code[3];pair->rel=code[4];
    pair->mask=(code[3]==0x10||code[3]==0x30)?SNCPU_FLAG_N:
               (code[3]==0x50||code[3]==0x70)?SNCPU_FLAG_V:SNCPU_FLAG_Z;
    pair->want=(code[3]==0x30||code[3]==0x70||code[3]==0xf0)?pair->mask:0;
    return TRUE;
}

static Int32 SNCPUSA1WordPollPhase(const SNCPUSA1WordPollCache *c, Uint32 pc)
{
    const Uint32 d=pc-c->start;
    if (d==0) return 0;
    if (d==3) return 1;
    if (c->count==2 && d==5) return 2;
    if (c->count==2 && d==8) return 3;
    return -1;
}

static Bool SNCPUSA1WordPollTaken(Uint32 p, Uint8 op)
{
    const Uint32 mask=(op==0x10||op==0x30)?SNCPU_FLAG_N:
                      (op==0x50||op==0x70)?SNCPU_FLAG_V:SNCPU_FLAG_Z;
    return ((p&mask)!=0)==(op==0x30||op==0x70||op==0xf0);
}

/* Advance one bus byte at its original timestamp. Row values are native
   master-clock units and conflict accounting charges one tick per 6 units. */
static inline Uint32 SNCPUSA1WordPollByte(Uint32 clock,const Uint8 *row,
                                       Uint32 dirty,Uint32 *conflict)
{
    const Uint32 penalty=clock<dirty?row[clock]:0;
    *conflict+=penalty;
    return clock+SNCPU_CYCLE_FAST+penalty;
}

/* A closed absolute LDA wait uses the same immutable decode and shared
   RAM timing as BIT, while retaining the accumulator and open bus. */
static Uint32 SNCPUSA1ExecuteLoadPoll(SNCpuT *cpu,const SNCPUSA1WordPollCache *c,
    Int32 phase, Uint32 now)
{
    const SNCPUSA1WordPollPair *pair=&c->pair[0];
    const Uint32 limit=now+(Uint32)cpu->Cycles;
    if (limit>SNCPU_SA1_BUS_UNIT_MAX-96u) return 0;
    const Uint8 *rom=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_ROM];
    const Uint8 *iram=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_IRAM];
    const Uint32 lo=g_SNCPU_SA1IRAM[pair->addr];
    const Uint32 hi=c->dataBytes==2?g_SNCPU_SA1IRAM[pair->addr+1u]:lo;
    const Uint32 value=c->dataBytes==2?lo|(hi<<8):lo;
    const Uint32 nz=(hi&SNCPU_FLAG_N)|(value?0:SNCPU_FLAG_Z);
    Uint32 clock=now, pc=c->start+(phase?3u:0u), p=cpu->Regs.rP;
    Uint32 machine=0, bus=cpu->uOpenBus, a=cpu->Regs.rA.w;
    while (clock<limit) {
        if (pc==c->start) {
            clock+=SNCPU_CYCLE_FAST+rom[clock];
            clock+=SNCPU_CYCLE_FAST+rom[clock];
            clock+=SNCPU_CYCLE_FAST+rom[clock];
            clock+=SNCPU_CYCLE_FAST+iram[clock];
            if (c->dataBytes==2) clock+=SNCPU_CYCLE_FAST+iram[clock];
            machine+=3u+c->dataBytes;
            a=c->dataBytes==2?value:((a&0xff00u)|value);
            p=(p&~(SNCPU_FLAG_N|SNCPU_FLAG_Z))|nz;
            bus=hi; pc+=3;
            if (clock>=limit) break;
        }
        clock+=SNCPU_CYCLE_FAST+rom[clock];
        clock+=SNCPU_CYCLE_FAST+rom[clock];
        machine+=2;
        bus=pair->rel;
        if ((p&pair->mask)!=pair->want) {pc+=2;break;}
        ++machine;
        clock+=SNCPU_CYCLE_FAST;
        pc=c->start;
    }
    const Uint32 elapsed=clock-now;
    cpu->Cycles-=(Int32)elapsed;
    cpu->uCpuCycleCount+=machine;
    cpu->Regs.rPC=pc; cpu->Regs.rP=(Uint8)p;
    cpu->Regs.rA.w=(Uint16)a; cpu->uOpenBus=(Uint8)bus;
    if (p&SNCPU_FLAG_X) {cpu->Regs.rX.w&=0xff;cpu->Regs.rY.w&=0xff;}
    g_SNCPU_SA1BusConflictTicks+=(elapsed-machine*SNCPU_CYCLE_FAST)/SNCPU_CYCLE_FAST;
    return machine;
}

Uint32 SNCPUSA1ExecuteWordPoll(SNCpuT *cpu, SNCPUSA1WordPollCache *c)
{
    Uint32 pc=cpu->Regs.rPC, p=cpu->Regs.rP, cycle, limit, elapsed, machine=0, conflict=0;
    Uint32 flags[2], values[2], phasePc, bus=cpu->uOpenBus;
    const Uint32 romEnd=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM];
    const Uint32 iramEnd=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_IRAM];
    const Uint8 *romRow=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_ROM];
    const Uint8 *iramRow=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_IRAM];
    const Int32 now=SNCPUGetCounter(cpu,SNCPU_COUNTER_LINE);
    const SNCpuBankT *bank=&cpu->Bank[pc>>SNCPU_BANK_SHIFT];
    Int32 phase;
    const Uint8 dataBytes=(p&SNCPU_FLAG_M)?1:2;
    if (cpu->Cycles<=0 || now<0 || cpu->Regs.rE ||
        cpu->uSignal || cpu->nAbortCycles || !g_SNCPU_SA1IRAM ||
        !bank->pMem || bank->bRAM || bank->uBankCycle!=SNCPU_CYCLE_FAST)
        return 0;
    phase=SNCPUSA1WordPollPhase(c,pc);
    if (phase<0 || c->mapping!=bank->pMem || c->db!=cpu->Regs.rDB || c->dataBytes!=dataBytes) {
        const Uint32 page=pc&~((Uint32)SNCPU_BANK_MASK);
        const Uint8 op=bank->pMem[pc];
        if (op==0xad || op==0x10 || op==0x30 || op==0xd0 || op==0xf0) {
            const Uint32 back=op==0xad?0u:3u;
            if (pc-page>=back && pc-page-back<=SNCPU_BANK_SIZE-5u &&
                ((pc-back)&0xffffu)<=0xfffau) {
                const Uint32 start=pc-back;
                const Uint8 *code=bank->pMem+start;
                if (code[0]==0xadu && code[4]==0xfbu &&
                    SNCPUSA1BusType(start,TRUE)==SNCPU_SA1_BUS_ROM) {
                    SNCPUSA1WordPollPair load;
                    if (SNCPUSA1DecodeWordPollPair(cpu,code,start,&load)) {
                        c->mapping=bank->pMem; c->start=start; c->db=cpu->Regs.rDB;
                        c->count=1; c->dataBytes=dataBytes; c->loadsAccumulator=1;
                        c->pair[0]=load;
                        return SNCPUSA1ExecuteLoadPoll(cpu,c,back!=0,(Uint32)now);
                    }
                }
            }
        }
        if (dataBytes!=2 || (op!=0x2c && op!=0x10 && op!=0x30 && op!=0x50 &&
            op!=0x70 && op!=0xd0 && op!=0xf0)) return 0;
        if (SNCPUSA1BusType(pc,TRUE)!=SNCPU_SA1_BUS_ROM) return 0;
        SNCPUSA1WordPollCache next = {0};
        Uint32 back;
        for (back=0;back<=8 && back<=pc-page;++back) {
            const Uint32 start=pc-back;
            if (start-page>SNCPU_BANK_SIZE-5 || (start&0xffffu)>0xfffau)
                continue;
            const Uint8 *code=bank->pMem+start;
            if (code[0]!=0x2cu || !SNCPUSA1DecodeWordPollPair(cpu,code,start,&next.pair[0])) continue;
            next.count=0;
            next.dataBytes=2;
            if (start-page<=SNCPU_BANK_SIZE-10 &&
                (start&0xffffu)<=0xfff5u && code[5]==0x2cu &&
                SNCPUSA1DecodeWordPollPair(cpu,code+5,start+5,&next.pair[1]) &&
                next.pair[1].target==start &&
                (next.pair[0].target==start || next.pair[0].target>=start+10))
                next.count=2;
            else if (next.pair[0].target==start) next.count=1;
            if (!next.count) continue;
            next.start=start; next.mapping=bank->pMem; next.db=cpu->Regs.rDB;
            phase=SNCPUSA1WordPollPhase(&next,pc);
            if (phase>=0) { *c=next;break; }
        }
        if (back>8 || back>pc-page || phase<0) return 0;
    }
    if (c->loadsAccumulator) return SNCPUSA1ExecuteLoadPoll(cpu,c,phase,(Uint32)now);
    cycle=(Uint32)now; limit=cycle+(Uint32)cpu->Cycles;
    /* Use the exact rows directly for short slices and a contended
       prefix of longer slices. Rows are zero outside their dirty ranges.
       Keep headroom for the worst final instruction overshoot; once a
       longer slice has no pending contention, fold the remaining loop. */
    const Bool shortSlice=cpu->Cycles<=36;
    if ((shortSlice || cycle<romEnd || cycle<iramEnd) &&
        limit<=SNCPU_SA1_BUS_UNIT_MAX-96u) {
        do {
            const Uint32 i=(Uint32)phase>>1;
            const SNCPUSA1WordPollPair *pair=&c->pair[i];
            phasePc=c->start+(i?5u:0u);
            if (!(phase&1)) {
                const Uint32 addr=pair->addr;
                const Uint32 value=g_SNCPU_SA1IRAM[addr]|((Uint32)g_SNCPU_SA1IRAM[addr+1]<<8);
                cycle+=SNCPU_CYCLE_FAST+romRow[cycle];
                cycle+=SNCPU_CYCLE_FAST+romRow[cycle];
                cycle+=SNCPU_CYCLE_FAST+romRow[cycle];
                cycle+=SNCPU_CYCLE_FAST+iramRow[cycle];
                cycle+=SNCPU_CYCLE_FAST+iramRow[cycle];
                machine+=5;bus=value>>8;
                p=(p&~(SNCPU_FLAG_N|SNCPU_FLAG_V|SNCPU_FLAG_Z))|
                    (bus&(SNCPU_FLAG_N|SNCPU_FLAG_V))|
                    ((value&cpu->Regs.rA.w)?0:SNCPU_FLAG_Z);
                pc=phasePc+3;
                if (cycle>=limit) break;
            }
            cycle+=SNCPU_CYCLE_FAST+romRow[cycle];
            cycle+=SNCPU_CYCLE_FAST+romRow[cycle];
            machine+=2;bus=pair->rel;
            if ((p&pair->mask)==pair->want) {
                cycle+=SNCPU_CYCLE_FAST;++machine;pc=pair->target;
            } else pc=phasePc+5;
            if (pc==c->start) phase=0;
            else if (c->count==2 && pc==c->start+5) phase=2;
            else { phase=-1;break; }
            if (!shortSlice && cycle>=romEnd && cycle>=iramEnd && cycle<limit) break;
        } while (cycle<limit);
        conflict=cycle-(Uint32)now-machine*SNCPU_CYCLE_FAST;
        if (shortSlice || phase<0 || cycle>=limit) goto done;
        // Remaining clock range is clear. Use the full repetition fold.
    }
    /* Data is sampled only after admission, at every scheduler entry.
       The host cannot write I-RAM while this cartridge CPU is running. */
    for (Uint32 i=0;i<c->count;++i) {
        const Uint32 addr=c->pair[i].addr;
        values[i]=g_SNCPU_SA1IRAM[addr]|((Uint32)g_SNCPU_SA1IRAM[addr+1]<<8);
        flags[i]=((values[i]>>8)&(SNCPU_FLAG_N|SNCPU_FLAG_V))|
                 ((values[i]&cpu->Regs.rA.w)?0:SNCPU_FLAG_Z);
    }
    while (cycle<limit && phase>=0) {
        const Uint32 i=(Uint32)phase>>1;
        const SNCPUSA1WordPollPair *pair=&c->pair[i];
        phasePc=c->start+(i?5u:0u);
        if (!(phase&1)) {
            /* Uncontended full repetitions can be retired arithmetically.
               The short contended prefix and final partial loop are
               executed operation by operation at their exact clocks. */
            if (!phase && cycle>=romEnd && cycle>=iramEnd) {
                const Bool first=SNCPUSA1WordPollTaken(flags[0],c->pair[0].branch);
                const Bool second=c->count==2 && SNCPUSA1WordPollTaken(flags[1],c->pair[1].branch);
                const Uint32 ticks=first&&c->pair[0].target==c->start?8:
                    (!first&&second&&c->pair[1].target==c->start?15:0);
                if (ticks) {
                    const Uint32 loops=(limit-cycle)/(ticks*SNCPU_CYCLE_FAST);
                    if (loops) {
                        const Uint32 last=ticks==8?0:1;
                        machine+=ticks*loops;cycle+=ticks*loops*SNCPU_CYCLE_FAST;
                        p=(p&~(SNCPU_FLAG_N|SNCPU_FLAG_V|SNCPU_FLAG_Z))|flags[last];
                        bus=c->pair[last].rel; pc=c->start;
                        if (cycle>=limit) break;
                    }
                }
            }
            if (cycle>=romEnd) cycle+=3*SNCPU_CYCLE_FAST;
            else {
                cycle=SNCPUSA1WordPollByte(cycle,romRow,romEnd,&conflict);
                cycle=SNCPUSA1WordPollByte(cycle,romRow,romEnd,&conflict);
                cycle=SNCPUSA1WordPollByte(cycle,romRow,romEnd,&conflict);
            }
            if (cycle>=iramEnd) cycle+=2*SNCPU_CYCLE_FAST;
            else {
                cycle=SNCPUSA1WordPollByte(cycle,iramRow,iramEnd,&conflict);
                cycle=SNCPUSA1WordPollByte(cycle,iramRow,iramEnd,&conflict);
            }
            machine+=5;bus=values[i]>>8;
            p=(p&~(SNCPU_FLAG_N|SNCPU_FLAG_V|SNCPU_FLAG_Z))|flags[i];
            pc=phasePc+3; ++phase;
            if (cycle>=limit) break;
        }
        if (cycle>=romEnd) cycle+=2*SNCPU_CYCLE_FAST;
        else {
            cycle=SNCPUSA1WordPollByte(cycle,romRow,romEnd,&conflict);
            cycle=SNCPUSA1WordPollByte(cycle,romRow,romEnd,&conflict);
        }
        machine+=2; bus=pair->rel;
        if (SNCPUSA1WordPollTaken(p,pair->branch)) {
            cycle+=SNCPU_CYCLE_FAST;++machine;pc=pair->target;
        } else pc=phasePc+5;
        if (pc==c->start) phase=0;
        else if (c->count==2 && pc==c->start+5) phase=2;
        else break;
    }
done:
    elapsed=cycle-(Uint32)now;
    cpu->Cycles-=(Int32)elapsed;
    cpu->uCpuCycleCount+=machine;
    cpu->Regs.rPC=pc;cpu->Regs.rP=(Uint8)p;cpu->uOpenBus=(Uint8)bus;
    if (p&SNCPU_FLAG_X) {cpu->Regs.rX.w&=0xff;cpu->Regs.rY.w&=0xff;}
    g_SNCPU_SA1BusConflictTicks+=conflict/SNCPU_CYCLE_FAST;
    return machine;
}
#endif

// Mark a contiguous range with at most one read/modify/write per bitset word.
static inline void SNCPUSA1BusMarkBits(Uint32 *pBits, Uint32 uFirst, Uint32 uLast)
{
	Uint32 a=uFirst>>5, b=uLast>>5;
	Uint32 lo=0xFFFFFFFFu<<(uFirst&31);
	Uint32 hi=0xFFFFFFFFu>>(31-(uLast&31));
	if (a==b) { pBits[a]|=lo&hi; return; }
	pBits[a]|=lo;
	while (++a<b) pBits[a]=0xFFFFFFFFu;
	pBits[b]|=hi;
}

static void SNCPUSA1BusMark(Uint8 uType, Uint32 uFirst, Uint32 uLast, Bool bFast)
{
	Uint32 uEnd, uUnit;
	Uint8 *pPenalty;
	Bool bBW, bFastIRAM;
	Uint8 uPenalty;
	if (!uType || uType>SNCPU_SA1_BUS_IRAM || uFirst>=SNCPU_SA1_BUS_TICK_MAX || uFirst>uLast) return;
	if (uLast>=SNCPU_SA1_BUS_TICK_MAX) uLast=SNCPU_SA1_BUS_TICK_MAX-1;
	pPenalty=g_SNCPU_SA1BusPenaltyUnits[uType];
	bBW=(uType==SNCPU_SA1_BUS_BWRAM);
	bFastIRAM=(uType==SNCPU_SA1_BUS_IRAM && bFast);
	uPenalty=(Uint8)(SNCPU_CYCLE_FAST*((bBW || bFastIRAM)?2:1));
	uEnd=uLast*SNCPU_CYCLE_FAST+1;
	if (uEnd>g_SNCPU_SA1BusDirtyEnd[uType]) g_SNCPU_SA1BusDirtyEnd[uType]=uEnd;
	if (bBW) SNCPUSA1BusMarkBits(g_SNCPU_SA1BusBWBits,uFirst,uLast);
	if (bBW && uFirst>0) --uFirst;
	// Only slow I-RAM can overlap an existing higher penalty.
	if (uType==SNCPU_SA1_BUS_IRAM && !bFast) {
		for (uUnit=uFirst*SNCPU_CYCLE_FAST; uUnit<uEnd; uUnit+=SNCPU_CYCLE_FAST)
			if (pPenalty[uUnit]<uPenalty) pPenalty[uUnit]=uPenalty;
	} else {
		for (uUnit=uFirst*SNCPU_CYCLE_FAST; uUnit<uEnd; uUnit+=SNCPU_CYCLE_FAST)
			pPenalty[uUnit]=uPenalty;
	}
}

#if defined(__mips__)
#include "snsa1jit.h"
static void SA1TraceRelease(void);
static void SA1TraceClearDeferred(void);
static void SA1TraceRestoreDeferred(void);
static Uint32 g_SA1DeferredCount;
#endif
void SNCPUSA1BusSetHost(SNCpuT *pCpu)
{
#if defined(__mips__)
    if (!pCpu) { SA1TraceRelease(); SJRelease(); }
#endif
	// The only mixed S-CPU page is $2000-$3FFF (I-RAM at $3000-$37FF).
	if (pCpu) {
		Uint32 i;
		for (i=0; i<sizeof(g_SNCPU_SA1HostBusPage); ++i) {
			Uint32 addr=i<<SNCPU_BANK_SHIFT;
			g_SNCPU_SA1HostBusPage[i]=SNCPUSA1BusType(addr,FALSE);
			if (SNCPUSA1BusType(addr+0x1000,FALSE)==SNCPU_SA1_BUS_IRAM)
				g_SNCPU_SA1HostBusPage[i]=SNCPU_SA1_BUS_MIX_HIGH;
		}
	}
	g_SNCPU_SA1BusHostCpu=pCpu;
	g_SNCPU_SA1BusTrackEnabled=pCpu?1u:0u;
	g_SNCPU_SA1BusConflictTicks=0;
	g_SNCPU_SA1BusDroppedEvents=0;
	SNCPUSA1BusBeginLine();
}
void SNCPUSA1BusSetExecCpu(SNCpuT *pCpu)
{
	g_SNCPU_SA1ExecCpu=pCpu;
}

void SNCPUSA1BusSetIRAM(Uint8 *pIRAM)
{
	g_SNCPU_SA1IRAM=pIRAM;
}

void SNCPUSA1FastMemConfig(Uint8 *pIRAM, Uint8 uCIWP,
                           Uint8 *pBWRAM, Uint32 uBWRAMBytes,
                           Bool bBWRAMWriteEnabled, Uint32 uProtectedBytes,
                           Uint8 uBWRAMMap)
{
	g_SNCPU_SA1IRAM = pIRAM;
	g_SNCPU_SA1CIWP = uCIWP;
	g_SNCPU_SA1BWRAM = pBWRAM;
	g_SNCPU_SA1BWRAMWriteEnabled = bBWRAMWriteEnabled ? 1u : 0u;
	g_SNCPU_SA1BWRAMProtectedBytes = uProtectedBytes;
	g_SNCPU_SA1BWRAMMap = uBWRAMMap;

	/* Common SA-1 BW-RAM sizes are powers of two. Keep the R5900 hot path
	   branchless after address masking; unusual sizes fall back to C. */
	if (pBWRAM && uBWRAMBytes && !(uBWRAMBytes & (uBWRAMBytes - 1u)))
		g_SNCPU_SA1BWRAMMask = uBWRAMBytes - 1u;
	else
		g_SNCPU_SA1BWRAMMask = 0xFFFFFFFFu;
}

void SNCPUSA1BusTagCpu(SNCpuT *pCpu)
{
	Uint32 i;
	if (!pCpu) return;
	for (i=0; i<SNCPU_BANK_NUM; i++) {
		Uint32 uAddr=i<<SNCPU_BANK_SHIFT;
		Uint8 uBank=(Uint8)(uAddr>>16);
		Uint16 uLow=(Uint16)uAddr;
		Bool bSystem=(uBank<=0x3F || (uBank>=0x80 && uBank<=0xBF));
		Uint8 uType=SNCPU_SA1_BUS_NONE;
		if (bSystem) {
			if (uLow<0x2000) uType=SNCPU_SA1_BUS_MIX_LOW;
			else if (uLow<0x4000) uType=SNCPU_SA1_BUS_MIX_HIGH;
			else if (uLow>=0x6000 && uLow<0x8000) uType=SNCPU_SA1_BUS_BWRAM;
			else if (uLow>=0x8000) uType=SNCPU_SA1_BUS_ROM;
		} else if (uBank>=0x40 && uBank<=0x6F) {
			uType=SNCPU_SA1_BUS_BWRAM;
		} else if (uBank>=0xC0) {
			uType=SNCPU_SA1_BUS_ROM;
		}
		pCpu->Bank[i].uPad[0]=uType;
	}
}

void SNCPUSA1BusBeginLine(void)
{
	Uint32 uType;
#if defined(__mips__)
    if (g_SA1DeferredCount) SA1TraceClearDeferred();
#endif
	g_SNCPU_SA1BusEventCount=0; g_SNCPU_SA1BusFinalized=0; g_SNCPU_SA1BusLazyHistory=FALSE;
    /* This bitset is written only when a BWRAM event raises its penalty
       row's high-water mark. Many ROM/I-RAM-only scanlines have no BWRAM
       traffic; do not touch that cache line on those scanlines. */
    if (g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_BWRAM]) {
        memset(g_SNCPU_SA1BusBWBits,0,sizeof(g_SNCPU_SA1BusBWBits));
    }
	/* The only writer is SNCPUSA1BusMark. The ASM side only reads these
	   rows. Clear every previously touched byte, including a BW-RAM
	   preceding tick, rather than all 24 KiB on every scanline. */
	for (uType=SNCPU_SA1_BUS_ROM; uType<=SNCPU_SA1_BUS_IRAM; uType++) {
		if (g_SNCPU_SA1BusDirtyEnd[uType]) {
			memset(g_SNCPU_SA1BusPenaltyUnits[uType],0,g_SNCPU_SA1BusDirtyEnd[uType]);
			g_SNCPU_SA1BusDirtyEnd[uType]=0;
		}
	}
}
void SNCPUSA1BusRecord(SNCpuT *pCpu, Uint32 uAddr, Uint32 uCyclesPerByte, Uint32 nBytes)
{
	Uint32 uEnd,uInfo,uType;
	if (!g_SNCPU_SA1BusTrackEnabled || pCpu!=g_SNCPU_SA1BusHostCpu || !nBytes) return;
	uAddr &= 0xFFFFFFu;
	uType=g_SNCPU_SA1HostBusPage[uAddr>>SNCPU_BANK_SHIFT];
	if (uType==SNCPU_SA1_BUS_MIX_HIGH)
		uType=((uAddr&0xF800u)==0x3000u)?SNCPU_SA1_BUS_IRAM:SNCPU_SA1_BUS_NONE;
	if (!uType) return;
	uEnd=(Uint32)SNCPUGetCounter(pCpu,SNCPU_COUNTER_LINE);
	uInfo=((uCyclesPerByte<SNCPU_CYCLE_SLOW)?(1u<<16):0) | ((nBytes&3u)<<17) | (uType<<19);
	SNCPUSA1BusAppendEvent(uEnd,uInfo);
}
void SNCPUSA1BusFinalize(Uint32 uMasterClock)
{
	Uint32 uCount=g_SNCPU_SA1BusEventCount;
    Uint32 i=g_SNCPU_SA1BusFinalized;
    if (i == uCount) return;
    const Uint32 initial=i;
    while (i<uCount) {
		Uint32 uInfo=g_SNCPU_SA1BusEventInfo[i];
		Uint32 uEnd=uInfo&0xFFFFu, nBytes=(uInfo>>17)&3u;
		Bool bFast=(uInfo&(1u<<16))?TRUE:FALSE;
		Uint32 uSpeed=bFast?SNCPU_CYCLE_FAST:SNCPU_CYCLE_SLOW, uDuration, uStart;
		Uint8 uType;
		if (uEnd>uMasterClock) break;
		uType=(Uint8)((uInfo>>19)&3u);
		/* A slow shared byte occupies four ticks, or five if its clock
		   is odd. The direct path covers both phases and bitset word
		   crossings while retaining stronger overlapping fast I-RAM. */
		if (nBytes==1 && !bFast && uEnd>=8 &&
		    uEnd<=2*SNCPU_SA1_BUS_TICK_MAX &&
		    (uType==SNCPU_SA1_BUS_ROM || uType==SNCPU_SA1_BUS_IRAM)) {
			const Uint32 first=(uEnd-8)>>1, last=(uEnd-1)>>1;
			const Uint32 end=last*SNCPU_CYCLE_FAST+1;
			Uint8 *p=g_SNCPU_SA1BusPenaltyUnits[uType]+first*SNCPU_CYCLE_FAST;
			if (end>g_SNCPU_SA1BusDirtyEnd[uType]) g_SNCPU_SA1BusDirtyEnd[uType]=end;
			if (uType==SNCPU_SA1_BUS_ROM) {
				p[0]=p[6]=p[12]=p[18]=SNCPU_CYCLE_FAST;
				if (uEnd&1) p[24]=SNCPU_CYCLE_FAST;
			} else {
				if (!p[0]) p[0]=SNCPU_CYCLE_FAST;
				if (!p[6]) p[6]=SNCPU_CYCLE_FAST;
				if (!p[12]) p[12]=SNCPU_CYCLE_FAST;
				if (!p[18]) p[18]=SNCPU_CYCLE_FAST;
				if ((uEnd&1) && !p[24]) p[24]=SNCPU_CYCLE_FAST;
			}
		} else if (uType==SNCPU_SA1_BUS_ROM && nBytes &&
		           uEnd>=uSpeed*nBytes && uEnd<=2*SNCPU_SA1_BUS_TICK_MAX) {
			/* Consecutive fetches at one speed are one continuous ROM
			   occupation. Mark a full byte's three/four ticks per iteration
			   rather than branching for every tick of a packed fetch. */
			const Uint32 first=(uEnd-uSpeed*nBytes)>>1;
			const Uint32 end=((uEnd-1)>>1)*SNCPU_CYCLE_FAST+1;
			Uint8 *p=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_ROM]+first*SNCPU_CYCLE_FAST;
			if (end>g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM])
				g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM]=end;
			if (bFast) {
				do {
					p[0]=p[6]=p[12]=SNCPU_CYCLE_FAST;
					p+=18;
				} while (--nBytes);
			} else {
				do {
					p[0]=p[6]=p[12]=p[18]=SNCPU_CYCLE_FAST;
					p+=24;
				} while (--nBytes);
			}
			if (uEnd&1) p[0]=SNCPU_CYCLE_FAST;
		} else if (uType && uEnd) {
			if (!nBytes) nBytes=1;
			uDuration=uSpeed*nBytes; uStart=(uEnd>=uDuration)?uEnd-uDuration:0;
			SNCPUSA1BusMark(uType,uStart>>1,(uEnd-1)>>1,bFast);
		}
		++i;
	}
	if (i != initial) g_SNCPU_SA1BusFinalized=i;
}
/* Re-materialize only on a discontinuous SA-1 clock change. Normal
   instruction/DMA cursors advance monotonically within one scanline, so
   finalized event history strictly behind the cursor is unobservable. */
void SNCPUSA1BusRebuildHistory(void)
{
    if (!g_SNCPU_SA1BusLazyHistory) return;
#if defined(__mips__)
    if (g_SA1DeferredCount) SA1TraceRestoreDeferred();
#endif
    const Uint32 count=g_SNCPU_SA1BusEventCount;
    const Uint32 done=g_SNCPU_SA1BusFinalized;
    g_SNCPU_SA1BusEventCount=done;g_SNCPU_SA1BusFinalized=0;
    SNCPUSA1BusFinalize(0xffffu);
    g_SNCPU_SA1BusEventCount=count;
    g_SNCPU_SA1BusLazyHistory=FALSE;
}
#if defined(__mips__)
/* This is a dynamically specialized, read-only block plan, not a general
   65C816 JIT. Four phases describe two potential load/test and branch pairs.
   Flags and branch outcomes are evaluated only once against unchanged I-RAM.
   The original per-byte bus horizons still govern execution. */
typedef struct {
    Uint32 pc;
    Uint16 value;
    Uint8 flags, next, ticks, bus, data;
    /* Immutable host-phase schedule, computed at admission. Keep the
       original 16-byte stride for the two small phase tables. */
    Uint8 cost, fetchCost, events;
} SA1PairedPhase;
typedef char SA1PairedPhaseStride[(sizeof(SA1PairedPhase)==16) ? 1 : -1];

static inline Int32 SA1PairedPhaseAt(const SA1PairedPhase *phase, Uint32 count, Uint32 pc)
{
    for (Uint32 i=0; i<count; ++i) if (phase[i].pc==pc) return (Int32)i;
    return -1;
}

static inline Uint32 SA1PairedWord(Uint32 addr, Uint32 bytes)
{
    const Uint32 lo=g_SNCPU_SA1IRAM[addr&0x7ffu];
    return lo | (bytes==2 ? (Uint32)g_SNCPU_SA1IRAM[(addr+1)&0x7ffu]<<8 : 0);
}

/* Mark only the preclassified ROM and I-RAM events emitted by our block.
   This is the same occupancy rule as SNCPUSA1BusFinalize. Materialize
   events only at an original advancing CPU micro-slice, never ahead
   of it: an instruction may overshoot a synchronization boundary. */
static inline void SA1PairedMark(Uint32 info, Uint32 *romEnd, Uint32 *iramEnd)
{
    const Uint32 end=info&0xffffu;
    const Uint32 bytes=(info>>17)&3u;
    const Uint32 fast=(info>>16)&1u;
    const Uint32 first=(end-(fast?6u:8u)*bytes)>>1;
    const Uint32 last=(end-1u)>>1;
    const Uint32 dirty=last*SNCPU_CYCLE_FAST+1u;
    Uint8 *p;
    if (((info>>19)&3u)==SNCPU_SA1_BUS_ROM) {
        if (dirty>*romEnd) *romEnd=dirty;
        p=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_ROM]+first*SNCPU_CYCLE_FAST;
        /* Grouped instruction fetches share one continuous ROM occupation. */
        for (Uint32 i=first; i<=last; ++i,p+=SNCPU_CYCLE_FAST) *p=SNCPU_CYCLE_FAST;
    } else {
        if (dirty>*iramEnd) *iramEnd=dirty;
        p=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_IRAM]+first*SNCPU_CYCLE_FAST;
        /* Only one byte per I-RAM event; preserve stronger overlapping
           fast-I-RAM contention just as the canonical finalizer does. */
        const Uint8 penalty=(Uint8)(fast?2*SNCPU_CYCLE_FAST:SNCPU_CYCLE_FAST);
        for (Uint32 i=first; i<=last; ++i,p+=SNCPU_CYCLE_FAST)
            if (*p<penalty) *p=penalty;
    }
}

/* A paired wait has a deterministic bus schedule while both CPUs only
   read. Cache a timeline of completed host instructions. A shorter
   scheduler budget can use a prefix of the same trace, and a longer
   encounter can teach the cache more of the loop. Guest memory, flags
   and open-bus values are always taken from the current invocation. */
#define SA1_TRACE_SLOTS 256u
#define SA1_TRACE_STEPS 64u
typedef struct {
    Uint32 timing[3];
    Uint32 phase;
    Uint16 host[2];
} SA1TraceKey;
typedef struct {
    Uint16 clock;
    Int16 endClock, deadline, saClock;
    Uint16 hmachine, smachine, ticksTotal, lastTicks, reads, wordReads;
    Uint16 slices, pollSlices, events, finalized, ops;
    Uint8 hi, si, tickRemainder;
} SA1TraceStep;
typedef struct {
    Uint16 steps, recordedSpan;
    Bool retained;
    Uint16 lastSpan, lastPrefix;
    SA1TraceStep step[SA1_TRACE_STEPS];
    Uint32 events[SNCPU_SA1_BUS_EVENT_MAX];
} SA1ScheduleTrace;
typedef struct {
    SA1TraceKey key;
    Uint32 hash;
} SA1TraceTag;
typedef struct {
    SA1TraceTag tags[SA1_TRACE_SLOTS];
    SA1ScheduleTrace traces[SA1_TRACE_SLOTS];
} SA1TraceCache;
static SA1TraceCache *g_SA1ScheduleTrace;
static Bool g_SA1TraceUnavailable;
static Uint32 g_SA1TraceHits, g_SA1TraceAttempts, g_SA1TraceBuilt, g_SA1TraceReads;

/* Finalized events that end before the SA-1 cursor can stay in the trace
   until the scanline ends. Their reserved journal indices still count
   toward capacity. Keep the trace immutable until all references expire. */
typedef struct {
    SA1ScheduleTrace *trace;
    Uint32 index, count, clock;
} SA1DeferredEvents;
static SA1DeferredEvents g_SA1DeferredEvents[16];

static void SA1TraceClearDeferred(void)
{
    for (Uint32 i=0; i<g_SA1DeferredCount; ++i)
        g_SA1DeferredEvents[i].trace->retained=FALSE;
    g_SA1DeferredCount=0;
}

static void SA1TraceRestoreDeferred(void)
{
    for (Uint32 i=0; i<g_SA1DeferredCount; ++i) {
        const SA1DeferredEvents *span=&g_SA1DeferredEvents[i];
        Uint32 *out=g_SNCPU_SA1BusEventInfo+span->index;
        for (Uint32 j=0; j<span->count; ++j)
            out[j]=span->trace->events[j]+span->clock;
    }
    SA1TraceClearDeferred();
}

static void SA1TraceRelease(void)
{
    g_SA1DeferredCount=0;
    free(g_SA1ScheduleTrace);g_SA1ScheduleTrace=NULL;g_SA1TraceUnavailable=FALSE;
    g_SA1TraceHits=g_SA1TraceAttempts=g_SA1TraceBuilt=g_SA1TraceReads=0;
}

void SNCPUSA1TraceStats(Uint32 *attempts,Uint32 *hits,Uint32 *built,Uint32 *reads)
{
    *attempts=g_SA1TraceAttempts; *hits=g_SA1TraceHits;
    *built=g_SA1TraceBuilt; *reads=g_SA1TraceReads;
    g_SA1TraceAttempts=g_SA1TraceHits=g_SA1TraceBuilt=g_SA1TraceReads=0;
}

static inline Uint32 SA1TraceEdge(const SA1PairedPhase *branch)
{
    /* Branches take two or three ticks and go to load 0, load 2,
       or the exit (0xff). Load edges are fixed. */
    return ((branch->next>>1)&3u)|((Uint32)(branch->ticks==3)<<2);
}

static inline Uint16 SA1TraceHostShape(const SNCPUSA1HostPollPair *pair)
{
    /* Admission verifies that the bus prefixes agree with these speeds.
       Replay reads the current values and flags from the phase plan. */
    return (Uint16)(pair->loadBytes|((Uint32)pair->dataBytes<<3)|
        ((Uint32)(pair->fetchSpeed==6)<<5)|((Uint32)(pair->dataSpeed==6)<<6)|
        ((Uint32)(pair->romPrefix!=0)<<7)|((Uint32)(pair->bitTest!=0)<<8));
}
static Uint32 SA1TraceHash(const SA1TraceKey *key)
{
    Uint32 hash=0x9e3779b9u;
    /* Mix the timing first; nearby horizons should not share a slot. */
    for (unsigned i=0;i<3;++i) hash=((hash<<5)|(hash>>27))^key->timing[i];
    hash=((hash<<5)|(hash>>27))^key->phase;
    hash=((hash<<5)|(hash>>27))^(key->host[0]|((Uint32)key->host[1]<<16));
    hash^=hash>>16; hash*=0x7feb352du; hash^=hash>>15;
    return hash?hash:1;
}
static SA1ScheduleTrace *SA1TraceLookup(const SA1TraceKey *key, Bool *matched)
{
    *matched=FALSE;
    if (!g_SA1ScheduleTrace) {
        /* Avoid a large permanent allocation for ordinary cartridges. */
        if (g_SA1TraceUnavailable) return NULL;
        g_SA1ScheduleTrace=(SA1TraceCache *)calloc(1,sizeof(SA1TraceCache));
        if (!g_SA1ScheduleTrace) { g_SA1TraceUnavailable=TRUE; return NULL; }
    }
    const Uint32 hash=SA1TraceHash(key);
    const Uint32 first=hash&(SA1_TRACE_SLOTS-1u);
    const Uint32 second=first^(SA1_TRACE_SLOTS/2u);
    SA1TraceTag *tags=g_SA1ScheduleTrace->tags;
    SA1ScheduleTrace *traces=g_SA1ScheduleTrace->traces;
    if (tags[first].hash==hash && !memcmp(&tags[first].key,key,sizeof(*key))) {
        *matched=TRUE;
        return &traces[first];
    }
    if (tags[second].hash==hash && !memcmp(&tags[second].key,key,sizeof(*key))) {
        *matched=TRUE;
        return &traces[second];
    }
    /* A replacement must not invalidate a journal span in this line. */
    Uint32 index=!traces[first].steps?first:
        (!traces[second].steps?second:((hash>>8)&1u?first:second));
    if (traces[index].retained) {
        index^=SA1_TRACE_SLOTS/2u;
        if (traces[index].retained) return NULL;
    }
    tags[index].key=*key;
    tags[index].hash=hash;
    SA1ScheduleTrace *slot=&traces[index];
    slot->steps=slot->recordedSpan=slot->lastSpan=slot->lastPrefix=0;
    return slot;
}

typedef struct {
    Uint32 clock,endClock,tickRemainder,saClock,deadline,hmachine,smachine,ticksTotal,lastTicks,reads,wordReads,syncs,slices,pollSlices,events,finalized,romEnd,iramEnd,hp,sp,ha,hb,sb,hi,si;
} SA1PairedState;

/* Both the host clock and event count increase along the timeline.
   Select the last whole instruction that fits both live budgets. */
static const SA1TraceStep *SA1TracePrefix(SA1ScheduleTrace *trace,
    Uint32 span, Uint32 capacity)
{
    const Uint32 cached=trace->lastPrefix;
    if (trace->lastSpan==span && cached && trace->step[cached-1u].events<=capacity)
        return &trace->step[cached-1u];

    Uint32 first=0, end=trace->steps;
    while (first<end) {
        const Uint32 middle=first+(end-first)/2u;
        const SA1TraceStep *step=&trace->step[middle];
        if (step->clock<=span && step->events<=capacity) first=middle+1u;
        else end=middle;
    }
    /* Memoize a span only when the event limit did not shorten it. */
    if (first && (first==trace->steps || trace->step[first].clock>span)) {
        trace->lastSpan=(Uint16)span;
        trace->lastPrefix=(Uint16)first;
    }
    return first?&trace->step[first-1u]:NULL;
}

static void SA1TraceReplay(SA1PairedState *st, SA1ScheduleTrace *trace,
    const SA1TraceStep *step, const SA1PairedPhase *hostPhase,
    const SA1PairedPhase *saPhase, const SNCPUSA1HostPollPair *pairs)
{
    const Uint32 clock=st->clock, origin=clock*3u;
    Uint32 *out=g_SNCPU_SA1BusEventInfo+st->events;

    st->clock=clock+step->clock;
    st->endClock=(Uint32)((Int32)clock+step->endClock);
    st->deadline=(Uint32)((Int32)origin+step->deadline);
    st->saClock=(Uint32)((Int32)origin+step->saClock);
    st->tickRemainder=step->tickRemainder;
    /* Only events intersecting the SA-1 cursor can affect future
       execution. A clock reset can still recover every older event. */
    const Uint32 cutoff=(st->saClock/SNCPU_CYCLE_FAST)*2u;
    Uint32 tail=step->finalized;
    while (tail && (trace->events[tail-1u]&0xffffu)+clock>cutoff) --tail;
    Uint32 copyStart=0;
    if (tail>=8u && g_SA1DeferredCount<sizeof(g_SA1DeferredEvents)/sizeof(g_SA1DeferredEvents[0])) {
        /* Keep the last finalized event available if the next burst
           inspects the journal's most recent timestamp. */
        copyStart=tail-1u;
        g_SA1DeferredEvents[g_SA1DeferredCount++]=(SA1DeferredEvents){trace,st->events,copyStart,clock};
        trace->retained=TRUE;
    }
    for (Uint32 i=copyStart; i<step->events; ++i) out[i]=trace->events[i]+clock;
    for (Uint32 i=tail; i<step->finalized; ++i)
        SA1PairedMark(out[i],&st->romEnd,&st->iramEnd);
    if (tail) g_SNCPU_SA1BusLazyHistory=TRUE;
    st->events+=step->events;
    st->finalized+=step->finalized;

    const Uint32 hl=(step->ops>>4)&15u, sl=(step->ops>>12)&15u;
    const Uint32 hlast=step->ops&15u, slast=(step->ops>>8)&15u;
    if (hl<4u) {
        const SA1PairedPhase *phase=&hostPhase[hl];
        const SNCPUSA1HostPollPair *pair=&pairs[hl>>1];
        if (pair->bitTest)
            st->hp=(st->hp&~(SNCPU_FLAG_N|SNCPU_FLAG_V|SNCPU_FLAG_Z))|phase->flags;
        else {
            st->hp=(st->hp&~(SNCPU_FLAG_N|SNCPU_FLAG_Z))|phase->flags;
            st->ha=pair->dataBytes==2?phase->value:((st->ha&0xff00u)|phase->value);
        }
    }
    if (sl<4u) st->sp=(st->sp&~(SNCPU_FLAG_N|SNCPU_FLAG_V|SNCPU_FLAG_Z))|saPhase[sl].flags;
    if (hlast<4u) st->hb=hostPhase[hlast].bus;
    if (slast<4u) st->sb=saPhase[slast].bus;
    st->hi=step->hi;
    st->si=step->si;
    st->hmachine+=step->hmachine;
    st->smachine+=step->smachine;
    st->ticksTotal+=step->ticksTotal;
    if (step->reads) st->lastTicks=step->lastTicks;
    st->reads+=step->reads;
    st->wordReads+=step->wordReads;
    st->syncs+=step->reads;
    st->slices+=step->slices;
    st->pollSlices+=step->pollSlices;
    ++g_SA1TraceHits;
    g_SA1TraceReads+=step->reads;
}

/* Keep the real scheduler separate from cold trace lookup and allocation.
   The inner interpreter keeps just the two contexts and bus cursors live. */
static inline __attribute__((always_inline)) void SA1PairedRunImpl(SA1PairedState *st,
    const SA1PairedPhase *hostPhase,const SA1PairedPhase *saPhase,
    const SNCPUSA1HostPollPair *pairs,Uint32 limit,Uint32 lineLimit,
    Bool warmup,SA1ScheduleTrace *record)
{
    Uint32 clock=st->clock;
    Uint32 endClock=st->endClock;
    Uint32 tickRemainder=st->tickRemainder;
    Uint32 saClock=st->saClock;
    Uint32 deadline=st->deadline;
    Uint32 hmachine=st->hmachine;
    Uint32 smachine=st->smachine;
    Uint32 ticksTotal=st->ticksTotal;
    Uint32 lastTicks=st->lastTicks;
    Uint32 reads=st->reads;
    Uint32 wordReads=st->wordReads;
    Uint32 syncs=st->syncs;
    Uint32 slices=st->slices;
    Uint32 pollSlices=st->pollSlices;
    Uint32 events=st->events;
    Uint32 finalized=st->finalized;
    Uint32 romEnd=st->romEnd;
    Uint32 iramEnd=st->iramEnd;
    Uint32 hp=st->hp;
    Uint32 sp=st->sp;
    Uint32 ha=st->ha;
    Uint32 hb=st->hb;
    Uint32 sb=st->sb;
    Uint32 traceOps=0xffffu;
    Uint32 hi=st->hi;
    Uint32 si=st->si;
    const Uint32 prior=events;
    const Uint8 *rom=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_ROM];
    const Uint8 *iram=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_IRAM];
    while (clock<limit) {
        const SA1PairedPhase *h=&hostPhase[hi];
        const SNCPUSA1HostPollPair *p=&pairs[(Uint32)hi>>1];
        const Uint32 cost=h->cost;
        const Uint32 needed=h->events;
        if (cost>limit-clock || cost>lineLimit-clock ||
            needed>SNCPU_SA1_BUS_EVENT_MAX-events ||
            /* Conservative upper bound including final SA-1 instruction. */
            deadline+((clock+cost-endClock+tickRemainder)>>1)*SNCPU_CYCLE_FAST>SNCPU_SA1_BUS_UNIT_MAX-96u)
            break;
        if (h->data) {
            clock+=h->fetchCost;
            if (p->romPrefix) g_SNCPU_SA1BusEventInfo[events++]=
                clock|p->romPrefix|((Uint32)p->loadBytes<<17);
            for (Uint32 byte=0; byte<p->dataBytes; ++byte) {
                clock+=p->dataSpeed;
                g_SNCPU_SA1BusEventInfo[events++]=clock|p->iramPrefix;
                const Uint32 total=clock-endClock+tickRemainder;
                lastTicks=total>>1; tickRemainder=total&1;
                endClock=clock; ++syncs; ++reads;
                if (p->bitTest) ++wordReads;
                if (lastTicks) {
                    ++slices; ticksTotal+=lastTicks;
                    deadline+=lastTicks*SNCPU_CYCLE_FAST;
                }
                if (lastTicks && saClock<deadline) {
                    /* The first active micro-slice may still have events
                       from the general CPU interpreter or DMA. Finish that
                       prefix through its canonical decoder. Subsequent
                       events belong exclusively to this read-only block. */
                    if (finalized<prior) {
                        g_SNCPU_SA1BusEventCount=events;
                        g_SNCPU_SA1BusFinalized=finalized;
                        g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM]=romEnd;
                        g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_IRAM]=iramEnd;
                        SNCPUSA1BusFinalize(clock);
                        finalized=g_SNCPU_SA1BusFinalized;
                        romEnd=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM];
                        iramEnd=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_IRAM];
                    } else {
                        while (finalized<events)
                            SA1PairedMark(g_SNCPU_SA1BusEventInfo[finalized++],&romEnd,&iramEnd);
                    }
                    ++pollSlices;
                    do {
                        const SA1PairedPhase *q=&saPhase[si];
                        /* Each opcode/operand and I-RAM byte uses the
                           original exact penalty row at its actual clock. */
                        saClock+=SNCPU_CYCLE_FAST+rom[saClock];
                        saClock+=SNCPU_CYCLE_FAST+rom[saClock];
                        if (q->data) {
                            saClock+=SNCPU_CYCLE_FAST+rom[saClock];
                            saClock+=SNCPU_CYCLE_FAST+iram[saClock];
                            saClock+=SNCPU_CYCLE_FAST+iram[saClock];
                            sp=(sp&~(SNCPU_FLAG_N|SNCPU_FLAG_V|SNCPU_FLAG_Z))|q->flags;
                        } else if (q->ticks==3) saClock+=SNCPU_CYCLE_FAST;
                        if (record) {
                            traceOps=(traceOps&~0xf00u)|((Uint32)si<<8);
                            if (q->data) traceOps=(traceOps&~0xf000u)|((Uint32)si<<12);
                        }
                        smachine+=q->ticks; sb=q->bus; si=q->next;
                    } while (saClock<deadline);
                }
            }
            if (p->bitTest)
                hp=(hp&~(SNCPU_FLAG_N|SNCPU_FLAG_V|SNCPU_FLAG_Z))|h->flags;
            else {
                hp=(hp&~(SNCPU_FLAG_N|SNCPU_FLAG_Z))|h->flags;
                ha=p->dataBytes==2?h->value:((ha&0xff00u)|h->value);
            }
        } else {
            if (p->romPrefix) g_SNCPU_SA1BusEventInfo[events++]=
                (clock+h->fetchCost)|p->romPrefix|(2u<<17);
            clock+=cost;
        }
        const Uint32 lastHost=hi;
        hmachine+=h->ticks; hb=h->bus; hi=h->next;
        if (record) {
            traceOps=(traceOps&~0xfu)|lastHost;
            if (h->data) traceOps=(traceOps&~0xf0u)|(lastHost<<4);
            const Int32 origin=(Int32)(st->clock*3u);
            SA1TraceStep *step=&record->step[record->steps++];
            step->clock=(Uint16)(clock-st->clock);
            step->endClock=(Int16)((Int32)endClock-(Int32)st->clock);
            step->deadline=(Int16)((Int32)deadline-origin);
            step->saClock=(Int16)((Int32)saClock-origin);
            step->hmachine=(Uint16)(hmachine-st->hmachine);
            step->smachine=(Uint16)(smachine-st->smachine);
            step->ticksTotal=(Uint16)(ticksTotal-st->ticksTotal);
            step->lastTicks=(Uint16)lastTicks;
            step->reads=(Uint16)(reads-st->reads);
            step->wordReads=(Uint16)(wordReads-st->wordReads);
            step->slices=(Uint16)(slices-st->slices);
            step->pollSlices=(Uint16)(pollSlices-st->pollSlices);
            step->events=(Uint16)(events-st->events);
            step->finalized=(Uint16)(finalized-st->finalized);
            step->ops=(Uint16)traceOps;
            step->hi=(Uint8)hi;
            step->si=(Uint8)si;
            step->tickRemainder=(Uint8)tickRemainder;
            if (record->steps==SA1_TRACE_STEPS) break;
        }
        if (warmup && !(clock&1u) && finalized==events &&
            romEnd<=clock*3u && iramEnd<=clock*3u &&
            romEnd<=saClock && iramEnd<=saClock)
            break;
    }
    if (record) {
        record->recordedSpan=(Uint16)(limit-st->clock);
        for (Uint32 i=st->events; i<events; ++i)
            record->events[i-st->events]=g_SNCPU_SA1BusEventInfo[i]-st->clock;
        if (record->steps) ++g_SA1TraceBuilt;
    }
    st->clock=clock;
    st->endClock=endClock;
    st->tickRemainder=tickRemainder;
    st->saClock=saClock;
    st->deadline=deadline;
    st->hmachine=hmachine;
    st->smachine=smachine;
    st->ticksTotal=ticksTotal;
    st->lastTicks=lastTicks;
    st->reads=reads;
    st->wordReads=wordReads;
    st->syncs=syncs;
    st->slices=slices;
    st->pollSlices=pollSlices;
    st->events=events;
    st->finalized=finalized;
    st->romEnd=romEnd;
    st->iramEnd=iramEnd;
    st->hp=hp;
    st->sp=sp;
    st->ha=ha;
    st->hb=hb;
    st->sb=sb;
    st->hi=hi;
    st->si=si;
}

/* Keep recording and warmup out of the common executor. */
#define SA1_RUN_WRAPPER(name,warm) \
static __attribute__((noinline)) void name(SA1PairedState *st, \
    const SA1PairedPhase *hostPhase,const SA1PairedPhase *saPhase, \
    const SNCPUSA1HostPollPair *pairs,Uint32 limit,Uint32 lineLimit) \
{ SA1PairedRunImpl(st,hostPhase,saPhase,pairs,limit,lineLimit,warm,NULL); }
SA1_RUN_WRAPPER(SA1PairedRunNormal,FALSE)
SA1_RUN_WRAPPER(SA1PairedRunWarm,TRUE)
#undef SA1_RUN_WRAPPER

static __attribute__((noinline)) void SA1PairedRunRecord(SA1PairedState *st,
    const SA1PairedPhase *hostPhase,const SA1PairedPhase *saPhase,
    const SNCPUSA1HostPollPair *pairs,Uint32 limit,Uint32 lineLimit,
    SA1ScheduleTrace *record)
{
    record->steps=record->lastPrefix=0;
    SA1PairedRunImpl(st,hostPhase,saPhase,pairs,limit,lineLimit,FALSE,record);
}

/* Build a closed I-RAM wait from the existing immutable decode. A
   move cannot modify I-RAM, so load flags and outgoing branch edges
   are fixed for the duration of the copy. */
static Int32 SA1BuildPairedWait(const SNCpuT *sa1,
    const SNCPUSA1WordPollCache *cache, SA1PairedPhase *phase)
{
    const Uint32 pc=sa1->Regs.rPC;
    const Uint32 p=sa1->Regs.rP;
    const Uint32 width=(p&SNCPU_FLAG_M)?1u:2u;
    const Uint32 count=cache->count*2u;
    if (!cache->mapping || !cache->count || cache->count>2 ||
        cache->db!=sa1->Regs.rDB || cache->dataBytes!=width ||
        (cache->loadsAccumulator ? cache->count!=1 : width!=2))
        return -1;
    const SNCpuBankT *bank=&sa1->Bank[pc>>SNCPU_BANK_SHIFT];
    if (bank->pMem!=cache->mapping || bank->bRAM || bank->uBankCycle!=SNCPU_CYCLE_FAST)
        return -1;
    for (Uint32 i=0; i<cache->count; ++i) {
        const SNCPUSA1WordPollPair *pair=&cache->pair[i];
        SA1PairedPhase *load=&phase[2u*i], *branch=load+1;
        const Uint32 value=SA1PairedWord(pair->addr,width);
        const Uint32 high=width==2?value>>8:value;
        load->pc=cache->start+5u*i;
        load->value=value;
        load->flags=cache->loadsAccumulator ?
            (high&SNCPU_FLAG_N)|(value?0:SNCPU_FLAG_Z) :
            (high&(SNCPU_FLAG_N|SNCPU_FLAG_V))|((value&sa1->Regs.rA.w)?0:SNCPU_FLAG_Z);
        load->next=(Uint8)(2u*i+1u);
        load->ticks=(Uint8)(3u+width);
        load->bus=(Uint8)high;
        load->data=1;
        branch->pc=load->pc+3u;
        branch->bus=pair->rel;
        const Bool taken=(load->flags&pair->mask)==pair->want;
        const Uint32 target=taken?pair->target:load->pc+5u;
        branch->ticks=(Uint8)(2u+taken);
        branch->next=target==cache->start?0:(cache->count==2&&target==cache->start+5u?2:0xff);
    }
    const Int32 index=SA1PairedPhaseAt(phase,count,pc);
    if (index<0) return -1;
    if (index&1) {
        const SNCPUSA1WordPollPair *pair=&cache->pair[(Uint32)index>>1];
        if (((p&pair->mask)==pair->want)!=((phase[index-1].flags&pair->mask)==pair->want))
            return -1;
    }
    Uint32 seen=0, check=(Uint32)index;
    while (!(seen&(1u<<check))) {
        seen|=1u<<check;
        check=phase[check].next;
        if (check>=count) return -1;
    }
    return index;
}

Bool SNCPUSA1ExecutePairedBWMove(SNCpuT *sa1, const SNCPUSA1WordPollCache *cache,
    Uint32 count, Uint32 firstRead, Uint32 previousClock, Uint32 period,
    Uint32 remainder, Uint32 sourceClocks, Uint32 romEvent, Uint32 readEvent,
    SNCPUSA1PairedResult *out)
{
    const Int32 now=SNCPUGetCounter(sa1,SNCPU_COUNTER_LINE);
    const Int32 base=sa1->Counter[SNCPU_COUNTER_LINE];
    Uint32 events=g_SNCPU_SA1BusEventCount, marked=g_SNCPU_SA1BusFinalized;
    if (events>SNCPU_SA1_BUS_EVENT_MAX || marked>events || now<0 || base<0 ||
        sa1->Cycles>0 || sa1->nAbortCycles || sa1->uSignal || sa1->Regs.rE ||
        !g_SNCPU_SA1IRAM || !g_SNCPU_SA1BusTrackEnabled || remainder>1u ||
        ((sa1->Regs.rP&SNCPU_FLAG_X) && ((sa1->Regs.rX.w|sa1->Regs.rY.w)&0xff00u)))
        return FALSE;
    const Uint32 room=(SNCPU_SA1_BUS_EVENT_MAX-events)/2u;
    if (count>room) count=room;
    if (count<3u ||
        (Uint32)base+((firstRead+(count-1u)*period-previousClock+remainder)>>1)*
        SNCPU_CYCLE_FAST>SNCPU_SA1_BUS_UNIT_MAX-96u) return FALSE;
    for (Uint32 i=marked; i<events; ++i) {
        const Uint32 info=g_SNCPU_SA1BusEventInfo[i];
        const Uint32 end=info&0xffffu, bytes=(info>>17)&3u;
        const Uint32 speed=(info&(1u<<16))?6u:8u;
        if (!bytes || end<speed*bytes || end>firstRead-sourceClocks ||
            (i>marked && end<(g_SNCPU_SA1BusEventInfo[i-1u]&0xffffu))) return FALSE;
    }

    SA1PairedPhase phase[4]={0};
    Int32 si=SA1BuildPairedWait(sa1,cache,phase);
    if (si<0) return FALSE;
    const Uint32 width=cache->dataBytes;
    const Uint32 flagMask=SNCPU_FLAG_N|SNCPU_FLAG_Z|
        (cache->loadsAccumulator?0u:SNCPU_FLAG_V);
    const Uint8 *rom=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_ROM];
    const Uint8 *iram=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_IRAM];
    Uint32 romEnd=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM];
    Uint32 iramEnd=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_IRAM];
    Uint32 clock=firstRead, last=previousClock, saClock=(Uint32)now, deadline=(Uint32)base;
    Uint32 totalTicks=0, lastTicks=0, slices=0, active=0, retired=0;
    Uint32 p=sa1->Regs.rP, bus=sa1->uOpenBus, a=sa1->Regs.rA.w;
    const Uint32 originalMarked=marked;
    Bool canRepeat=!(period&1u) && count>=8u;
    Uint32 first=0, repeatLead=0, repeatRetired=0, repeatActive=0;
    Uint32 repeatP=0, repeatA=0, repeatBus=0;
    Int32 repeatPhase=-1;
    for (Uint32 i=0; i<count; ++i,clock+=period) {
        g_SNCPU_SA1BusEventInfo[events++]=romEvent|(clock-sourceClocks);
        g_SNCPU_SA1BusEventInfo[events++]=readEvent|clock;
        const Uint32 total=clock-last+remainder;
        lastTicks=total>>1;
        remainder=total&1u;
        last=clock;
        if (!lastTicks) continue;
        ++slices;
        totalTicks+=lastTicks;
        deadline+=lastTicks*SNCPU_CYCLE_FAST;
        if (saClock>=deadline) continue;
        ++active;
        const Uint32 cutoff=(saClock/SNCPU_CYCLE_FAST)*2u;
        while (marked<events) {
            const Uint32 info=g_SNCPU_SA1BusEventInfo[marked++];
            if ((info&0xffffu)<=cutoff) {
                g_SNCPU_SA1BusLazyHistory=TRUE;
                continue;
            }
            const Uint32 type=(info>>19)&3u;
            if (type==SNCPU_SA1_BUS_ROM || type==SNCPU_SA1_BUS_IRAM)
                SA1PairedMark(info,&romEnd,&iramEnd);
        }
        do {
            const SA1PairedPhase *q=&phase[si];
            saClock+=SNCPU_CYCLE_FAST+rom[saClock];
            saClock+=SNCPU_CYCLE_FAST+rom[saClock];
            if (q->data) {
                saClock+=SNCPU_CYCLE_FAST+rom[saClock];
                saClock+=SNCPU_CYCLE_FAST+iram[saClock];
                if (width==2) saClock+=SNCPU_CYCLE_FAST+iram[saClock];
                p=(p&~flagMask)|q->flags;
                if (cache->loadsAccumulator)
                    a=width==2 ? q->value : (a&0xff00u)|q->value;
            } else if (q->ticks==3) saClock+=SNCPU_CYCLE_FAST;
            retired+=q->ticks;
            bus=q->bus;
            si=q->next;
        } while (saClock<deadline);

        if (canRepeat && romEnd<=saClock && iramEnd<=saClock && i+2u<count) {
            /* No previous fetch can contend again. Once the same wait
               state recurs, an even host period repeats the bus schedule
               with both clocks shifted by the same amount. */
            const Uint32 lead=saClock-deadline;
            if (repeatPhase<0) {
                repeatPhase=si;
                repeatLead=lead;
                repeatP=p;
                repeatA=a;
                repeatBus=bus;
                repeatRetired=retired;
                repeatActive=active;
                first=i;
            } else if (si==repeatPhase && lead==repeatLead && p==repeatP &&
                       a==repeatA && bus==repeatBus) {
                const Uint32 length=i-first;
                const Uint32 repeats=(count-1u-i)/length;
                const Uint32 skipped=repeats*length;
                canRepeat=FALSE;
                if (!skipped) continue;

                /* Preserve the full history for a discontinuous clock
                   change. All skipped ROM events finish behind the new
                   cursor. The exit still materializes live BW-RAM rows. */
                for (Uint32 j=0; j<skipped; ++j) {
                    clock+=period;
                    g_SNCPU_SA1BusEventInfo[events++]=romEvent|(clock-sourceClocks);
                    g_SNCPU_SA1BusEventInfo[events++]=readEvent|clock;
                }
                marked=events;
                g_SNCPU_SA1BusLazyHistory=TRUE;
                i+=skipped;
                last=clock;
                lastTicks=period>>1;
                totalTicks+=skipped*lastTicks;
                deadline+=skipped*lastTicks*SNCPU_CYCLE_FAST;
                saClock+=skipped*lastTicks*SNCPU_CYCLE_FAST;
                slices+=skipped;
                retired+=repeats*(retired-repeatRetired);
                active+=repeats*(active-repeatActive);
            }
        }
    }

    /* No instruction in the paired wait uses BW-RAM. Materialize any
       BW-RAM occupancy that the next slice can still see. Keep earlier
       events in the journal for a discontinuous SA-1 clock change. */
    const Uint32 cutoff=(saClock/SNCPU_CYCLE_FAST)*2u;
    for (Uint32 i=marked; i>originalMarked;) {
        const Uint32 info=g_SNCPU_SA1BusEventInfo[--i];
        const Uint32 end=info&0xffffu;
        if (end<=cutoff) {
            g_SNCPU_SA1BusLazyHistory=TRUE;
            break;
        }
        if (((info>>19)&3u)==SNCPU_SA1_BUS_BWRAM) {
            const Bool fast=(info&(1u<<16))!=0;
            const Uint32 duration=(fast?6u:8u)*((info>>17)&3u);
            SNCPUSA1BusMark(SNCPU_SA1_BUS_BWRAM,(end-duration)>>1,(end-1u)>>1,fast);
        }
    }
    SNCPUAddCycles(sa1,(Int32)(totalTicks*SNCPU_CYCLE_FAST));
    sa1->Cycles-=(Int32)(saClock-(Uint32)now);
    sa1->Regs.rPC=phase[si].pc;
    sa1->Regs.rP=(Uint8)p;
    sa1->Regs.rA.w=(Uint16)a;
    sa1->uOpenBus=(Uint8)bus;
    sa1->uCpuCycleCount+=retired;
    g_SNCPU_SA1BusEventCount=events;
    g_SNCPU_SA1BusFinalized=marked;
    g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM]=romEnd;
    g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_IRAM]=iramEnd;
    g_SNCPU_SA1BusConflictTicks+=(saClock-(Uint32)now-retired*SNCPU_CYCLE_FAST)/SNCPU_CYCLE_FAST;
    out->endClock=last;
    out->masterTicks=totalTicks;
    out->lastTicks=lastTicks;
    out->slices=slices;
    out->retired=retired;
    out->pollSlices=active;
    out->reads=count;
    return TRUE;
}

Bool SNCPUSA1ExecutePairedPoll(SNCpuT *host, SNCpuT *sa1,
    const SNCPUSA1WordPollCache *cache, const SNCPUSA1HostPollPair *pairs,
    Uint32 count, Uint32 initialClock, Uint32 remainder, Uint32 lineLimit,
    SNCPUSA1PairedResult *result)
{
    SA1PairedPhase hostPhase[4]={0}, saPhase[4]={0};
    const Uint32 hcount=count*2u;
    Uint32 hpc=host->Regs.rPC, spc=sa1->Regs.rPC;
    Uint32 hp=host->Regs.rP, sp=sa1->Regs.rP, ha=host->Regs.rA.w;
    Uint32 hb=host->uOpenBus, sb=sa1->uOpenBus;
    const Int32 hostNow=SNCPUGetCounter(host,SNCPU_COUNTER_LINE);
    const Int32 saNow=SNCPUGetCounter(sa1,SNCPU_COUNTER_LINE);
    const Int32 saDeadline=sa1->Counter[SNCPU_COUNTER_LINE];
    if (!count || count>2 || !cache->count || cache->count>2 ||
        !cache->mapping || cache->loadsAccumulator || hostNow<0 || saNow<0 || saDeadline<0 ||
        (Uint32)hostNow<initialClock || (Uint32)hostNow>=lineLimit ||
        (Uint32)saNow>SNCPU_SA1_BUS_UNIT_MAX-96u || sa1->Cycles>0 ||
        !g_SNCPU_SA1IRAM || host->Cycles<=0 || host->nAbortCycles ||
        sa1->nAbortCycles || host->uSignal || sa1->uSignal ||
        host->Regs.rE || sa1->Regs.rE || (sp&SNCPU_FLAG_M) ||
        cache->db!=sa1->Regs.rDB || !g_SNCPU_SA1BusTrackEnabled ||
        g_SNCPU_SA1BusHostCpu!=host ||
        remainder>1u || ((hp&SNCPU_FLAG_X) && ((host->Regs.rX.w|host->Regs.rY.w)&0xff00u)) ||
        ((sp&SNCPU_FLAG_X) && ((sa1->Regs.rX.w|sa1->Regs.rY.w)&0xff00u)))
        return FALSE;
    const SNCpuBankT *bank=&sa1->Bank[spc>>SNCPU_BANK_SHIFT];
    if (bank->pMem!=cache->mapping || bank->bRAM || bank->uBankCycle!=SNCPU_CYCLE_FAST)
        return FALSE;
    /* Only a reachable, closed I-RAM wait can share this schedule. */
    Int32 si=SA1BuildPairedWait(sa1,cache,saPhase);
    if (si<0) return FALSE;
    Uint32 seen, check;
    for (Uint32 i=0; i<count; ++i) {
        const SNCPUSA1HostPollPair *p=&pairs[i];
        SA1PairedPhase *load=&hostPhase[i*2], *br=load+1;
        const Uint32 romPrefix=(SNCPU_SA1_BUS_ROM<<19)|((Uint32)(p->fetchSpeed==6)<<16);
        const Uint32 iramPrefix=(SNCPU_SA1_BUS_IRAM<<19)|(1u<<17)|((Uint32)(p->dataSpeed==6)<<16);
        if (p->loadBytes<2 || p->loadBytes>4 ||
            (p->romPrefix && (p->loadBytes>3 || p->romPrefix!=romPrefix)) ||
            p->iramPrefix!=iramPrefix ||
            (p->dataBytes!=1 && p->dataBytes!=2) ||
            (p->fetchSpeed!=6 && p->fetchSpeed!=8) ||
            (p->dataSpeed!=6 && p->dataSpeed!=8) ||
            (p->addr&0x40f800u)!=0x003000u ||
            (p->dataBytes==2 && (p->addr&0x7ffu)==0x7ffu))
            return FALSE;
        const Uint32 value=SA1PairedWord(p->addr,p->dataBytes);
        const Uint32 hi=p->dataBytes==2?value>>8:value;
        load->pc=p->pc; load->value=value; load->bus=(Uint8)hi;
        load->flags=p->bitTest?((hi&(SNCPU_FLAG_N|SNCPU_FLAG_V))|
                    ((value&ha)?0:SNCPU_FLAG_Z)):
                    ((hi&SNCPU_FLAG_N)|(value?0:SNCPU_FLAG_Z));
        load->next=(Uint8)(i*2+1); load->ticks=(Uint8)(p->loadBytes+p->dataBytes);
        load->data=1;
        br->pc=p->pc+p->loadBytes; br->bus=p->rel;
        const Bool taken=(load->flags&p->mask)==p->want;
        const Uint32 dest=taken?p->target:br->pc+2;
        br->ticks=(Uint8)(2+(taken?1:0));
        br->next=dest==pairs[0].pc?0:(count==2&&dest==pairs[1].pc?2:0xff);
        /* All operands have been validated above. The largest host
           phase is four slow fetches plus two slow data bytes (48).
           Branch event timestamps use fetchCost, not the taken penalty. */
        load->fetchCost=(Uint8)(p->loadBytes*p->fetchSpeed);
        load->cost=(Uint8)(load->fetchCost+p->dataBytes*p->dataSpeed);
        load->events=(Uint8)((p->romPrefix?1u:0u)+p->dataBytes);
        br->fetchCost=(Uint8)(2u*p->fetchSpeed);
        br->cost=(Uint8)(br->fetchCost+(taken?SNCPU_CYCLE_FAST:0));
        br->events=(Uint8)(p->romPrefix?1u:0u);
    }
    /* All three callers use a uniform instruction kind and accumulator
       width. For a future mixed plan keep executing its original schedule
       rather than reconstructing A from only the last load. */
    const Bool uniformHost=count==1 ||
        (pairs[0].bitTest==pairs[1].bitTest && pairs[0].dataBytes==pairs[1].dataBytes);
    Int32 hi=SA1PairedPhaseAt(hostPhase,hcount,hpc);
    if (hi<0) return FALSE;
    if (hi&1) {
        const SNCPUSA1HostPollPair *p=&pairs[(Uint32)hi>>1];
        if (((hp&p->mask)==p->want)!=((hostPhase[hi-1].flags&p->mask)==p->want))
            return FALSE;
    }
    seen=0; check=(Uint32)hi;
    while (!(seen&(1u<<check))) {
        seen|=1u<<check;
        check=hostPhase[check].next;
        if (check>=hcount) return FALSE;
    }

    SA1PairedState st={0};
    st.clock=(Uint32)hostNow;st.endClock=initialClock;st.tickRemainder=remainder;
    st.saClock=(Uint32)saNow;st.deadline=(Uint32)saDeadline;
    st.events=g_SNCPU_SA1BusEventCount;st.finalized=g_SNCPU_SA1BusFinalized;
    if (st.events>SNCPU_SA1_BUS_EVENT_MAX || st.finalized>st.events) return FALSE;
    st.romEnd=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM];
    st.iramEnd=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_IRAM];
    st.hp=hp;st.sp=sp;st.ha=ha;st.hb=hb;st.sb=sb;
    st.hi=(Uint32)hi;st.si=(Uint32)si;
    const Uint32 limit=st.clock+(Uint32)host->Cycles;
    const Bool canTrace=uniformHost && limit<=lineLimit && limit-st.clock>=128u &&
        st.deadline+((limit-st.endClock+st.tickRemainder)>>1)*SNCPU_CYCLE_FAST<=SNCPU_SA1_BUS_UNIT_MAX-96u;
    if (canTrace) {
        /* Drain a preexisting non-trace event prefix in the real executor,
           before considering a deterministic read-only suffix. */
        if ((st.clock&1u) || st.finalized!=st.events ||
            st.romEnd>st.clock*3u || st.iramEnd>st.clock*3u ||
            st.romEnd>st.saClock || st.iramEnd>st.saClock)
            SA1PairedRunWarm(&st,hostPhase,saPhase,pairs,limit,lineLimit);
        if (limit-st.clock>=128u && !(st.clock&1u) &&
            st.finalized==st.events && st.romEnd<=st.clock*3u &&
            st.iramEnd<=st.clock*3u && st.romEnd<=st.saClock && st.iramEnd<=st.saClock) {
            const Uint32 clock=st.clock,origin=clock*3u;
            const Uint32 span=limit-clock;
            const Uint32 capacity=SNCPU_SA1_BUS_EVENT_MAX-st.events;
            SA1TraceKey key={0};
            key.timing[0]=st.endClock-clock;
            key.timing[1]=st.deadline-origin;
            key.timing[2]=st.saClock-origin;
            key.phase=st.tickRemainder|(st.hi<<1)|(st.si<<3)|((count-1u)<<5)|
                ((cache->count-1u)<<6)|(SA1TraceEdge(&hostPhase[1])<<8)|
                (SA1TraceEdge(&saPhase[1])<<11);
            if (count==2) key.phase|=SA1TraceEdge(&hostPhase[3])<<14;
            if (cache->count==2) key.phase|=SA1TraceEdge(&saPhase[3])<<17;
            key.host[0]=SA1TraceHostShape(&pairs[0]);
            if (count==2) key.host[1]=SA1TraceHostShape(&pairs[1]);
            Bool matched;
            ++g_SA1TraceAttempts;
            SA1ScheduleTrace *trace=SA1TraceLookup(&key,&matched);
            if (trace && matched) {
                const SA1TraceStep *step=SA1TracePrefix(trace,span,capacity);
                const Bool canGrow=!trace->retained && trace->steps<SA1_TRACE_STEPS &&
                    span>=trace->recordedSpan+96u &&
                    (!step || capacity>=step->events+8u);
                if (step && !canGrow)
                    SA1TraceReplay(&st,trace,step,hostPhase,saPhase,pairs);
                else if (!trace->steps || canGrow)
                    SA1PairedRunRecord(&st,hostPhase,saPhase,pairs,limit,lineLimit,trace);
            }
        }
    }
    /* Consume any part of the live budget the cached prefix did not cover. */
    if (st.clock<limit && hostPhase[st.hi].cost<=limit-st.clock)
        SA1PairedRunNormal(&st,hostPhase,saPhase,pairs,limit,lineLimit);
    if (!st.hmachine) return FALSE;
    hp=st.hp;sp=st.sp;ha=st.ha;hb=st.hb;sb=st.sb;hi=(Int32)st.hi;si=(Int32)st.si;
    const Uint32 clock=st.clock;
    const Uint32 endClock=st.endClock;
    const Uint32 tickRemainder=st.tickRemainder;
    const Uint32 saClock=st.saClock;
    const Uint32 deadline=st.deadline;
    const Uint32 hmachine=st.hmachine;
    const Uint32 smachine=st.smachine;
    const Uint32 ticksTotal=st.ticksTotal;
    const Uint32 lastTicks=st.lastTicks;
    const Uint32 reads=st.reads;
    const Uint32 wordReads=st.wordReads;
    const Uint32 syncs=st.syncs;
    const Uint32 slices=st.slices;
    const Uint32 pollSlices=st.pollSlices;
    const Uint32 events=st.events;
    const Uint32 finalized=st.finalized;
    const Uint32 romEnd=st.romEnd;
    const Uint32 iramEnd=st.iramEnd;

    /* Publish the two contexts once, including the last logical slice,
       overshoot, unfinalized host accesses, and every base/conflict tick. */
    host->Cycles-=(Int32)(clock-(Uint32)hostNow);
    host->Regs.rPC=hostPhase[hi].pc; host->Regs.rA.w=(Uint16)ha;
    host->Regs.rP=(Uint8)hp; host->uOpenBus=(Uint8)hb;
    host->uCpuCycleCount+=hmachine;
    SNCPUAddCycles(sa1,(Int32)(ticksTotal*SNCPU_CYCLE_FAST));
    sa1->Cycles-=(Int32)(saClock-(Uint32)saNow);
    sa1->Regs.rPC=saPhase[si].pc; sa1->Regs.rP=(Uint8)sp;
    sa1->uOpenBus=(Uint8)sb; sa1->uCpuCycleCount+=smachine;
    g_SNCPU_SA1BusEventCount=events; g_SNCPU_SA1BusFinalized=finalized;
    g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM]=romEnd;
    g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_IRAM]=iramEnd;
    g_SNCPU_SA1BusConflictTicks+=(saClock-(Uint32)saNow-smachine*SNCPU_CYCLE_FAST)/SNCPU_CYCLE_FAST;
    result->endClock=endClock; result->masterTicks=ticksTotal;
    result->lastTicks=lastTicks; result->slices=slices; result->retired=smachine;
    result->pollSlices=pollSlices; result->reads=reads; result->wordReads=wordReads;
    result->syncs=syncs;
    return TRUE;
}
#endif

Uint32 SNCPUSA1BusPenalty(SNCpuT *pSA1Cpu, Uint32 uAddr, Uint32 uCyclesPerByte)
{
    Uint8 uType=SNCPUSA1BusType(uAddr,TRUE);
    Uint32 uLine,uFirst,nTicks,i,uPenalty=0;
    if (!g_SNCPU_SA1BusTrackEnabled || !uType || !pSA1Cpu) return 0;
    uLine=(Uint32)SNCPUGetCounter(pSA1Cpu,SNCPU_COUNTER_LINE);
    uFirst=uLine/SNCPU_CYCLE_FAST;
    nTicks=uCyclesPerByte/SNCPU_CYCLE_FAST;
    if (!nTicks) nTicks=1;
    if (uType==SNCPU_SA1_BUS_BWRAM) {
        for (i=0;i<nTicks;++i) {
            Uint32 tick=uFirst+i;
            if (tick>=SNCPU_SA1_BUS_TICK_MAX) break;
            if (g_SNCPU_SA1BusBWBits[tick>>5]&(1u<<(tick&31))) {
                uPenalty=2*SNCPU_CYCLE_FAST;
                break;
            }
        }
    } else {
        /* Align to the containing tick just as the old bitset lookup did.
           For I-RAM choose the strongest overlapping host access. */
        for (i=0;i<nTicks;++i) {
            Uint32 tick=uFirst+i;
            if (tick>=SNCPU_SA1_BUS_TICK_MAX) break;
            Uint32 penalty=g_SNCPU_SA1BusPenaltyUnits[uType][tick*SNCPU_CYCLE_FAST];
            if (penalty>uPenalty) uPenalty=penalty;
            if (uPenalty==2*SNCPU_CYCLE_FAST ||
                (uType==SNCPU_SA1_BUS_ROM && uPenalty)) break;
        }
    }
    g_SNCPU_SA1BusConflictTicks+=uPenalty/SNCPU_CYCLE_FAST;
    return uPenalty;
}
Uint32 SNCPUSA1BusDMAPenaltyTicks(SNCpuT *pSA1Cpu, Uint8 uSourceDevice, Bool bDestBWRAM)
{
    Uint32 uLineUnits, uTick, uUnit, uMask, uPenalty = 0;
    Bool bBW, bIRAM;
    if (!g_SNCPU_SA1BusTrackEnabled || !pSA1Cpu) return 0;
    uLineUnits=(Uint32)SNCPUGetCounter(pSA1Cpu,SNCPU_COUNTER_LINE);
    uTick=uLineUnits/SNCPU_CYCLE_FAST;
    if (uTick>=SNCPU_SA1_BUS_TICK_MAX) return 0;
    uUnit=uTick*SNCPU_CYCLE_FAST;

    /* Only the source/destination bus pair matters for DMA. Avoid
       touching unrelated occupancy rows (or the BW bitset). The
       established overlap table and true BW occupancy stay unchanged. */
    if (uSourceDevice==0 && !bDestBWRAM) {
        bIRAM=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_IRAM][uUnit]!=0;
        uPenalty=bIRAM ? 2u :
            (g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_ROM][uUnit]!=0);
    } else if (uSourceDevice==0 && bDestBWRAM) {
        uMask=1u<<(uTick&31);
        uPenalty=(g_SNCPU_SA1BusBWBits[uTick>>5]&uMask)?2u:0u;
    } else if ((uSourceDevice==1 && !bDestBWRAM) ||
               (uSourceDevice==2 && bDestBWRAM)) {
        uMask=1u<<(uTick&31);
        bBW=(g_SNCPU_SA1BusBWBits[uTick>>5]&uMask)!=0;
        uPenalty=bBW ? 2u :
            (g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_IRAM][uUnit]!=0);
    }
    g_SNCPU_SA1BusConflictTicks+=uPenalty;
    return uPenalty;
}
Uint32 SNCPUSA1BusGetConflictTicks(void){return g_SNCPU_SA1BusConflictTicks;}
Uint32 SNCPUSA1BusGetDroppedEvents(void){return g_SNCPU_SA1BusDroppedEvents;}

#include "console.h"
#include "sndebug.h"
#include <stddef.h>
#include <string.h>

#if defined(__mips__)
typedef char SNCpuIrqPendingOffsetMustStay51[
	(offsetof(SNCpuT, uIrqPending) == 51) ? 1 : -1];
typedef char SNCpuOpenBusOffsetMustStay52[
	(offsetof(SNCpuT, uOpenBus) == 52) ? 1 : -1];
typedef char SNCpuCycleCountOffsetMustStay56[
	(offsetof(SNCpuT, uCpuCycleCount) == 56) ? 1 : -1];
typedef char SNCpuBankOffsetMustStay60[
	(offsetof(SNCpuT, Bank) == 60) ? 1 : -1];
#endif

#define SNCPU_FASTREADMEM TRUE

static Int32 _SNCPUDefaultExecuteFunc(SNCpuT *pCpu);
static Uint8 SNCPU_TRAPFUNC _SNCPUDefaultRead(SNCpuT *pCpu, Uint32 Addr);
static void SNCPU_TRAPFUNC _SNCPUDefaultWrite(SNCpuT *pCpu, Uint32 Addr, Uint8 Data);
static Uint8 SNCPU_TRAPFUNC _SNCPUWrap24Read(SNCpuT *pCpu, Uint32 Addr);
static void SNCPU_TRAPFUNC _SNCPUWrap24Write(SNCpuT *pCpu, Uint32 Addr, Uint8 Data);

static SNCpuExecuteFuncT _SNCPU_pExecuteFunc = _SNCPUDefaultExecuteFunc;
static SNCpuExecuteFuncT _SNCPU_pDebugExecuteFunc = _SNCPUDefaultExecuteFunc;
static Bool _SNCPU_bDebug = FALSE;
static Int32 _SNCPU_nDebugCycles = 1;

static Uint8 SNCPU_TRAPFUNC _SNCPUDefaultRead(SNCpuT *pCpu, Uint32 Addr)
{
	return 0xFF;
}

static void SNCPU_TRAPFUNC _SNCPUDefaultWrite(SNCpuT *pCpu, Uint32 Addr, Uint8 Data)
{
}

static Int32 _SNCPUDefaultExecuteFunc(SNCpuT *pCpu)
{
	pCpu->Cycles = 0;
	return 0;
}

void SNCPUNew(SNCpuT *pCpu)
{
	memset(pCpu, 0, sizeof(*pCpu));

	pCpu->pUserData = NULL;

	SNCPUSetBank(pCpu, 0, SNCPU_MEM_SIZE, NULL, FALSE);
	SNCPUSetTrap(pCpu, 0, SNCPU_MEM_SIZE, NULL, NULL);
	SNCPUSetMemSpeed(pCpu, 0, SNCPU_MEM_SIZE, SNCPU_CYCLE_SLOW);

	SNCPUResetRegs(pCpu);
	SNCPUResetCounters(pCpu);
}

void SNCPUResetCounters(SNCpuT *pCpu)
{
	Int32 iCounter;
	// reset all counters
	pCpu->Cycles = 0;
	pCpu->nAbortCycles = 0;
	for (iCounter=0; iCounter < SNCPU_COUNTER_NUM; iCounter++)
	{
		pCpu->Counter[iCounter] = 0;
	}
}

void SNCPUReset(SNCpuT *pCpu, Bool bHardReset)
{
	if (bHardReset)
	{
		SNCPUResetCounters(pCpu);
		SNCPUResetRegs(pCpu);
	}

	// no IRQ
    pCpu->nAbortCycles = 0;
	pCpu->uSignal = 0;
	pCpu->uNmiDmaDelay = 0;
	pCpu->uIrqPending = 0;
	pCpu->uOpenBus = 0;
	pCpu->uCpuCycleCount = 0;

	// set cpu flags to default state
	pCpu->Regs.rP  = SNCPU_FLAG_M | SNCPU_FLAG_X |  SNCPU_FLAG_I;
	// set emulation bit
	pCpu->Regs.rE  = 1;
    /* RESET forces the direct page/data bank to zero and truncates the
       index registers to eight bits even when coming from native mode. */
    pCpu->Regs.rDP = 0;
    pCpu->Regs.rDB = 0;
    pCpu->Regs.rX.b.h = 0;
    pCpu->Regs.rY.b.h = 0;
	// reset pc
	pCpu->Regs.rPC = SNCPURead16(pCpu, SNCPU_VECTOR_RESET);
	// A hardware reset starts in emulation mode with S=$01FF.  Keeping the
	// low byte left by SNCPUResetRegs ($00) made the first pushes land one
	// page position too early and breaks games which inspect the reset stack.
	// A soft reset keeps the low byte, as on the 65C816, and only restores
	// the emulation-mode page.
	if (bHardReset)
		pCpu->Regs.rS.w = 0x01FF;
	else
		pCpu->Regs.rS.b.h = 0x01;
}

void SNCPUDelete(SNCpuT *pCpu)
{
}

void SNCPUResetRegs(SNCpuT *pCpu)
{
	// reset registers
	pCpu->Regs.rA.w = 0;
	pCpu->Regs.rX.w = 0;
	pCpu->Regs.rY.w = 0;
	pCpu->Regs.rS.w = 0;
	pCpu->Regs.rP   = SNCPU_FLAG_I;

	pCpu->Regs.rPC = 0;
	pCpu->Regs.rDP = 0;
	pCpu->Regs.rDB = 0;
}

void SNCPUSetBank(SNCpuT *pCpu, Uint32 Addr, Uint32 Size, Uint8 *pMem, Bool bRAM)
{
	Int32 iBank, nBanks;

	assert(!(Size & SNCPU_BANK_MASK));
	assert(!(Addr & SNCPU_BANK_MASK));

	iBank  = Addr >> SNCPU_BANK_SHIFT;
	nBanks = Size >> SNCPU_BANK_SHIFT;

    if (pMem==NULL)
    {
        bRAM = FALSE;
    }

	while ((nBanks > 0) && (iBank < SNCPU_BANK_NUM))
	{
		// set bank pointer
		pCpu->Bank[iBank].pMem = pMem  ? (pMem  - Addr) : NULL;
		pCpu->Bank[iBank].bRAM = bRAM ? 0xFF : 0;

		// next bank
		iBank++;
		nBanks--;
	}
}

void SNCPUSetTrap(SNCpuT *pCpu, Uint32 Addr, Uint32 Size, SNCpuReadTrapFuncT pReadTrap, SNCpuWriteTrapFuncT pWriteTrap)
{
	Int32 iBank, nBanks;

	assert(!(Size & SNCPU_BANK_MASK));
	assert(!(Addr & SNCPU_BANK_MASK));

	iBank  = Addr >> SNCPU_BANK_SHIFT;
	nBanks = Size >> SNCPU_BANK_SHIFT;

	if (pReadTrap==NULL) pReadTrap = _SNCPUDefaultRead;
	if (pWriteTrap==NULL) pWriteTrap = _SNCPUDefaultWrite;

	while ((nBanks > 0) && (iBank < SNCPU_BANK_NUM))
	{
		// set bank pointer
		pCpu->Bank[iBank].pReadTrapFunc  = pReadTrap;
		pCpu->Bank[iBank].pWriteTrapFunc = pWriteTrap;
		pCpu->Bank[iBank].pMem = NULL;
		pCpu->Bank[iBank].bRAM =  0;

		// next bank
		iBank++;
		nBanks--;
	}
}

void SNCPUSetMemSpeed(SNCpuT *pCpu, Uint32 Addr, Uint32 Size, Uint32 uCycles)
{
	Int32 iBank, nBanks;

	assert(!(Size & SNCPU_BANK_MASK));
	assert(!(Addr & SNCPU_BANK_MASK));

	iBank  = Addr >> SNCPU_BANK_SHIFT;
	nBanks = Size >> SNCPU_BANK_SHIFT;

	while ((nBanks > 0) && (iBank < SNCPU_BANK_NUM))
	{
		// set cycle count
		pCpu->Bank[iBank].uBankCycle = uCycles;

		// next bank
		iBank++;
		nBanks--;
	}
}

void SNCPUSetRomSpeed(SNCpuT *pCpu, Uint32 Addr, Uint32 Size, Uint32 uCycles)
{
	Int32 iBank, nBanks;

	assert(!(Size & SNCPU_BANK_MASK));
	assert(!(Addr & SNCPU_BANK_MASK));

	iBank  = Addr >> SNCPU_BANK_SHIFT;
	nBanks = Size >> SNCPU_BANK_SHIFT;

	while ((nBanks > 0) && (iBank < SNCPU_BANK_NUM))
	{
		SNCpuBankT *pBank = &pCpu->Bank[iBank];

		// is this a rom bank?
		if (pBank->pMem!=NULL && !pBank->bRAM)
		{
			// set cycle count
			pBank->uBankCycle = uCycles;
		}

		// next bank
		iBank++;
		nBanks--;
	}
}

/* Effective addresses such as $FF:FFFF,X may carry into $100:xxxx before
   reaching the memory helpers.  The 65816 has only a 24-bit address bus, so
   that carry wraps to bank $00.  SNCPU_MEM_SIZE deliberately reserves one
   extra 64 KiB for this case; mirror the eight bank descriptors for $00 here
   so the hot ASM memory path gets the wrap without adding a mask to every
   read/write. */
void SNCPUMirror24BitBus(SNCpuT *pCpu)
{
	Uint32 i;
	const Uint32 uBusBytes = 0x1000000;
	const Uint32 iMirror = uBusBytes >> SNCPU_BANK_SHIFT;
	const Uint32 nBanks = 0x10000 >> SNCPU_BANK_SHIFT;

	for (i = 0; i < nBanks; i++)
	{
		pCpu->Bank[iMirror + i] = pCpu->Bank[i];
		if (pCpu->Bank[iMirror + i].pMem)
			pCpu->Bank[iMirror + i].pMem -= uBusBytes;
		else
			pCpu->Bank[iMirror + i].pReadTrapFunc = _SNCPUWrap24Read;

		/* ROM and I/O descriptors can have a direct read pointer but still use
		   their write trap.  Route every trapped overflow write through the
		   wrapped address as well. */
		pCpu->Bank[iMirror + i].pWriteTrapFunc = _SNCPUWrap24Write;
	}
}

static Uint8 SNCPU_TRAPFUNC _SNCPUWrap24Read(SNCpuT *pCpu, Uint32 Addr)
{
	return SNCPURead8(pCpu, Addr & 0xFFFFFF);
}

static void SNCPU_TRAPFUNC _SNCPUWrap24Write(SNCpuT *pCpu, Uint32 Addr, Uint8 Data)
{
	SNCPUWrite8(pCpu, Addr & 0xFFFFFF, Data);
}

Uint8 SNCPUPeek8(SNCpuT *pCpu, Uint32 Addr)
{
	Uint32 iBank;
	Uint8 *pBankMem;

	Addr &= 0xFFFFFFu;
	iBank = Addr >> SNCPU_BANK_SHIFT;
	pBankMem = pCpu->Bank[iBank].pMem;

	if (pBankMem)
	{
		return pBankMem[Addr];
	}
	else
	{
		return 0xFF;
	}
}

void SNCPUPeekMem(SNCpuT *pCpu, Uint32 Addr, Uint8 *pBuffer, Uint32 nBytes)
{
	while (nBytes > 0)
	{
		// read byte into buffer
		*pBuffer = SNCPUPeek8(pCpu, Addr);

		Addr++;
		pBuffer++;
		nBytes--;
	}
}

//Uint32 uBankRead[256 * 8];
//Uint32 uBankWrite[256 * 8];
//Uint32 uLastAddr[128];

Uint8 SNCPURead8(SNCpuT *pCpu, Uint32 Addr)
{
	Uint32 iBank;
	Uint8 *pBankMem;
	Uint8 uData;

	Addr &= 0xFFFFFFu;
	iBank = Addr >> SNCPU_BANK_SHIFT;
	pBankMem = pCpu->Bank[iBank].pMem;

//	uBankRead[iBank]++;
/*
	for (i=127; i >=1; i--)
		uLastAddr[i] = uLastAddr[i-1];
	uLastAddr[0] = Addr;*/
	if (pBankMem)
	{
//		char str[64];
		uData = pBankMem[Addr];
	}
	else
	{
		// call trap while it can still observe the previous bus value
		uData = pCpu->Bank[iBank].pReadTrapFunc(pCpu, Addr);
	}
	pCpu->uOpenBus = uData;
	return uData;
}

Uint16 SNCPURead16(SNCpuT *pCpu, Uint32 Addr)
{
    Addr &= 0xffffffu;
    const Uint8 *mem = pCpu->Bank[Addr >> SNCPU_BANK_SHIFT].pMem;
    if (mem && (Addr & SNCPU_BANK_MASK) < SNCPU_BANK_MASK) {
        const Uint8 lo = mem[Addr], hi = mem[Addr+1];
        pCpu->uOpenBus = hi;
        return (Uint16)(lo | (hi << 8));
    }
	Uint32 uData;
	uData =  SNCPURead8(pCpu, Addr);
	uData|= (SNCPURead8(pCpu, Addr+1)<<8);
	return  uData;
}

Uint32 SNCPURead24(SNCpuT *pCpu, Uint32 Addr)
{
    Addr &= 0xffffffu;
    const Uint8 *mem = pCpu->Bank[Addr >> SNCPU_BANK_SHIFT].pMem;
    if (mem && (Addr & SNCPU_BANK_MASK) < SNCPU_BANK_MASK-1u) {
        const Uint8 lo = mem[Addr], mid = mem[Addr+1], hi = mem[Addr+2];
        pCpu->uOpenBus = hi;
        return lo | (mid << 8) | ((Uint32)hi << 16);
    }
	Uint32 uData;
	uData = (SNCPURead8(pCpu, Addr+0) << 0);
	uData|= (SNCPURead8(pCpu, Addr+1) << 8);
	uData|= (SNCPURead8(pCpu, Addr+2) << 16);
	return  uData;
}

#if !SNCPU_FASTREADMEM

void SNCPUReadMem(SNCpuT *pCpu, Uint32 Addr, Uint8 *pBuffer, Uint32 nBytes)
{
	while (nBytes > 0)
	{
		// read byte into buffer
		*pBuffer = SNCPURead8(pCpu, Addr);

		Addr++;
		pBuffer++;
		nBytes--;
	}
}

#else

void SNCPUReadMem(SNCpuT *pCpu, Uint32 uAddr, Uint8 *pBuffer, Uint32 nTotalBytes)
{
	while (nTotalBytes > 0)
	{
		Uint32 nBankBytes, nBytes;
		Uint32 iBank;
		Uint8 *pBankMem;

		uAddr &= 0xFFFFFFu;
		nBytes = nTotalBytes;

		// calculate number of bytes to end of bank
		nBankBytes = SNCPU_BANK_SIZE - (uAddr & (SNCPU_BANK_SIZE-1));

		// clamp size to bank size
		if (nBytes > nBankBytes) nBytes = nBankBytes;

		// resolve bank
		iBank = uAddr >> SNCPU_BANK_SHIFT;
		pBankMem = pCpu->Bank[iBank].pMem;

		if (pBankMem)
		{
			// copy data directly from bank memory
			memcpy(pBuffer, pBankMem + uAddr, nBytes);
			if (nBytes)
				pCpu->uOpenBus = pBuffer[nBytes - 1];

			pBuffer += nBytes;
			nTotalBytes -= nBytes;
			uAddr += nBytes;
		} else
		{
			// trapped memory space
			while (nBytes > 0)
			{
				// call trap function, then latch the returned byte on the CPU bus
				*pBuffer = pCpu->Bank[iBank].pReadTrapFunc(pCpu, uAddr);
				pCpu->uOpenBus = *pBuffer;

				pBuffer++;
				nBytes--;
				nTotalBytes--;
				uAddr++;
			}
		}
	}
}
#endif

void  SNCPUWrite8(SNCpuT *pCpu, Uint32 Addr, Uint8 Data)
{
	Uint32 iBank;
	Uint8 *pBankMem;

	Addr &= 0xFFFFFFu;
	iBank = Addr >> SNCPU_BANK_SHIFT;
	/* CPU writes drive the data bus even when the addressed device ignores
	   the write, so trapped write handlers must see the newly driven byte. */
	pCpu->uOpenBus = Data;

//	uBankWrite[iBank]++;

	if (pCpu->Bank[iBank].bRAM)
	{
	pBankMem = pCpu->Bank[iBank].pMem;
		// write directly to memory
		pBankMem[Addr] = Data;
	}
	else
	{
		//call trap function
		pCpu->Bank[iBank].pWriteTrapFunc(pCpu, Addr, Data);
	}
}

void  SNCPUWrite16(SNCpuT *pCpu, Uint32 Addr, Uint16 Data)
{
    Addr &= 0xffffffu;
    SNCpuBankT *bank = &pCpu->Bank[Addr >> SNCPU_BANK_SHIFT];
    if (bank->bRAM && (Addr & SNCPU_BANK_MASK) < SNCPU_BANK_MASK) {
        bank->pMem[Addr] = (Uint8)Data;
        bank->pMem[Addr+1] = (Uint8)(Data >> 8);
        pCpu->uOpenBus = (Uint8)(Data >> 8);
        return;
    }
	SNCPUWrite8(pCpu, Addr + 0, Data >> 0);
	SNCPUWrite8(pCpu, Addr + 1, Data >> 8);
}

void SNCPUPush8(SNCpuT *pCpu, Uint8 Data)
{
	SNCPUWrite8(pCpu, pCpu->Regs.rS.w, Data);
	if (pCpu->Regs.rE)
	{
		// decrement 8-bit S
		pCpu->Regs.rS.b.l--;
	} else
	{
		// decrement 16-bit S
		pCpu->Regs.rS.w--;
	}
}

void SNCPUPush16(SNCpuT *pCpu, Uint16 Data)
{
	SNCPUPush8(pCpu, Data >> 8);
	SNCPUPush8(pCpu, Data & 0xFF);
}

void SNCPUPush24(SNCpuT *pCpu, Uint32 Data)
{
	SNCPUPush8(pCpu, Data >> 16);
	SNCPUPush8(pCpu, Data >> 8);
	SNCPUPush8(pCpu, Data & 0xFF);
}

Uint8 SNCPUPop8(SNCpuT *pCpu)
{
	if (pCpu->Regs.rE)
	{
		// inc 8-bit S
		pCpu->Regs.rS.b.l++;
	} else
	{
		// inc 16-bit S
		pCpu->Regs.rS.w++;
	}
	return SNCPURead8(pCpu, pCpu->Regs.rS.w);
}

Uint16 SNCPUPop16(SNCpuT *pCpu)
{
	Uint32 uData;
	uData =  SNCPUPop8(pCpu);
	uData|= (SNCPUPop8(pCpu)<<8);
	return uData;
}

Uint32 SNCPUPop24(SNCpuT *pCpu)
{
	Uint32 uData;
	uData =  SNCPUPop8(pCpu);
	uData|= (SNCPUPop8(pCpu)<<8);
	uData|= (SNCPUPop8(pCpu)<<16);
	return uData;
}

void SNCPUNMI(SNCpuT *pCpu)
{

#if SNES_DEBUG
    if (Snes_bDebugIO)
        SnesDebug("-NMI\n");
#endif

	// are we stopped at a WAI instruction?
	if (pCpu->uSignal & SNCPU_SIGNAL_WAI)
	{
		/* WAI has already advanced PC to the following instruction. */
		pCpu->uSignal &= ~SNCPU_SIGNAL_WAI;
	}

	if (pCpu->Regs.rE)
	{
		// emulation
		SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 8));
		SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 0));
		SNCPUPush8(pCpu, pCpu->Regs.rP & (~SNCPU_FLAG_B));

		pCpu->Regs.rPC = SNCPURead16(pCpu, SNCPU_VECTORE_NMI);
	} else
	{
		// native
		SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 16));
		SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 8));
		SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 0));
		SNCPUPush8(pCpu, pCpu->Regs.rP);

		pCpu->Regs.rPC = SNCPURead16(pCpu, SNCPU_VECTOR_NMI);
	}

	pCpu->Regs.rP &= ~(SNCPU_FLAG_D);
	pCpu->Regs.rP |= SNCPU_FLAG_I;

	SNCPUConsumeCycles(pCpu,
		SNCPU_CYCLE_SLOW * (pCpu->Regs.rE ? 5 : 6) +
		SNCPU_CYCLE_FAST * 2);
}

void SNCPUIRQ(SNCpuT *pCpu)
{
	/* Any asserted IRQ releases WAI, even when I masks entry into the IRQ
	   handler.  The old placement inside the !I block could leave the CPU
	   asleep forever on a masked interrupt. */
	if (pCpu->uSignal & SNCPU_SIGNAL_WAI)
	{
		pCpu->uSignal &= ~SNCPU_SIGNAL_WAI;
	}

	if (!(pCpu->Regs.rP & SNCPU_FLAG_I))
	{
#if SNES_DEBUG
        if (Snes_bDebugIO)
            SnesDebug("-IRQ\n");
#endif

		if (pCpu->Regs.rE)
		{
			// emulation
			SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 8));
			SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 0));
			SNCPUPush8(pCpu, pCpu->Regs.rP & (~SNCPU_FLAG_B));

			pCpu->Regs.rPC = SNCPURead16(pCpu, SNCPU_VECTORE_IRQ);
		} else
		{
			// native
			SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 16));
			SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 8));
			SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 0));
			SNCPUPush8(pCpu, pCpu->Regs.rP);

			pCpu->Regs.rPC = SNCPURead16(pCpu, SNCPU_VECTOR_IRQ);
		}

		pCpu->Regs.rP &= ~(SNCPU_FLAG_D);
		pCpu->Regs.rP |= SNCPU_FLAG_I;

		SNCPUConsumeCycles(pCpu,
			SNCPU_CYCLE_SLOW * (pCpu->Regs.rE ? 5 : 6) +
			SNCPU_CYCLE_FAST * 2);
	}
}

void SNCPUNMIToVector(SNCpuT *pCpu, Uint16 uVector)
{
	if (pCpu->uSignal & SNCPU_SIGNAL_WAI)
		pCpu->uSignal &= ~SNCPU_SIGNAL_WAI;

	if (pCpu->Regs.rE)
	{
		SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 8));
		SNCPUPush8(pCpu, (Uint8)pCpu->Regs.rPC);
		SNCPUPush8(pCpu, pCpu->Regs.rP & (~SNCPU_FLAG_B));
	}
	else
	{
		SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 16));
		SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 8));
		SNCPUPush8(pCpu, (Uint8)pCpu->Regs.rPC);
		SNCPUPush8(pCpu, pCpu->Regs.rP);
	}

	pCpu->Regs.rPC = uVector;
	pCpu->Regs.rP &= ~(SNCPU_FLAG_D);
	pCpu->Regs.rP |= SNCPU_FLAG_I;
	SNCPUConsumeCycles(pCpu,
		SNCPU_CYCLE_SLOW * (pCpu->Regs.rE ? 5 : 6) +
		SNCPU_CYCLE_FAST * 2);
}

void SNCPUIRQToVector(SNCpuT *pCpu, Uint16 uVector)
{
	if (pCpu->uSignal & SNCPU_SIGNAL_WAI)
		pCpu->uSignal &= ~SNCPU_SIGNAL_WAI;

	if (pCpu->Regs.rP & SNCPU_FLAG_I)
		return;

	if (pCpu->Regs.rE)
	{
		SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 8));
		SNCPUPush8(pCpu, (Uint8)pCpu->Regs.rPC);
		SNCPUPush8(pCpu, pCpu->Regs.rP & (~SNCPU_FLAG_B));
	}
	else
	{
		SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 16));
		SNCPUPush8(pCpu, (Uint8)(pCpu->Regs.rPC >> 8));
		SNCPUPush8(pCpu, (Uint8)pCpu->Regs.rPC);
		SNCPUPush8(pCpu, pCpu->Regs.rP);
	}

	pCpu->Regs.rPC = uVector;
	pCpu->Regs.rP &= ~(SNCPU_FLAG_D);
	pCpu->Regs.rP |= SNCPU_FLAG_I;
	SNCPUConsumeCycles(pCpu,
		SNCPU_CYCLE_SLOW * (pCpu->Regs.rE ? 5 : 6) +
		SNCPU_CYCLE_FAST * 2);
}

Int32 SNCPUDisassemble(SNCpuT *pCpu, Uint32 Addr, char *pStr, Uint8 *pFlags)
{
	Uint8 Opcode[4];
    Uint8 uFlags;

    if (!pFlags)
    {
        uFlags = pCpu->Regs.rP;
        pFlags = &uFlags;
    }

	// read memory
	SNCPUReadMem(pCpu, Addr, Opcode, sizeof(Opcode));

	// disassemble
	return SNDisasm(pStr, Opcode, Addr, pFlags);
}

void SNCPUDumpRegs(SNCpuT *pCpu, char *pStr)
{
	Uint8 rF = pCpu->Regs.rP;

	sprintf(pStr, "A:%04X X:%04X Y:%04X S:%04X PC:%06X DB:%02X DP:%04X %c%c%c%c%c%c%c%c %c",
		pCpu->Regs.rA.w,
		pCpu->Regs.rX.w,
		pCpu->Regs.rY.w,
		pCpu->Regs.rS.w,
		pCpu->Regs.rPC,
		pCpu->Regs.rDB >> 16,
		pCpu->Regs.rDP,
		(rF & SNCPU_FLAG_N) ? 'N' : 'n',
		(rF & SNCPU_FLAG_V) ? 'V' : 'v',
		(rF & SNCPU_FLAG_M) ? 'M' : 'm',
		(rF & SNCPU_FLAG_X) ? 'X' : 'x',
		(rF & SNCPU_FLAG_D) ? 'D' : 'd',
		(rF & SNCPU_FLAG_I) ? 'I' : 'i',
		(rF & SNCPU_FLAG_Z) ? 'Z' : 'z',
		(rF & SNCPU_FLAG_C) ? 'C' : 'c',
		(pCpu->Regs.rE) ? 'E' : 'e'
		);

}

void SNCPUResetCounter(SNCpuT *pCpu, Int32 iCounter)
{
	pCpu->Counter[iCounter] = 0;
}

void SNCPUSetExecuteFunc(SNCpuExecuteFuncT pFunc)
{
	if (_SNCPU_bDebug)
	{
		_SNCPU_pDebugExecuteFunc = pFunc;
	} else
	{
		_SNCPU_pExecuteFunc = pFunc;
	}
}

static inline __attribute__((always_inline)) Bool SNCPUExecuteBody(SNCpuT *pCpu)
{
    pCpu->nAbortCycles = 0;

    // execute cpu cycles
    pCpu->bRunning = TRUE;
    SNTARGET_BEGIN(_targetCPU);
    _SNCPU_pExecuteFunc(pCpu);
    SNTARGET_END(CPU, _targetCPU);
    pCpu->bRunning = FALSE;

    // restore cycle count if we were just aborted
    if (pCpu->nAbortCycles != 0)
    {
        pCpu->Cycles += pCpu->nAbortCycles;
        pCpu->nAbortCycles = 0;
        return FALSE;
    } else
    {
        return TRUE;
    }
}

Bool SNCPUExecute(SNCpuT *pCpu)
{
    return SNCPUExecuteBody(pCpu);
}

Bool SNCPUExecuteOne(SNCpuT *pCpu)
{
    if (pCpu->Cycles > 0)
    {
        // execute one instruction
        int delta = pCpu->Cycles - 1;

        pCpu->Cycles    -= delta;
        pCpu->Counter[0]-= delta;
        pCpu->Counter[1]-= delta;
        pCpu->Counter[2]-= delta;
        pCpu->Counter[3]-= delta;

        SNCPUExecuteBody(pCpu);
        pCpu->Cycles    += delta;
        pCpu->Counter[0]+= delta;
        pCpu->Counter[1]+= delta;
        pCpu->Counter[2]+= delta;
        pCpu->Counter[3]+= delta;

        return TRUE;
    } else
    {
        return FALSE;
    }
}

Int32 SNCPUExecuteDebug(SNCpuT *pCpu)
{
    SNCPUSetDebug(0, 1);

    while (pCpu->Cycles > 0)
    {
        char str[64];

        // disassemble instruction
        SNCPUDisassemble(pCpu, pCpu->Regs.rPC, str, NULL);
        ConDebug("%06d: cpu %06X: %s\n", SNCPUGetCounter(pCpu, SNCPU_COUNTER_FRAME), pCpu->Regs.rPC, str);

        // execute just one instruction
        SNCPUExecuteOne(pCpu);

        // print registers
        SNCPUDumpRegs(pCpu, str);
        ConDebug("%06d: cpu %s\n", SNCPUGetCounter(pCpu, SNCPU_COUNTER_FRAME), str);

    }
    SNCPUSetDebug(1, 1);
	return 0;
}

void SNCPUSetDebug(Bool bDebug, Int32 nDebugCycles)
{
	if (_SNCPU_bDebug!=bDebug)
	{
		if (bDebug)
		{
			_SNCPU_pDebugExecuteFunc = _SNCPU_pExecuteFunc;
			_SNCPU_pExecuteFunc = SNCPUExecuteDebug;
		} else
		{
			_SNCPU_pExecuteFunc = _SNCPU_pDebugExecuteFunc;
		}

		_SNCPU_bDebug=bDebug;
	}

	_SNCPU_nDebugCycles = nDebugCycles;
}

void SNCPUAbort(SNCpuT *pCpu)
{
    if (!pCpu->bRunning || pCpu->nAbortCycles || pCpu->Cycles <= 0)
        return;
    /* The interpreter exits at the next instruction boundary, not from the
       middle of a memory callback. Save the remaining budget once; subsequent
       bytes/internal cycles debit the zero-based live counter and survive
       the exit. SNCPUGetCounter includes the held budget until then. */
    pCpu->nAbortCycles = pCpu->Cycles;
    pCpu->Cycles = 0;
}

void SNCPUSignalIRQ(SNCpuT *pCpu, Uint32 bEnable)
{
    // IRQs will continuously occur while the IRQ signal is set.
    // IRQs can be enabled/disabled by CPU flags
    // IRQ can be cleared by reading timeup register or setting nmitimen v-en, h-en to 0
	if (bEnable)
	{
		pCpu->uSignal |= SNCPU_SIGNAL_IRQ;
        // if we're currently running, abort so IRQ can happen now
		SNCPUAbort(pCpu);
	} else
	{
		pCpu->uSignal &= ~SNCPU_SIGNAL_IRQ;
		pCpu->uIrqPending = 0;
	}
}

void SNCPUSetIRQDelay(SNCpuT *pCpu, Uint8 nOpcodes)
{
	pCpu->uIrqPending = nOpcodes;
}

Bool SNCPUExecuteIRQDelay(SNCpuT *pCpu)
{
	if (pCpu->uIrqPending == 0)
		return FALSE;

	/* An already sleeping WAI wakes as soon as /IRQ is asserted.  Delaying
	   that wake would turn the compatibility aid into a new deadlock. */
	if (pCpu->uSignal & SNCPU_SIGNAL_WAI)
	{
		pCpu->uIrqPending = 0;
		return FALSE;
	}

	if (!SNCPUExecuteOne(pCpu))
		return FALSE;

	/* The delayed opcode itself may read $4211 and lower /IRQ.  That path
	   clears the counter, so do not wrap zero back to 255 here. */
	if (pCpu->uIrqPending != 0)
		pCpu->uIrqPending--;
	return TRUE;
}

void SNCPUSignalNMI(SNCpuT *pCpu, Uint32 bEnable)
{
    // NMIs are edge triggered.
    // If the signal transitions from 0 -> 1 then the NMIEDGE flag becomes set.
    // When NMIEDGE is set, a cpu nmi will trigger with a one instruction delay.
    // Lowering the input does not cancel an edge already latched by the CPU.
	if (bEnable)
	{
		if (!(pCpu->uSignal & SNCPU_SIGNAL_NMI))
		{
			// trigger NMI on lo->hi transition
			pCpu->uSignal |= SNCPU_SIGNAL_NMIEDGE;
			/* On the S-CPU, an NMI edge captured while MDMA owns the bus is
			   held until DMA ends, followed by a 24-30 master-clock recovery
			   delay.  Wild Guns depends on this ordering. */
			if (pCpu->uSignal & SNCPU_SIGNAL_DMA)
				pCpu->uNmiDmaDelay = 24;
            // if we're currently running abort so NMI can happen now
			SNCPUAbort(pCpu);
		}
		pCpu->uSignal |= SNCPU_SIGNAL_NMI;
	} else
	{
		pCpu->uSignal &= ~SNCPU_SIGNAL_NMI;
	}
}

void SNCPUSignalDMA(SNCpuT *pCpu, Uint32 bEnable)
{
    if (bEnable)
    {
        pCpu->uSignal |= SNCPU_SIGNAL_DMA;
        // if we're currently running, abort so we can MDMA
        SNCPUAbort(pCpu);
    } else
    {
        pCpu->uSignal &= ~SNCPU_SIGNAL_DMA;
    }
}
