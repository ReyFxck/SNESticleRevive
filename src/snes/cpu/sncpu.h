/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the sncpu interface for SNES CPU emulation.
 */

#ifndef _SNCPU_H
#define _SNCPU_H

#include "sncpudefs.h"

//#define SNCPU_TRAPFUNC __fastcall
#define SNCPU_TRAPFUNC

enum SNCpuCounterE
{
	SNCPU_COUNTER_TOTAL,
	SNCPU_COUNTER_FRAME,
	SNCPU_COUNTER_LINE,
	SNCPU_COUNTER_USER0,

	SNCPU_COUNTER_NUM
};

struct SNCpu_t;

typedef Uint8 (SNCPU_TRAPFUNC *SNCpuReadTrapFuncT)(struct SNCpu_t *pCpu, Uint32 addr);
typedef void (SNCPU_TRAPFUNC *SNCpuWriteTrapFuncT)(struct SNCpu_t *pCpu, Uint32 addr, Uint8 data);
typedef Int32 (*SNCpuExecuteFuncT)(struct SNCpu_t *pCpu);

typedef union
{
	Uint16	w;
	struct
	{
		Uint8 l,h;
	} b;
} SNRegU;

typedef struct
{
	SNRegU  rA;		// accumulator
    SNRegU  rX;		// X
    SNRegU  rY;		// Y
    SNRegU  rS;		// stack pointer

	Uint8	rP;		// flags
	Uint8	rE;		// emulation bit
    Uint16  rDP;    // direct page

	Uint32  rPC;    // PC | Program Bank
    Uint32  rDB;    // data bank
} SNCpuRegsT;

typedef struct
{
	Uint8				*pMem;

	SNCpuReadTrapFuncT  pReadTrapFunc;
	SNCpuWriteTrapFuncT pWriteTrapFunc;

	Uint8				uBankCycle;			// the # of cycles required to access this bank
    Uint8               bRAM;          // read only?
	Uint8				uPad[2];
} SNCpuBankT;

typedef struct SNCpu_t
{
	SNCpuRegsT			Regs;							// processor registers

	Int32				Cycles;							// cycle counter for current execution
	Int32				Counter[SNCPU_COUNTER_NUM];		// counter(s)
	void				*pUserData;						// user data pointer

	Int32				nAbortCycles;
	Bool				bRunning;
	Uint8				uSignal;
	/* Remaining master clocks before an NMI captured during MDMA may enter.
	   This reuses the old padding byte, so the PS2 assembly layout is stable. */
	Uint8				uNmiDmaDelay;
	/* Number of whole opcodes to retire before accepting a newly asserted
	   timer IRQ.  This occupies the final byte of the original 4-byte signal
	   word, so SNCpuT's PS2 assembly offsets remain unchanged. */
	Uint8				uIrqPending;
	/* Last value driven on the 5A22 CPU data bus.  Keep it immediately
	   before Bank[] so sn65816.S can update it with one cheap byte store. */
	Uint8				uOpenBus;
	Uint8				uOpenBusPad[3];
	/* Monotonic 5A22 machine-cycle counter. Unlike master clocks, this advances
	   once per CPU bus/internal cycle and is used by timed internal hardware. */
	Uint32				uCpuCycleCount;

	SNCpuBankT			Bank[SNCPU_BANK_NUM];			// cpu memory banks

} SNCpuT;

/* Old host tests used this name for the same machine-cycle quantity. */
#if defined(SNCPU_TEST) && SNCPU_TEST
#define uTestCycles uCpuCycleCount
#endif

void SNCPUNew(SNCpuT *pCpu);
void SNCPUDelete(SNCpuT *pCpu);

void SNCPUResetRegs(SNCpuT *pCpu);
void SNCPUResetCounters(SNCpuT *pCpu);
void SNCPUReset(SNCpuT *pCpu, Bool bHardReset);
void SNCPUNMI(SNCpuT *pCpu);
void SNCPUIRQ(SNCpuT *pCpu);
/* Coprocessors such as SA-1 can replace the host CPU's IRQ/NMI vector.
   These entry points preserve normal stack/flag/cycle semantics without
   performing a phantom read from the cartridge's ordinary vector table. */
void SNCPUNMIToVector(SNCpuT *pCpu, Uint16 uVector);
void SNCPUIRQToVector(SNCpuT *pCpu, Uint16 uVector);

void SNCPUAbort(SNCpuT *pCpu);
void SNCPUSignalIRQ(SNCpuT *pCpu, Uint32 bEnable);
void SNCPUSignalNMI(SNCpuT *pCpu, Uint32 bEnable);
void SNCPUSignalDMA(SNCpuT *pCpu, Uint32 bEnable);
void SNCPUSetIRQDelay(SNCpuT *pCpu, Uint8 nOpcodes);
Bool SNCPUExecuteIRQDelay(SNCpuT *pCpu);

