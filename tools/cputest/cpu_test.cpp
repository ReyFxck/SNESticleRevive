/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Exercises cpu test behavior in the cputest regression suite.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

extern "C" {
#include "types.h"
#include "sncpu.h"
#include "sncpu_c.h"
}

static Uint32 g_TrapReadAddress;
static Uint32 g_TrapWriteAddress;
static Uint8 g_TrapWriteData;
static Uint8 g_TrapObservedBus;

extern "C" Uint8 SNCPU_TRAPFUNC TestTrapRead(SNCpuT *, Uint32 address)
{
	g_TrapReadAddress = address;
	return 0xA5;
}

extern "C" void SNCPU_TRAPFUNC TestTrapWrite(SNCpuT *, Uint32 address,
	Uint8 data)
{
	g_TrapWriteAddress = address;
	g_TrapWriteData = data;
}

extern "C" Uint8 SNCPU_TRAPFUNC TestOpenBusRead(SNCpuT *cpu, Uint32)
{
	g_TrapObservedBus = cpu->uOpenBus;
	return cpu->uOpenBus;
}

extern "C" void SNCPU_TRAPFUNC TestOpenBusWrite(SNCpuT *cpu, Uint32, Uint8)
{
	g_TrapObservedBus = cpu->uOpenBus;
}

static bool CheckSoftReset(SNCpuT *cpu, Uint8 *memory)
{
    bool ok = true;
    memory[SNCPU_VECTOR_RESET] = 0x34;
    memory[SNCPU_VECTOR_RESET+1] = 0x82;
    for (unsigned i=0;i<256;++i)
    {
        cpu->Regs.rA.w = 0x4321;
        cpu->Regs.rX.w = (Uint16)(0x8000 | i);
        cpu->Regs.rY.w = (Uint16)(0xff00 | (255-i));
        cpu->Regs.rS.w = (Uint16)(0x4200 | i);
        cpu->Regs.rDP = 0x1234;
        cpu->Regs.rDB = 0x7e0000;
        cpu->Regs.rPC = 0x123456;
        cpu->Regs.rP = 0xff;
        cpu->Regs.rE = 0;
        cpu->uSignal = SNCPU_SIGNAL_IRQ | SNCPU_SIGNAL_NMIEDGE;
        cpu->nAbortCycles = 42;
        cpu->uNmiDmaDelay = 24;
        cpu->uIrqPending = 1;
        SNCPUReset(cpu,FALSE);
        ok &= cpu->Regs.rDP == 0 && cpu->Regs.rDB == 0 &&
              cpu->Regs.rX.w == i && cpu->Regs.rY.w == 255-i &&
              cpu->Regs.rS.w == (0x100 | i) &&
              cpu->Regs.rPC == 0x8234 && cpu->Regs.rE == 1 &&
              cpu->Regs.rP == (SNCPU_FLAG_M|SNCPU_FLAG_X|SNCPU_FLAG_I) &&
              cpu->Regs.rA.w == 0x4321 && !cpu->uSignal &&
              !cpu->uNmiDmaDelay && !cpu->uIrqPending && !cpu->nAbortCycles;
    }
    std::printf("CPU soft reset: 256 cases %s\n",ok?"PASS":"FAIL");
    return ok;
}

