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
    if (code[0]!=0x2c && code[0]!=0xad) return FALSE;
    const Bool load=code[0]==0xad;
    switch (code[3]) {
    case 0x10:case 0x30:case 0x50:case 0x70:case 0xd0:case 0xf0:break;
    default:return FALSE;
    }
    addr=cpu->Regs.rDB|code[1]|((Uint32)code[2]<<8);
    low=addr&0xffffu;
    if (SNCPUSA1BusType(addr,TRUE)!=SNCPU_SA1_BUS_IRAM ||
        !((low<0x7ffu)||(low>=0x3000u&&low<0x37ffu)) ||
        cpu->Bank[addr>>SNCPU_BANK_SHIFT].uBankCycle!=SNCPU_CYCLE_FAST)
        return FALSE;
    if (load && (code[3]==0x50 || code[3]==0x70)) return FALSE;
    pair->loadAccumulator=load;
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
    if (cpu->Cycles<=0 || now<0 || cpu->Regs.rE || (p&SNCPU_FLAG_M) ||
        cpu->uSignal || cpu->nAbortCycles || !g_SNCPU_SA1IRAM ||
        !bank->pMem || bank->bRAM || bank->uBankCycle!=SNCPU_CYCLE_FAST)
        return 0;
    phase=SNCPUSA1WordPollPhase(c,pc);
    if (phase<0 || c->mapping!=bank->pMem || c->db!=cpu->Regs.rDB) {
        Uint32 back,page=pc&~((Uint32)SNCPU_BANK_MASK);
        Uint8 op=bank->pMem[pc];
        SNCPUSA1WordPollCache next = {0};
        if (op!=0x2c && op!=0xad && op!=0x10 && op!=0x30 && op!=0x50 &&
            op!=0x70 && op!=0xd0 && op!=0xf0) return 0;
        if (SNCPUSA1BusType(pc,TRUE)!=SNCPU_SA1_BUS_ROM) return 0;
        for (back=0;back<=8 && back<=pc-page;++back) {
            const Uint32 start=pc-back;
            if (start-page>SNCPU_BANK_SIZE-5 || (start&0xffffu)>0xfffau)
                continue;
            const Uint8 *code=bank->pMem+start;
            if (!SNCPUSA1DecodeWordPollPair(cpu,code,start,&next.pair[0])) continue;
            next.count=0;
            if (!next.pair[0].loadAccumulator && start-page<=SNCPU_BANK_SIZE-10 && (start&0xffffu)<=0xfff5u &&
                SNCPUSA1DecodeWordPollPair(cpu,code+5,start+5,&next.pair[1]) &&
                !next.pair[1].loadAccumulator && next.pair[1].target==start &&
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
    if (c->pair[0].loadAccumulator)
        return SNCPUSA1ExecuteCachedWordPoll(cpu,c);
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

void SNCPUSA1BusSetHost(SNCpuT *pCpu)
{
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
	g_SNCPU_SA1BusEventCount=0; g_SNCPU_SA1BusFinalized=0;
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