void SNCPUSetBank(SNCpuT *pCpu, Uint32 Addr, Uint32 Size, Uint8 *pMem, Bool bRAM);
void SNCPUSetTrap(SNCpuT *pCpu, Uint32 Addr, Uint32 Size, SNCpuReadTrapFuncT pReadTrap, SNCpuWriteTrapFuncT pWriteTrap);
void SNCPUSetMemSpeed(SNCpuT *pCpu, Uint32 Addr, Uint32 Size, Uint32 uCycles);
void SNCPUSetRomSpeed(SNCpuT *pCpu, Uint32 Addr, Uint32 Size, Uint32 uCycles);
void SNCPUMirror24BitBus(SNCpuT *pCpu);

/* SA-1 shared-bus sidecar. Kept outside SNCpuT so sn65816.S offsets stay
   ABI-stable on PS2. */
#define SNCPU_SA1_BUS_EVENT_MAX 256
#define SNCPU_SA1_BUS_TICK_MAX  1024

extern volatile Uint32 g_SNCPU_SA1BusTrackEnabled;
extern volatile Uint32 g_SNCPU_SA1BusEventCount;
extern Uint32 g_SNCPU_SA1BusDroppedEvents;
extern Uint32 g_SNCPU_SA1BusConflictTicks;
extern Uint8 g_SNCPU_SA1HostBusPage[0x1000000u / SNCPU_BANK_SIZE];
extern Uint32 g_SNCPU_SA1BusEventInfo[SNCPU_SA1_BUS_EVENT_MAX];
extern SNCpuT *g_SNCPU_SA1BusHostCpu;
extern SNCpuT *g_SNCPU_SA1ExecCpu;
extern Uint8 *g_SNCPU_SA1IRAM;
extern Uint8 g_SNCPU_SA1CIWP;
extern Uint8 *g_SNCPU_SA1BWRAM;
extern Uint32 g_SNCPU_SA1BWRAMMask;
extern Uint32 g_SNCPU_SA1BWRAMWriteEnabled;
extern Uint32 g_SNCPU_SA1BWRAMProtectedBytes;
extern Uint32 g_SNCPU_SA1BWRAMMap;
extern Uint8 g_SNCPU_SA1BusPenaltyUnits[4][SNCPU_SA1_BUS_UNIT_MAX];
extern Uint32 g_SNCPU_SA1BusDirtyEnd[4];
/* Append a preclassified access. Caller must verify the tracked CPU and
   device mapping. A prefix holds the speed, byte count and bus type. */
static _INLINE void SNCPUSA1BusAppendEvent(Uint32 end, Uint32 prefix)
{
    const Uint32 index = g_SNCPU_SA1BusEventCount;
    if (index >= SNCPU_SA1_BUS_EVENT_MAX) {
        ++g_SNCPU_SA1BusDroppedEvents;
        return;
    }
    g_SNCPU_SA1BusEventInfo[index] = (end & 0xffffu) | prefix;
    g_SNCPU_SA1BusEventCount = index + 1;
}

void SNCPUSA1BusSetHost(SNCpuT *pCpu);
void SNCPUSA1BusSetExecCpu(SNCpuT *pCpu);
void SNCPUSA1BusSetIRAM(Uint8 *pIRAM);
void SNCPUSA1FastMemConfig(Uint8 *pIRAM, Uint8 uCIWP,
                           Uint8 *pBWRAM, Uint32 uBWRAMBytes,
                           Bool bBWRAMWriteEnabled, Uint32 uProtectedBytes,
                           Uint8 uBWRAMMap);
void SNCPUSA1BusTagCpu(SNCpuT *pCpu);
void SNCPUSA1BusBeginLine(void);
void SNCPUSA1BusRecord(SNCpuT *pCpu, Uint32 uAddr, Uint32 uCyclesPerByte, Uint32 nBytes);
void SNCPUSA1BusFinalize(Uint32 uMasterClock);
void SNCPUSA1BusRebuildHistory(void);
Uint32 SNCPUSA1BusPenalty(SNCpuT *pSA1Cpu, Uint32 uAddr, Uint32 uCyclesPerByte);
Uint32 SNCPUSA1BusDMAPenaltyTicks(SNCpuT *pSA1Cpu, Uint8 uSourceDevice, Bool bDestBWRAM);
Uint32 SNCPUSA1BusGetConflictTicks(void);
Uint32 SNCPUSA1BusGetDroppedEvents(void);