struct TimedBusAccess {
    Uint32 Addr, Clock, Machine;
    Uint8 Data;
    bool Write;
};
static std::vector<TimedBusAccess> g_TimedBus;
static Uint8 *g_TimedMem;
static bool g_AbortTimedWrite;
static Uint8 TimedRead(SNCpuT *cpu, Uint32 addr)
{
    g_TimedBus.push_back({addr,(Uint32)SNCPUGetCounter(cpu,SNCPU_COUNTER_LINE),
                         cpu->uCpuCycleCount,cpu->uOpenBus,false});
    return g_TimedMem[addr];
}
static void TimedWrite(SNCpuT *cpu, Uint32 addr, Uint8 data)
{
    g_TimedBus.push_back({addr,(Uint32)SNCPUGetCounter(cpu,SNCPU_COUNTER_LINE),
                         cpu->uCpuCycleCount,data,true});
    g_TimedMem[addr]=data;
    if (g_AbortTimedWrite) SNCPUAbort(cpu);
}
static bool CheckTimedWordBus(SNCpuT *cpu, Uint8 *memory)
{
    bool ok=true;
    g_TimedMem=memory;
    SNCPUSetTrap(cpu,0x2000,SNCPU_BANK_SIZE,TimedRead,TimedWrite);
    SNCPUSetMemSpeed(cpu,0x2000,SNCPU_BANK_SIZE,8);
    unsigned cases=0;
    struct Case { Uint8 op; unsigned pc, dp, bytes; bool write, fetch; };
    const Case tests[]={
        {0xa5,0x8000,0x2100,2,false,false}, // direct word
        {0x85,0x8000,0x2100,2,true,false},
        {0xad,0x8000,0,2,false,false},      // absolute word
        {0x8d,0x8000,0,2,true,false},
        {0xa1,0x8000,0x2100,2,false,false}, // indexed indirect pointer
        {0xb2,0x8000,0x2100,2,false,false},
        {0xa7,0x8000,0x2100,3,false,false}, // long pointer
        {0xa9,0x2200,0,3,false,true},      // opcode + word operand
        {0x5c,0x2200,0,4,false,true}       // opcode + long operand
    };
    for (const Case &test : tests)
    for (unsigned offset : {0x34u,0xfeu,0xffu})
    {
        cpu->Regs.rA.w=0x1234;cpu->Regs.rX.w=0;cpu->Regs.rY.w=0;
        cpu->Regs.rPC=test.pc;cpu->Regs.rE=0;cpu->Regs.rP=SNCPU_FLAG_I;
        cpu->Regs.rDP=test.dp;cpu->Regs.rDB=0;cpu->Regs.rS.w=0x1ff;
        cpu->Cycles=1;cpu->uSignal=0;cpu->uIrqPending=cpu->uNmiDmaDelay=0;
        cpu->uCpuCycleCount=0;cpu->Counter[SNCPU_COUNTER_LINE]=1;
        memory[test.pc]=test.op;
        memory[test.pc+1]=(Uint8)offset;
        memory[test.pc+2]=0x21;memory[test.pc+3]=0x00;
        unsigned addr=0x2100+offset;
        if (!test.fetch) { memory[addr]=0x00;memory[addr+1]=0x40;memory[addr+2]=0x00; }
        g_TimedBus.clear();
        SNCPUExecuteOne(cpu);
        if(g_TimedBus.size()!=test.bytes){ok=false;continue;}
        for(unsigned i=0;i<g_TimedBus.size();++i)
        {
            const TimedBusAccess &a=g_TimedBus[i];
            ok &= a.Addr==(test.fetch?test.pc:addr)+i && a.Write==test.write;
            if(i) {
                ok &= a.Clock==g_TimedBus[i-1].Clock+8;
                ok &= a.Machine==g_TimedBus[i-1].Machine+1;
            }
            if(test.write) ok &= a.Data==(i?0x12:0x34);
        }
        ++cases;
    }
    // STA $2134 with an abort in both callbacks. The second byte must
    // still see its own clock, and the scheduler gets the real remainder.
    g_AbortTimedWrite=true;
    for (unsigned budget : {27u,100u,1000u})
    {
        cpu->Regs.rPC=0x8000;cpu->Regs.rP=SNCPU_FLAG_I;cpu->Regs.rE=0;
        cpu->Regs.rA.w=0x1234;cpu->Regs.rDB=0;
        cpu->Cycles=budget;cpu->Counter[SNCPU_COUNTER_LINE]=budget;
        cpu->uSignal=0;cpu->uCpuCycleCount=0;
        // STA abs costs three fast fetches plus two slow I/O writes.
        memory[0x8000]=0x8d;memory[0x8001]=0x34;memory[0x8002]=0x21;
        memory[0x8003]=0xea;
        g_TimedBus.clear();
        ok &= !SNCPUExecute(cpu);
        ok &= g_TimedBus.size()==2 && cpu->Regs.rPC==0x8003 &&
              cpu->Cycles==(Int32)budget-34 && cpu->nAbortCycles==0 &&
              cpu->uCpuCycleCount==5;
        if (g_TimedBus.size()==2)
            ok &= g_TimedBus[0].Clock==26 && g_TimedBus[1].Clock==34 &&
                  g_TimedBus[0].Machine==4 && g_TimedBus[1].Machine==5;
        ++cases;
    }
    g_AbortTimedWrite=false;
    SNCPUSetBank(cpu,0x2000,SNCPU_BANK_SIZE,memory+0x2000,TRUE);
    SNCPUSetMemSpeed(cpu,0x2000,SNCPU_BANK_SIZE,SNCPU_CYCLE_FAST);
    SNCPUMirror24BitBus(cpu);
    std::printf("CPU word/long per-byte bus timing: %u cases %s\n",cases,ok?"PASS":"FAIL");
    return ok;
}

static bool CheckOpenBus(SNCpuT *cpu, Uint8 *memory)
{
	bool ok = true;
	Uint8 block[3];

	memory[0x1000] = 0x5A;
	memory[0x1001] = 0xC7;
	memory[0x1002] = 0x3D;
	cpu->uOpenBus = 0;
	ok &= SNCPURead8(cpu, 0x1000) == 0x5A && cpu->uOpenBus == 0x5A;

	SNCPUWrite8(cpu, 0x1000, 0xA6);
	ok &= memory[0x1000] == 0xA6 && cpu->uOpenBus == 0xA6;

	SNCPUReadMem(cpu, 0x1000, block, sizeof(block));
	ok &= block[0] == 0xA6 && block[1] == 0xC7 && block[2] == 0x3D;
	ok &= cpu->uOpenBus == 0x3D;

	/* A trapped open-bus read must observe the byte from the previous bus
	   cycle; the generic reader latches the device response only afterwards. */
	SNCPUSetTrap(cpu, 0x2000, SNCPU_BANK_SIZE, TestOpenBusRead, TestOpenBusWrite);
	cpu->uOpenBus = 0x6B;
	g_TrapObservedBus = 0;
	ok &= SNCPURead8(cpu, 0x2345) == 0x6B;
	ok &= g_TrapObservedBus == 0x6B && cpu->uOpenBus == 0x6B;

	/* Writes drive the new byte before the addressed device handles them. */
	g_TrapObservedBus = 0;
	SNCPUWrite8(cpu, 0x2345, 0x9C);
	ok &= g_TrapObservedBus == 0x9C && cpu->uOpenBus == 0x9C;

	/* A normal trapped device response becomes the next open-bus value. */
	SNCPUSetTrap(cpu, 0x2000, SNCPU_BANK_SIZE, TestTrapRead, TestTrapWrite);
	cpu->uOpenBus = 0x11;
	ok &= SNCPURead8(cpu, 0x2345) == 0xA5 && cpu->uOpenBus == 0xA5;

	/* Restore the test RAM bank for the instruction suite. */
	SNCPUSetBank(cpu, 0x2000, SNCPU_BANK_SIZE, memory + 0x2000, TRUE);
	SNCPUSetMemSpeed(cpu, 0x2000, SNCPU_BANK_SIZE, SNCPU_CYCLE_FAST);
	SNCPUMirror24BitBus(cpu);

	std::printf("CPU open bus: %s\n", ok ? "PASS" : "FAIL");
	return ok;
}

static bool Check24BitBusWrap(SNCpuT *cpu, Uint8 *memory)
{
	bool ok = true;

	memory[0x0123] = 0x5A;
	ok &= SNCPURead8(cpu, 0x1000123) == 0x5A;
	SNCPUWrite8(cpu, 0x1000123, 0xC3);
	ok &= memory[0x0123] == 0xC3;
    ok &= SNCPUPeek8(cpu, 0xff000123u)==0xC3;
    ok &= SNCPURead8(cpu, 0xff000123u)==0xC3;
    SNCPUWrite8(cpu,0xff000123u,0x5A);
    ok &= memory[0x0123]==0x5A;
    memory[0x101]=0x78; memory[0x102]=0x56; memory[0x103]=0x34;
    ok &= SNCPURead16(cpu,0xff000101)==0x5678 && cpu->uOpenBus==0x56;
    ok &= SNCPURead24(cpu,0x1000101)==0x345678 && cpu->uOpenBus==0x34;
    SNCPUWrite16(cpu,0x1000101,0xabcd);
    ok &= memory[0x101]==0xcd && memory[0x102]==0xab && cpu->uOpenBus==0xab;
    memory[0x1fff]=0x22; memory[0x2000]=0x33; memory[0x2001]=0x44;
    ok &= SNCPURead24(cpu,0x1fff)==0x443322 && cpu->uOpenBus==0x44;
    memory[0xffffff]=0x34; memory[0]=0x12; memory[1]=0x56;
    ok &= SNCPURead16(cpu,0xffffff)==0x1234;
    ok &= SNCPURead24(cpu,0xffffff)==0x561234;
    Uint8 wrapped[3];
    SNCPUReadMem(cpu,0xffffffffu,wrapped,3);
    ok &= wrapped[0]==0x34 && wrapped[1]==0x12 && wrapped[2]==0x56;
    SNCPUWrite16(cpu,0xffffff,0xABCD);
    ok &= memory[0xffffff]==0xCD && memory[0]==0xAB;
    memory[0xffffff]=memory[0]=memory[1]=0;

	/* The overflow page must also forward I/O/trap accesses with the masked
	   24-bit address, rather than exposing $100:xxxx to the device. */
	SNCPUSetTrap(cpu, 0x2000, SNCPU_BANK_SIZE, TestTrapRead, TestTrapWrite);
	SNCPUMirror24BitBus(cpu);
	g_TrapReadAddress = 0xFFFFFFFF;
	g_TrapWriteAddress = 0xFFFFFFFF;
	g_TrapWriteData = 0;
	ok &= SNCPURead8(cpu, 0x1002345) == 0xA5;
	ok &= g_TrapReadAddress == 0x2345;
	SNCPUWrite8(cpu, 0x1002345, 0x7E);
	ok &= g_TrapWriteAddress == 0x2345 && g_TrapWriteData == 0x7E;

	SNCPUSetBank(cpu, 0x2000, SNCPU_BANK_SIZE, memory + 0x2000, TRUE);
	SNCPUSetMemSpeed(cpu, 0x2000, SNCPU_BANK_SIZE, SNCPU_CYCLE_FAST);
	SNCPUMirror24BitBus(cpu);
	memory[0x0123] = 0;

	std::printf("24-bit bus wrap: %s\n", ok ? "PASS" : "FAIL");
	return ok;
}