Uint8  SNCPUPeek8(SNCpuT *pCpu, Uint32 Addr);
void   SNCPUPeekMem(SNCpuT *pCpu, Uint32 Addr, Uint8 *pBuffer, Uint32 nBytes);

Uint8  SNCPURead8(SNCpuT *pCpu, Uint32 Addr);
Uint16 SNCPURead16(SNCpuT *pCpu, Uint32 Addr);
Uint32 SNCPURead24(SNCpuT *pCpu, Uint32 Addr);
void   SNCPUReadMem(SNCpuT *pCpu, Uint32 Addr, Uint8 *pBuffer, Uint32 nBytes);
void   SNCPUWrite8(SNCpuT *pCpu, Uint32 Addr, Uint8 Data);
void   SNCPUWrite16(SNCpuT *pCpu, Uint32 Addr, Uint16 Data);

void SNCPUPush8(SNCpuT *pCpu, Uint8 Data);
void SNCPUPush16(SNCpuT *pCpu, Uint16 Data);
void SNCPUPush24(SNCpuT *pCpu, Uint32 Data);
Uint8 SNCPUPop8(SNCpuT *pCpu);
Uint16 SNCPUPop16(SNCpuT *pCpu);
Uint32 SNCPUPop24(SNCpuT *pCpu);

Int32 SNCPUDisassemble(SNCpuT *pCpu, Uint32 Addr, Char *pStr, Uint8 *pFlags);

void SNCPUDumpRegs(SNCpuT *pCpu, Char *pStr);

//Int32 SNCPUGetCounter(SNCpuT *pCPU, Int32 iCounter);
void SNCPUResetCounter(SNCpuT *pCPU, Int32 iCounter);
//void SNCPUConsumeCycles(SNCpuT *pCPU, Int32 nCycles);

#define SNCPUConsumeCycles(__pCpu, __nCycles) (__pCpu)->Cycles-=(__nCycles);

void SNCPUSetExecuteFunc(SNCpuExecuteFuncT pFunc);
Bool SNCPUExecute(SNCpuT *pCpu);
Bool SNCPUExecuteOne(SNCpuT *pCpu);
void SNCPUSetDebug(Bool bDebug, Int32 nDebugCycles);

static _INLINE Int32 SNCPUGetCounter(SNCpuT *pCpu, Int32 iCounter)
{
	/* A trap may request dispatch exit before the current instruction has
       finished. Its saved budget is still real time remaining. */
    return pCpu->Counter[iCounter] - pCpu->Cycles - pCpu->nAbortCycles;
}

static _INLINE void SNCPUAddCycles(SNCpuT *pCpu, Int32 nCycles)
{
    pCpu->Cycles += nCycles;
    pCpu->Counter[0] += nCycles;
    pCpu->Counter[1] += nCycles;
    pCpu->Counter[2] += nCycles;
    pCpu->Counter[3] += nCycles;
}