static bool CheckInterruptSemantics(SNCpuT *cpu, Uint8 *memory)
{
	bool ok = true;

	/* Emulation NMI: two-byte PC + status, I set, D cleared, 7 cycles. */
	memory[SNCPU_VECTORE_NMI] = 0x34;
	memory[SNCPU_VECTORE_NMI + 1] = 0x12;
	cpu->Regs.rPC = 0x12ABCD;
	cpu->Regs.rS.w = 0x01FF;
	cpu->Regs.rP = SNCPU_FLAG_M | SNCPU_FLAG_X | SNCPU_FLAG_D | SNCPU_FLAG_C;
	cpu->Regs.rE = 1;
	cpu->uSignal = 0;
	cpu->Cycles = 1000;
	SNCPUNMI(cpu);
	ok &= cpu->Regs.rPC == 0x001234;
	ok &= cpu->Regs.rS.w == 0x01FC;
	ok &= memory[0x01FF] == 0xAB && memory[0x01FE] == 0xCD;
	ok &= memory[0x01FD] == (SNCPU_FLAG_M | SNCPU_FLAG_D | SNCPU_FLAG_C);
	ok &= (cpu->Regs.rP & (SNCPU_FLAG_I | SNCPU_FLAG_D)) == SNCPU_FLAG_I;
	ok &= cpu->Cycles == 1000 - (5 * SNCPU_CYCLE_SLOW + 2 * SNCPU_CYCLE_FAST);

	/* Native IRQ: bank + PC + status, 8 cycles. */
	memory[SNCPU_VECTOR_IRQ] = 0x78;
	memory[SNCPU_VECTOR_IRQ + 1] = 0x56;
	cpu->Regs.rPC = 0x56ABCD;
	cpu->Regs.rS.w = 0x0200;
	cpu->Regs.rP = SNCPU_FLAG_D | SNCPU_FLAG_C;
	cpu->Regs.rE = 0;
	cpu->uSignal = SNCPU_SIGNAL_IRQ;
	cpu->Cycles = 1000;
	SNCPUIRQ(cpu);
	ok &= cpu->Regs.rPC == 0x005678;
	ok &= cpu->Regs.rS.w == 0x01FC;
	ok &= memory[0x0200] == 0x56 && memory[0x01FF] == 0xAB;
	ok &= memory[0x01FE] == 0xCD && memory[0x01FD] == (SNCPU_FLAG_D | SNCPU_FLAG_C);
	ok &= (cpu->Regs.rP & (SNCPU_FLAG_I | SNCPU_FLAG_D)) == SNCPU_FLAG_I;
	ok &= cpu->Cycles == 1000 - (6 * SNCPU_CYCLE_SLOW + 2 * SNCPU_CYCLE_FAST);

	/* SA-1 may replace the S-CPU vectors. The explicit-vector entry must
	   preserve interrupt semantics without consulting the normal ROM vector. */
	memory[SNCPU_VECTORE_NMI] = 0x11;
	memory[SNCPU_VECTORE_NMI + 1] = 0x22;
	cpu->Regs.rPC = 0x34CDEF;
	cpu->Regs.rS.w = 0x01FF;
	cpu->Regs.rP = SNCPU_FLAG_M | SNCPU_FLAG_X | SNCPU_FLAG_D | SNCPU_FLAG_C;
	cpu->Regs.rE = 1;
	cpu->uSignal = 0;
	cpu->Cycles = 1000;
	SNCPUNMIToVector(cpu, 0xBEEF);
	ok &= cpu->Regs.rPC == 0x00BEEF;
	ok &= cpu->Regs.rS.w == 0x01FC;
	ok &= memory[0x01FF] == 0xCD && memory[0x01FE] == 0xEF;
	ok &= (cpu->Regs.rP & (SNCPU_FLAG_I | SNCPU_FLAG_D)) == SNCPU_FLAG_I;
	ok &= cpu->Cycles == 1000 - (5 * SNCPU_CYCLE_SLOW + 2 * SNCPU_CYCLE_FAST);

	memory[SNCPU_VECTOR_IRQ] = 0x33;
	memory[SNCPU_VECTOR_IRQ + 1] = 0x44;
	cpu->Regs.rPC = 0x56ABCD;
	cpu->Regs.rS.w = 0x0200;
	cpu->Regs.rP = SNCPU_FLAG_D | SNCPU_FLAG_C;
	cpu->Regs.rE = 0;
	cpu->uSignal = SNCPU_SIGNAL_IRQ;
	cpu->Cycles = 1000;
	SNCPUIRQToVector(cpu, 0xCAFE);
	ok &= cpu->Regs.rPC == 0x00CAFE;
	ok &= cpu->Regs.rS.w == 0x01FC;
	ok &= memory[0x0200] == 0x56 && memory[0x01FF] == 0xAB;
	ok &= memory[0x01FE] == 0xCD;
	ok &= (cpu->Regs.rP & (SNCPU_FLAG_I | SNCPU_FLAG_D)) == SNCPU_FLAG_I;
	ok &= cpu->Cycles == 1000 - (6 * SNCPU_CYCLE_SLOW + 2 * SNCPU_CYCLE_FAST);

	/* An asserted but masked IRQ still releases WAI without taking a vector. */
	/* The architectural PC has already advanced past WAI while halted. */
	cpu->Regs.rPC = 0x008001;
	cpu->Regs.rS.w = 0x01AA;
	cpu->Regs.rP = SNCPU_FLAG_M | SNCPU_FLAG_X | SNCPU_FLAG_I;
	cpu->Regs.rE = 1;
	cpu->uSignal = SNCPU_SIGNAL_IRQ | SNCPU_SIGNAL_WAI;
	cpu->Cycles = 1000;
	SNCPUIRQ(cpu);
	ok &= cpu->Regs.rPC == 0x008001;
	ok &= cpu->Regs.rS.w == 0x01AA;
	ok &= !(cpu->uSignal & SNCPU_SIGNAL_WAI);
	ok &= cpu->Cycles == 1000;

	/* Clearing RDNMI or disabling NMI lowers the input line, but must not
	   cancel an edge which the CPU has already latched. */
	cpu->uSignal = 0;
	SNCPUSignalNMI(cpu, 1);
	ok &= (cpu->uSignal & (SNCPU_SIGNAL_NMI | SNCPU_SIGNAL_NMIEDGE)) ==
		(SNCPU_SIGNAL_NMI | SNCPU_SIGNAL_NMIEDGE);
	SNCPUSignalNMI(cpu, 0);
	ok &= !(cpu->uSignal & SNCPU_SIGNAL_NMI);
	ok &= (cpu->uSignal & SNCPU_SIGNAL_NMIEDGE) != 0;

	/* WAI and STP are four-cycle instructions and leave architectural PC
	   pointing at the following opcode.  IRQ wakes WAI without an extra PC
	   increment; STP records a reset-only halt. */
	const Uint32 haltPc = 0x008100;
	memory[haltPc] = 0xCB;
	cpu->Regs.rPC = haltPc;
	cpu->Regs.rP = SNCPU_FLAG_M | SNCPU_FLAG_X | SNCPU_FLAG_I;
	cpu->Regs.rE = 1;
	cpu->uSignal = 0;
	cpu->Cycles = 1000;
	cpu->uTestCycles = 0;
	SNCPUExecuteOne(cpu);
	ok &= cpu->Regs.rPC == haltPc + 1;
	ok &= (cpu->uSignal & SNCPU_SIGNAL_WAI) != 0;
	ok &= cpu->uTestCycles == 4;
	SNCPUSignalIRQ(cpu, 1);
	SNCPUIRQ(cpu);
	ok &= cpu->Regs.rPC == haltPc + 1;
	ok &= !(cpu->uSignal & SNCPU_SIGNAL_WAI);

	memory[haltPc] = 0xDB;
	cpu->Regs.rPC = haltPc;
	cpu->uSignal = 0;
	cpu->Cycles = 1000;
	cpu->uTestCycles = 0;
	SNCPUExecuteOne(cpu);
	ok &= cpu->Regs.rPC == haltPc + 1;
	ok &= (cpu->uSignal & SNCPU_SIGNAL_STP) != 0;
	ok &= cpu->uTestCycles == 4;

	/* An IRQ already asserted while I=1 must be taken immediately after CLI
	   unmasks it, not after the interpreter burns the rest of its scanline. */
	memory[haltPc] = 0x58; /* CLI */
	memory[haltPc + 1] = 0xEA;
	cpu->Regs.rPC = haltPc;
	cpu->Regs.rP = SNCPU_FLAG_M | SNCPU_FLAG_X | SNCPU_FLAG_I;
	cpu->Regs.rE = 1;
	cpu->uSignal = SNCPU_SIGNAL_IRQ;
	cpu->Cycles = 100;
	cpu->uTestCycles = 0;
	SNCPUExecute(cpu);
	ok &= cpu->Regs.rPC == haltPc + 1;
	ok &= !(cpu->Regs.rP & SNCPU_FLAG_I);
	ok &= cpu->Cycles == 100 - 2 * SNCPU_CYCLE_FAST;
	ok &= cpu->uTestCycles == 2;

	/* Aero 2's line-zero V-IRQ must let two polling opcodes retire before
	   the opcode-based core vectors.  The delay is bypassed for an existing
	   WAI and is discarded when the IRQ line is lowered. */
	memory[haltPc] = 0xEA;
	memory[haltPc + 1] = 0xEA;
	memory[haltPc + 2] = 0xEA;
	cpu->Regs.rPC = haltPc;
	cpu->Regs.rP = SNCPU_FLAG_M | SNCPU_FLAG_X;
	cpu->Regs.rE = 1;
	cpu->uSignal = 0;
	cpu->Cycles = 100;
	cpu->uTestCycles = 0;
	SNCPUSetIRQDelay(cpu, 2);
	SNCPUSignalIRQ(cpu, 1);
	ok &= SNCPUExecuteIRQDelay(cpu);
	ok &= cpu->Regs.rPC == haltPc + 1 && cpu->uIrqPending == 1;
	ok &= SNCPUExecuteIRQDelay(cpu);
	ok &= cpu->Regs.rPC == haltPc + 2 && cpu->uIrqPending == 0;
	ok &= !SNCPUExecuteIRQDelay(cpu);

	cpu->uSignal = SNCPU_SIGNAL_IRQ | SNCPU_SIGNAL_WAI;
	SNCPUSetIRQDelay(cpu, 2);
	ok &= !SNCPUExecuteIRQDelay(cpu) && cpu->uIrqPending == 0;
	SNCPUIRQ(cpu);
	ok &= !(cpu->uSignal & SNCPU_SIGNAL_WAI);

	SNCPUSetIRQDelay(cpu, 2);
	SNCPUSignalIRQ(cpu, 0);
	ok &= cpu->uIrqPending == 0;

	/* Multiple IRQ assertions from one trap must preserve the first abort budget. */
	cpu->bRunning = TRUE;
	cpu->Cycles = 123;
	cpu->nAbortCycles = 0;
	SNCPUSignalIRQ(cpu, 1);
	SNCPUSignalIRQ(cpu, 1);
	ok &= cpu->Cycles == 0 && cpu->nAbortCycles == 123;
	cpu->bRunning = FALSE;
	cpu->nAbortCycles = 0;

	memory[SNCPU_VECTORE_NMI] = memory[SNCPU_VECTORE_NMI + 1] = 0;
	memory[SNCPU_VECTOR_IRQ] = memory[SNCPU_VECTOR_IRQ + 1] = 0;
	memory[0x01FD] = memory[0x01FE] = memory[0x01FF] = memory[0x0200] = 0;
	memory[haltPc] = memory[haltPc + 1] = 0;
	cpu->uSignal = 0;
	std::printf("interrupt semantics: %s\n", ok ? "PASS" : "FAIL");
	return ok;
}