#if defined(__mips__) || defined(SNCPU_SA1_WORD_POLL_TEST)
#ifdef __cplusplus
extern "C" {
#endif
Int32 SNCPUExecute_ASM_SA1Special(SNCpuT *pCpu);
Int32 SNCPUExecute_ASM_SA1NoROM(SNCpuT *pCpu);
typedef struct {
    Uint32 addr,target;
    Uint8 branch,rel,mask,want;
} SNCPUSA1WordPollPair;
typedef struct {
    const Uint8 *mapping;
    Uint32 start,db;
    Uint8 count, dataBytes, loadsAccumulator;
    SNCPUSA1WordPollPair pair[2];
} SNCPUSA1WordPollCache;
/* Execute a trap-free polling slice, including exact bus contention. */
Uint32 SNCPUSA1ExecuteWordPoll(SNCpuT *pCpu, SNCPUSA1WordPollCache *cache);

/* A read-only host polling block already checked against the real mapping.
   The paired executor specializes both CPUs' control-flow at entry, rather
   than re-entering the scheduler for each I-RAM byte. No guest time is lost. */
typedef struct {
    Uint32 pc, addr, target, romPrefix, iramPrefix;
    Uint8 loadBytes, dataBytes, fetchSpeed, dataSpeed;
    Uint8 mask, want, rel, bitTest;
} SNCPUSA1HostPollPair;
typedef struct {
    Uint32 endClock, masterTicks, lastTicks, slices;
    Uint32 retired, pollSlices, reads, wordReads, syncs, nativeStatusWords;
} SNCPUSA1PairedResult;
#if defined(__mips__)
void SNCPUSA1TraceStats(Uint32 *attempts,Uint32 *hits,Uint32 *built,Uint32 *reads);
typedef struct {
    Uint32 lowDelta, highDelta, limit, granted, status, value;
} SNCPUSA1StatusBurst;
Int32 SNCPUExecute_ASM_SA1SpecialBurst(SNCpuT *cpu, SNCPUSA1StatusBurst *burst);
Int32 SNCPUExecute_ASM_SA1NoROMBurst(SNCpuT *cpu, SNCPUSA1StatusBurst *burst);
/* Native SA-1 blocks are opt-in until their whole-path cost and correctness
   beat the existing paired scheduler. Kirby gameplay on the PS2 ELF showed
   real native hits, but the per-slice lookup and exit cost regressed core
   time. Keep the validated paired/trace path as the default. */
#ifndef SNCPU_SA1_NATIVE_JIT
#define SNCPU_SA1_NATIVE_JIT 0
#endif
#if SNCPU_SA1_NATIVE_JIT
/* A bounded, optimization-only negative hint. The upper byte is a
   countdown; lower 24 bits identify the guest PC. A collision or stale
   negative can only select the existing interpreter. */
extern Uint32 g_SNCPU_SA1NativeCooldown[256];
static inline Bool SNCPUSA1NativeShouldProbe(const SNCpuT *cpu)
{
#if SNCPU_SA1_NATIVE_VERIFY
    return TRUE;
#else
    const Uint32 pc=cpu->Regs.rPC&0xffffffu;
    Uint32 *hint=&g_SNCPU_SA1NativeCooldown[(pc^(pc>>8))&255u];
    const Uint32 entry=*hint;
    if ((entry>>24) && (entry&0xffffffu)==pc) {
        *hint=entry-0x01000000u;
        return FALSE;
    }
    return TRUE;
#endif
}
#endif
Uint32 SNCPUSA1ExecuteNative(SNCpuT *cpu);
void SNCPUSA1NativeInvalidate(void);
void SNCPUSA1NativeStats(Uint32 *calls,Uint32 *hits,Uint32 *blocks,Uint32 *retired);
Bool SNCPUSA1ExecutePairedPoll(SNCpuT *host, SNCpuT *sa1,
    const SNCPUSA1WordPollCache *cache, const SNCPUSA1HostPollPair *pairs,
    Uint32 count, Uint32 initialClock, Uint32 remainder, Uint32 lineLimit,
    SNCPUSA1PairedResult *result);
#endif


#ifdef __cplusplus
}
#endif
/* A closed absolute LDA wait uses the same immutable decode and shared
   RAM timing as BIT, while retaining the accumulator and open bus. */