static bool CheckBlockMove(SNCpuT *cpu, Uint8 *memory)
{
	bool ok = true;
	const Uint32 pc = 0x008000;

	memory[pc + 0] = 0x54; /* MVN destination, source */
	memory[pc + 1] = 0x02;
	memory[pc + 2] = 0x01;
	memory[0x01FFFE] = 0x11;
	memory[0x01FFFF] = 0x22;
	memory[0x010000] = 0x33;
	cpu->Regs.rPC = pc;
	cpu->Regs.rA.w = 2; /* A+1 bytes */
	cpu->Regs.rX.w = 0xFFFE;
	cpu->Regs.rY.w = 0x0100;
	cpu->Regs.rS.w = 0x01FF;
	cpu->Regs.rP = SNCPU_FLAG_M; /* native, 16-bit indexes */
	cpu->Regs.rE = 0;
	cpu->uSignal = 0;
	cpu->Cycles = 1000;

	for (unsigned i = 0; i < 3; i++)
	{
		cpu->uTestCycles = 0;
		SNCPUExecuteOne(cpu);
		ok &= cpu->uTestCycles == 7;
		ok &= (cpu->Regs.rPC & 0xFFFFFF) == (i == 2 ? pc + 3 : pc);
	}
	ok &= cpu->Regs.rA.w == 0xFFFF;
	ok &= cpu->Regs.rX.w == 0x0001 && cpu->Regs.rY.w == 0x0103;
	ok &= cpu->Regs.rDB == 0x020000;
	ok &= memory[0x020100] == 0x11;
	ok &= memory[0x020101] == 0x22;
	ok &= memory[0x020102] == 0x33;

	memory[pc + 0] = memory[pc + 1] = memory[pc + 2] = 0;
	memory[0x01FFFE] = memory[0x01FFFF] = memory[0x010000] = 0;
	memory[0x020100] = memory[0x020101] = memory[0x020102] = 0;
	std::printf("interruptible MVN: %s\n", ok ? "PASS" : "FAIL");
	return ok;
}

/* Block moves refetch within PB even if operands span its boundary. */
static bool CheckBlockMoveBoundaries(SNCpuT *cpu, Uint8 *memory)
{
    bool ok = true;
    const Uint32 pcs[] = {0x019FFD,0x019FFE,0x019FFF,0x01FFFD,0x01FFFE,0x01FFFF};
    unsigned cases = 0;
    for (Uint32 pc : pcs) for (unsigned op : {0x44u,0x54u})
        for (unsigned e : {0u,1u}) for (unsigned count : {0u,1u,2u}) {
            Uint32 pb=pc&0xFF0000;
            auto addr=[&](unsigned i){return pb|((pc+i)&0xFFFF);};
            memory[addr(0)]=op; memory[addr(1)]=0x02; memory[addr(2)]=0x03;
            cpu->Regs.rPC=pc; cpu->Regs.rA.w=count; cpu->Regs.rX.w=0x40;
            cpu->Regs.rY.w=0x50; cpu->Regs.rS.w=0x1ff;
            cpu->Regs.rP=e?0x34:0x04; cpu->Regs.rE=e;
            cpu->uSignal=0; cpu->Cycles=1000;
            int step=op==0x54?1:-1;
            for(unsigned i=0;i<=count;i++) memory[0x030040+step*(int)i]=0x81+i;
            for(unsigned i=0;i<=count;i++) {
                SNCPUExecuteOne(cpu);
                ok &= cpu->Regs.rPC==(i==count?addr(3):pc);
                ok &= memory[0x020050+step*(int)i]==0x81+i;
            }
            ok &= cpu->Regs.rA.w==0xffff;
            for(unsigned i=0;i<=count;i++) {
                memory[0x030040+step*(int)i]=0;
                memory[0x020050+step*(int)i]=0;
            }
            for(unsigned i=0;i<3;i++) memory[addr(i)]=0;
            cases++;
        }
    std::printf("block move PC/page wrap: %u cases %s\n",cases,ok?"PASS":"FAIL");
    return ok;
}

/* Independent expected state and cycle counts for the CPU ROM failures.
   Pointer reads must stay in the correct page; a native pointer wraps only
   at the bank boundary. Exercise both reading and writing (dp,X). */