static _INLINE Uint32 SNCPUSA1ExecuteLoadPoll(SNCpuT *cpu,const SNCPUSA1WordPollCache *c,
    Bool atBranch, Uint32 now)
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
    Uint32 clock=now, pc=c->start+(atBranch?3u:0u), p=cpu->Regs.rP;
    Uint32 machine=0, bus=cpu->uOpenBus, a=cpu->Regs.rA.w;
    const Uint32 loopTicks=6u+c->dataBytes;
    const Uint32 loopClocks=loopTicks*SNCPU_CYCLE_FAST;
    const Uint32 romEnd=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM];
    const Uint32 iramEnd=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_IRAM];
    while (clock<limit) {
        if (pc==c->start) {
            /* With both bus rows clear, every full iteration reads the
               same value and takes the same branch. A partial iteration
               still executes at its original instruction boundaries. */
            if (limit-clock>=2u*loopClocks && clock>=romEnd && clock>=iramEnd &&
                (nz&pair->mask)==pair->want) {
                const Uint32 loops=(limit-clock)/loopClocks;
                clock+=loops*loopClocks;
                machine+=loops*loopTicks;
                a=c->dataBytes==2?value:((a&0xff00u)|value);
                p=(p&~(SNCPU_FLAG_N|SNCPU_FLAG_Z))|nz;
                bus=pair->rel;
                if (clock==limit) break;
            }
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

/* A cached, short, trap-free slice needs no decoder stack frame or
   dirty-row lookups.  Every fetch/data byte still pays the exact
   finalized contention penalty. Zero means no architectural change;
   the caller may then use the existing general decoder. Keep the
   same 96-unit final-instruction headroom as the general fast prefix. */
static _INLINE Uint32 SNCPUSA1ExecuteCachedWordPoll(SNCpuT *cpu,
                                                   const SNCPUSA1WordPollCache *c)
{
    const Uint32 start = c->start, initialPC = cpu->Regs.rPC;
    const Uint32 d = initialPC - start;
    const Int32 budget = cpu->Cycles;
    const Int32 now = SNCPUGetCounter(cpu, SNCPU_COUNTER_LINE);
    Uint32 p = cpu->Regs.rP;
    const Uint8 dataBytes = (p & SNCPU_FLAG_M) ? 1u : 2u;
    if (!c->mapping || budget <= 0 || budget > 192 || now < 0 ||
        (Uint32)now > SNCPU_SA1_BUS_UNIT_MAX - 96u - (Uint32)budget ||
        cpu->Regs.rE || cpu->uSignal || cpu->nAbortCycles || !g_SNCPU_SA1IRAM ||
        c->db != cpu->Regs.rDB || c->dataBytes != dataBytes ||
        (d != 0 && d != 3 && (c->count != 2 || (d != 5 && d != 8))))
        return 0;
    const SNCpuBankT *bank = &cpu->Bank[initialPC >> SNCPU_BANK_SHIFT];
    if (bank->pMem != c->mapping || bank->bRAM ||
        bank->uBankCycle != SNCPU_CYCLE_FAST)
        return 0;
    if (c->loadsAccumulator)
        return SNCPUSA1ExecuteLoadPoll(cpu,c,d==3,(Uint32)now);

    const Uint8 *rom = g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_ROM];
    const Uint8 *iram = g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_IRAM];
    const Uint32 limit = (Uint32)now + (Uint32)budget;
    Uint32 clock = (Uint32)now, pc = initialPC, machine = 0;
    Uint32 bus = cpu->uOpenBus;
    const Uint32 acc = cpu->Regs.rA.w;
    do {
        const Uint32 off = pc - start;
        const Uint32 second = off >= 5;
        const SNCPUSA1WordPollPair *pair = &c->pair[second];
        if (off == (second ? 5u : 0u)) {
            const Uint32 addr = pair->addr;
            const Uint32 lo = g_SNCPU_SA1IRAM[addr];
            const Uint32 hi = g_SNCPU_SA1IRAM[addr + 1];
            clock += SNCPU_CYCLE_FAST + rom[clock];
            clock += SNCPU_CYCLE_FAST + rom[clock];
            clock += SNCPU_CYCLE_FAST + rom[clock];
            clock += SNCPU_CYCLE_FAST + iram[clock];
            clock += SNCPU_CYCLE_FAST + iram[clock];
            machine += 5; bus = hi; pc += 3;
            p = (p & ~(SNCPU_FLAG_N | SNCPU_FLAG_V | SNCPU_FLAG_Z)) |
                (hi & (SNCPU_FLAG_N | SNCPU_FLAG_V)) |
                (((lo | (hi << 8)) & acc) ? 0 : SNCPU_FLAG_Z);
            if (clock >= limit) break;
        }
        clock += SNCPU_CYCLE_FAST + rom[clock];
        clock += SNCPU_CYCLE_FAST + rom[clock];
        machine += 2; bus = pair->rel;
        if ((p & pair->mask) == pair->want) {
            clock += SNCPU_CYCLE_FAST; ++machine; pc = pair->target;
        } else pc += 2;
        if (pc != start && (c->count != 2 || pc != start + 5)) break;
    } while (clock < limit);

    const Uint32 elapsed = clock - (Uint32)now;
    cpu->Cycles -= (Int32)elapsed;
    cpu->uCpuCycleCount += machine;
    cpu->Regs.rPC = pc; cpu->Regs.rP = (Uint8)p; cpu->uOpenBus = (Uint8)bus;
    if (p & SNCPU_FLAG_X) { cpu->Regs.rX.w &= 0xff; cpu->Regs.rY.w &= 0xff; }
    g_SNCPU_SA1BusConflictTicks +=
        (elapsed - machine * SNCPU_CYCLE_FAST) / SNCPU_CYCLE_FAST;
    return machine;
}

#if defined(__mips__)
static _INLINE Bool SNCPUSA1CanOmitROMChecks(SNCpuT *pCpu)
{
    const Uint32 end = g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM];
    const Int32 line = SNCPUGetCounter(pCpu, SNCPU_COUNTER_LINE);
    /* Bus rows are finalized before dispatch and immutable while the
       cartridge CPU executes. Its bus clock cannot go backwards. */
    return end == 0 || (line >= 0 && (Uint32)line >= end);
}
static _INLINE Int32 SNCPUExecute_ASM_SA1Dispatch(SNCpuT *pCpu)
{
    return SNCPUSA1CanOmitROMChecks(pCpu)
        ? SNCPUExecute_ASM_SA1NoROM(pCpu)
        : SNCPUExecute_ASM_SA1Special(pCpu);
}
#endif
#endif

#endif