static bool CheckAddressingAndReturns(SNCpuT *cpu, Uint8 *memory)
{
    bool ok = true;
    unsigned cases = 0;
    struct PointerCase { unsigned e, dp, x, operand, low, high; };
    const PointerCase pointers[] = {
        {1,0x0100,0x10,0xef,0x01ff,0x0100},
        {1,0x011a,0xee,0xf7,0x02ff,0x0200},
        {1,0xff00,0x10,0xef,0xffff,0xff00},
        {1,0x0100,0x10,0xee,0x01fe,0x01ff},
        {0,0x0100,0x10,0xef,0x01ff,0x0200},
        {0,0x011a,0xee,0xf7,0x02ff,0x0300},
        {0,0xff00,0x10,0xef,0xffff,0x0000},
    };
    const Uint32 pc = 0x018000;
    for (const auto &t : pointers) for (unsigned op : {0xa1u,0x81u,0x61u}) {
        // Distinct high-byte values in all candidate pages to catch bad reads.
        unsigned next=(t.low+1)&0xffff, page=t.low&0xff00;
        memory[next]=0x56; memory[page]=0x56;
        memory[t.low]=0x34; memory[t.high]=0x12;
        memory[0x7f1234]=0xed; memory[0x7f5634]=0x97;
        memory[pc]=op; memory[pc+1]=t.operand;
        cpu->Regs.rPC=pc; cpu->Regs.rDP=t.dp; cpu->Regs.rX.w=t.x;
        cpu->Regs.rY.w=0; cpu->Regs.rDB=0x7f0000;
        cpu->Regs.rA.w=0x1112; cpu->Regs.rS.w=0x1ff;
        cpu->Regs.rE=t.e; cpu->Regs.rP=0x31;
        cpu->uSignal=0; cpu->Cycles=1000; cpu->uTestCycles=0;
        SNCPUExecuteOne(cpu);
        unsigned expected=op==0xa1?0x11ed:op==0x61?0x1100:0x1112;
        unsigned flags=op==0xa1?0xb1:op==0x61?0x33:0x31;
        ok &= cpu->Regs.rA.w==expected && cpu->Regs.rP==flags;
        ok &= cpu->Regs.rPC==pc+2 && cpu->uTestCycles==6+bool(t.dp&0xff);
        ok &= memory[0x7f1234]==(op==0x81?0x12:0xed);
        ok &= memory[0x7f5634]==0x97;
        memory[next]=memory[page]=memory[t.low]=memory[t.high]=0;
        memory[0x7f1234]=memory[0x7f5634]=0;
        ++cases;
    }
    for(unsigned e : {0u,1u}) for(unsigned bank : {0u,0x7eu,0xffu})
    for(unsigned ret : {0x1234u,0xffffu}) {
        memory[pc]=0x6b;
        memory[0x1f0]=ret; memory[0x1f1]=ret>>8; memory[0x1f2]=bank;
        cpu->Regs.rPC=pc; cpu->Regs.rS.w=0x1ef;
        cpu->Regs.rP=0x34; cpu->Regs.rE=e; cpu->uSignal=0;
        cpu->Cycles=1000; cpu->uTestCycles=0;
        SNCPUExecuteOne(cpu);
        ok &= cpu->Regs.rPC==((bank<<16)|((ret+1)&0xffff));
        ok &= cpu->Regs.rS.w==0x1f2 && cpu->uTestCycles==6;
        ++cases;
    }
    for(unsigned e : {0u,1u}) {
        memory[pc]=0xfc; memory[pc+1]=memory[pc+2]=0xff;
        memory[0x010080]=0x00; memory[0x010081]=0x90;
        memory[0x00ff]=memory[0x0100]=memory[0x01ff]=0;
        cpu->Regs.rPC=pc; cpu->Regs.rX.w=0x81; cpu->Regs.rS.w=0x100;
        cpu->Regs.rP=0x34; cpu->Regs.rE=e; cpu->uSignal=0;
        cpu->Cycles=1000; cpu->uTestCycles=0;
        SNCPUExecuteOne(cpu);
        ok &= cpu->Regs.rPC==0x019000;
        ok &= cpu->Regs.rS.w==(e?0x1fe:0x00fe) && cpu->uTestCycles==8;
        ok &= memory[0x100]==0x80 && memory[0xff]==0x02 && memory[0x1ff]==0;
        ++cases;
    }
    memory[pc]=memory[pc+1]=memory[pc+2]=0;
    memory[0x1f0]=memory[0x1f1]=memory[0x1f2]=0;
    memory[0x010080]=memory[0x010081]=0;
    memory[0xff]=memory[0x100]=memory[0x1ff]=0;
    std::printf("DPX/RTL/JSR addressing and stack: %u cases %s\n",cases,ok?"PASS":"FAIL");
    return ok;
}

static unsigned ParseNumber(const std::string &text)
{
	return (unsigned)std::strtoul(text.c_str(), NULL, 10);
}

static void Split(const std::string &text, char separator,
	std::vector<std::string> &parts)
{
	std::string part;
	std::istringstream input(text);

	parts.clear();
	while (std::getline(input, part, separator))
		parts.push_back(part);
}

static void LoadRam(Uint8 *memory, const std::string &spec,
	std::vector<Uint32> &touched)
{
	std::vector<std::string> pairs;
	Split(spec, ';', pairs);
	for (size_t i = 0; i < pairs.size(); i++)
	{
		size_t equals = pairs[i].find('=');
		if (equals == std::string::npos)
			continue;
		Uint32 address = ParseNumber(pairs[i].substr(0, equals)) & 0xFFFFFF;
		memory[address] = (Uint8)ParseNumber(pairs[i].substr(equals + 1));
		touched.push_back(address);
	}
}

static bool CheckRam(const Uint8 *memory, const std::string &spec)
{
	std::vector<std::string> pairs;
	Split(spec, ';', pairs);
	for (size_t i = 0; i < pairs.size(); i++)
	{
		size_t equals = pairs[i].find('=');
		if (equals == std::string::npos)
			continue;
		Uint32 address = ParseNumber(pairs[i].substr(0, equals)) & 0xFFFFFF;
		Uint8 expected = (Uint8)ParseNumber(pairs[i].substr(equals + 1));
		if (memory[address] != expected)
			return false;
	}
	return true;
}

static void ClearRam(Uint8 *memory, const std::string &spec)
{
	std::vector<std::string> pairs;
	Split(spec, ';', pairs);
	for (size_t i = 0; i < pairs.size(); i++)
	{
		size_t equals = pairs[i].find('=');
		if (equals != std::string::npos)
			memory[ParseNumber(pairs[i].substr(0, equals)) & 0xFFFFFF] = 0;
	}
}

static std::string TestGroup(const std::string &name)
{
	std::istringstream input(name);
	std::string opcode;
	std::string mode;
	input >> opcode >> mode;
	return opcode + "." + mode;
}

struct TestStats
{
	unsigned Tests;
	unsigned StateFailures;
	unsigned CycleFailures;

	TestStats() : Tests(0), StateFailures(0), CycleFailures(0) {}
};

int main(int argc, char **argv)
{
	const unsigned maxFailures = argc > 1 ? ParseNumber(argv[1]) : 20;
	Uint8 *memory = (Uint8 *)std::calloc(SNCPU_MEM_SIZE, 1);
	SNCpuT cpu;
	std::string line;
	unsigned tests = 0;
	unsigned failures = 0;
	unsigned cycleFailures = 0;
	std::map<std::string, TestStats> stats;

	if (!memory)
		return 2;
	SNCPUNew(&cpu);
	SNCPUSetBank(&cpu, 0, SNCPU_MEM_SIZE, memory, TRUE);
	SNCPUSetMemSpeed(&cpu, 0, SNCPU_MEM_SIZE, SNCPU_CYCLE_FAST);
	SNCPUMirror24BitBus(&cpu);
	SNCPUSetExecuteFunc(SNCPUExecute_C);
	if (!CheckSoftReset(&cpu, memory) || !CheckTimedWordBus(&cpu, memory) || !CheckOpenBus(&cpu, memory) || !Check24BitBusWrap(&cpu, memory))
	{
		std::free(memory);
		return 1;
	}
	if (!CheckInterruptSemantics(&cpu, memory) || !CheckBlockMove(&cpu, memory) || !CheckBlockMoveBoundaries(&cpu, memory) || !CheckAddressingAndReturns(&cpu, memory))
	{
		std::free(memory);
		return 1;
	}

	while (std::getline(std::cin, line))
	{
		std::vector<std::string> field;
		std::vector<Uint32> touched;
		Split(line, '\t', field);
		if (field.size() != 23 && field.size() != 24)
		{
			std::fprintf(stderr, "bad input: got %u fields\n", (unsigned)field.size());
			return 2;
		}

		LoadRam(memory, field[21], touched);
		cpu.Regs.rPC = (ParseNumber(field[9]) << 16) | ParseNumber(field[1]);
		cpu.Regs.rS.w = (Uint16)ParseNumber(field[2]);
		cpu.Regs.rP = (Uint8)ParseNumber(field[3]);
		cpu.Regs.rA.w = (Uint16)ParseNumber(field[4]);
		cpu.Regs.rX.w = (Uint16)ParseNumber(field[5]);
		cpu.Regs.rY.w = (Uint16)ParseNumber(field[6]);
		cpu.Regs.rDB = ParseNumber(field[7]) << 16;
		cpu.Regs.rDP = (Uint16)ParseNumber(field[8]);
		cpu.Regs.rE = (Uint8)ParseNumber(field[10]);
		cpu.uSignal = 0;
		cpu.Cycles = 1000;
		cpu.uTestCycles = 0;
		SNCPUExecuteOne(&cpu);

		bool ok =
			(cpu.Regs.rPC & 0xFFFF) == ParseNumber(field[11]) &&
			cpu.Regs.rS.w == ParseNumber(field[12]) &&
			cpu.Regs.rP == ParseNumber(field[13]) &&
			cpu.Regs.rA.w == ParseNumber(field[14]) &&
			cpu.Regs.rX.w == ParseNumber(field[15]) &&
			cpu.Regs.rY.w == ParseNumber(field[16]) &&
			((cpu.Regs.rDB >> 16) & 0xFF) == ParseNumber(field[17]) &&
			cpu.Regs.rDP == ParseNumber(field[18]) &&
			((cpu.Regs.rPC >> 16) & 0xFF) == ParseNumber(field[19]) &&
			cpu.Regs.rE == ParseNumber(field[20]) &&
			CheckRam(memory, field[22]);

		const bool cyclesOk = field.size() != 24 ||
			cpu.uTestCycles == ParseNumber(field[23]);
		TestStats &group = stats[TestGroup(field[0])];
		tests++;
		group.Tests++;
		if (!ok)
		{
			failures++;
			group.StateFailures++;
			if (failures <= maxFailures)
			{
				std::printf("FAIL %s got pc=%02X:%04X s=%04X p=%02X a=%04X x=%04X y=%04X db=%02X d=%04X e=%u; expected pc=%02X:%04X s=%04X p=%02X a=%04X x=%04X y=%04X db=%02X d=%04X e=%u\n",
					field[0].c_str(), (unsigned)(cpu.Regs.rPC >> 16) & 0xFF,
					(unsigned)cpu.Regs.rPC & 0xFFFF, (unsigned)cpu.Regs.rS.w,
					(unsigned)cpu.Regs.rP, (unsigned)cpu.Regs.rA.w,
					(unsigned)cpu.Regs.rX.w, (unsigned)cpu.Regs.rY.w,
					(unsigned)(cpu.Regs.rDB >> 16) & 0xFF,
					(unsigned)cpu.Regs.rDP, (unsigned)cpu.Regs.rE,
					ParseNumber(field[19]), ParseNumber(field[11]),
					ParseNumber(field[12]), ParseNumber(field[13]),
					ParseNumber(field[14]), ParseNumber(field[15]),
					ParseNumber(field[16]), ParseNumber(field[17]),
					ParseNumber(field[18]), ParseNumber(field[20]));
			}
		}
		if (!cyclesOk)
		{
			cycleFailures++;
			group.CycleFailures++;
			if (cycleFailures <= maxFailures)
			{
				std::printf("CYCLES %s got=%u expected=%u\n",
					field[0].c_str(), (unsigned)cpu.uTestCycles,
					ParseNumber(field[23]));
			}
		}

		ClearRam(memory, field[21]);
		ClearRam(memory, field[22]);
	}

	for (std::map<std::string, TestStats>::const_iterator it = stats.begin();
		it != stats.end(); ++it)
	{
		if (it->second.StateFailures || it->second.CycleFailures)
		{
			std::printf("SUMMARY %s tests=%u state=%u cycles=%u\n",
				it->first.c_str(), it->second.Tests,
				it->second.StateFailures, it->second.CycleFailures);
		}
	}
	std::printf("CPU tests: %u, state failures: %u, cycle failures: %u\n",
		tests, failures, cycleFailures);
	std::free(memory);
	return (failures || cycleFailures) ? 1 : 0;
}
