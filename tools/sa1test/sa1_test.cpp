/*
 * Host-side SA-1 phase-2 regression tests.
 */

#include <stdio.h>
#include <string.h>
#include <vector>

#include "types.h"
#include "snsa1.h"
#include "sntiming.h"

extern "C" {
#include "sncpu_c.h"
}

static int g_Failures = 0;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "FAIL: %s (%s:%d)\n", (m), __FILE__, __LINE__); g_Failures++; } } while (0)

static void AdvanceSA1CpuClock(SNSA1 &sa1, Uint32 uTicks)
{
	Int32 nUnits = (Int32)(uTicks * SNCPU_CYCLE_FAST);
	SNCPUAddCycles(sa1.GetCpu(), nUnits);
	SNCPUConsumeCycles(sa1.GetCpu(), nUnits);
}

static void TestResetDefaults(void)
{
	SNSA1 sa1;
	CHECK(sa1.ReadRegister(0x2200) == 0x20, "$2200 reset default");
	CHECK(sa1.ReadRegister(0x2220) == 0x00, "$2220 bank C default");
	CHECK(sa1.ReadRegister(0x2221) == 0x01, "$2221 bank D default");
	CHECK(sa1.ReadRegister(0x2222) == 0x02, "$2222 bank E default");
	CHECK(sa1.ReadRegister(0x2223) == 0x03, "$2223 bank F default");
	CHECK(sa1.ReadRegister(0x2228) == 0x0F, "$2228 protection default");
	CHECK(sa1.ReadRegister(0x230E) == 0xFF,
	      "$230E must be open bus; SA-1 has no real version register");
	CHECK(!sa1.IsRunning(), "SA-1 held in reset");
	CHECK(sa1.GetCpu()->Regs.rS.w == 0x01FF, "independent CPU reset stack");
}

static void TestResetReleaseAndScheduler(void)
{
	SNSA1 sa1;
	sa1.WriteRegister(0x2203, 0x34);
	sa1.WriteRegister(0x2204, 0x12);
	sa1.StepMasterCycles(1364);
	CHECK(sa1.GetLastSliceCycles() == 0, "reset blocks scheduler credits");
	CHECK(SNCPUGetCounter(sa1.GetCpu(), SNCPU_COUNTER_FRAME) ==
	      682 * SNCPU_CYCLE_FAST,
	      "SA-1 internal clock must free-run while reset is asserted");
	sa1.WriteRegister(0x222A, 0xFF);
	sa1.WriteRegister(0x2200, 0x00);
	CHECK(sa1.ReadRegister(0x222A) == 0x00,
	      "reset release must clear SA-1 CIWP");
	CHECK(SNCPUGetCounter(sa1.GetCpu(), SNCPU_COUNTER_FRAME) ==
	      682 * SNCPU_CYCLE_FAST,
	      "reset release must preserve the free-running SA-1 clock epoch");
	CHECK(sa1.IsRunning(), "reset release starts scheduler");
	CHECK(sa1.GetResetVector() == 0x1234, "reset vector");
	CHECK(sa1.GetCpu()->Regs.rPC == 0x1234, "SA-1 PC must start at $2203/$2204");
	CHECK(sa1.GetState()->LastResetVector == 0x1234, "latched reset vector");
	CHECK(sa1.GetState()->ResetEpoch == 1, "reset epoch");

	// Odd master-clock fragments must survive the reset boundary. A one-clock
	// fragment before release plus one after release equals one SA-1 tick.
	SNSA1 phase;
	phase.WriteRegister(0x2203, 0x00);
	phase.WriteRegister(0x2204, 0x80);
	phase.StepMasterCycles(1);
	CHECK(SNCPUGetCounter(phase.GetCpu(), SNCPU_COUNTER_FRAME) == 0,
	      "half SA-1 tick must remain pending while reset is asserted");
	phase.WriteRegister(0x2200, 0x00);
	phase.StepMasterCycles(1);
	CHECK(SNCPUGetCounter(phase.GetCpu(), SNCPU_COUNTER_FRAME) >= SNCPU_CYCLE_FAST,
	      "reset release must preserve odd master-clock phase");
}

static void TestSA1ControlFlowTiming(void)
{
	std::vector<Uint8> rom(0x200000, 0xEA);
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));

	// JMP $8003 from PRG ROM: SA-1 adds one internal cycle after ordinary
	// 65C816 jump timing when the destination is also PRG ROM.
	rom[0x0000] = 0x4C;
	rom[0x0001] = 0x03;
	rom[0x0002] = 0x80;
	rom[0x0003] = 0xDB;
	SNSA1 jump;
	jump.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));
	jump.WriteRegister(0x2203, 0x00);
	jump.WriteRegister(0x2204, 0x80);
	jump.WriteRegister(0x2200, 0x00);
	Int32 jumpStart = SNCPUGetCounter(jump.GetCpu(), SNCPU_COUNTER_FRAME);
	jump.StepMasterCycles(2);
	CHECK((jump.GetCpu()->Regs.rPC & 0xFFFF) == 0x8003,
	      "SA-1 JMP must reach PRG-ROM target");
	CHECK(SNCPUGetCounter(jump.GetCpu(), SNCPU_COUNTER_FRAME) - jumpStart ==
	      4 * SNCPU_CYCLE_FAST,
	      "SA-1 jump to PRG ROM must include extra internal cycle");

	// BRA +1 lands at odd $8003. MesenCE charges an extra internal cycle for
	// a taken branch to an odd PRG-ROM address.
	std::fill(rom.begin(), rom.end(), 0xEA);
	rom[0x0000] = 0x80;
	rom[0x0001] = 0x01;
	rom[0x0003] = 0xDB;
	SNSA1 branch;
	branch.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));
	branch.WriteRegister(0x2203, 0x00);
	branch.WriteRegister(0x2204, 0x80);
	branch.WriteRegister(0x2200, 0x00);
	Int32 branchStart = SNCPUGetCounter(branch.GetCpu(), SNCPU_COUNTER_FRAME);
	branch.StepMasterCycles(2);
	CHECK((branch.GetCpu()->Regs.rPC & 0xFFFF) == 0x8003,
	      "SA-1 BRA fixture must land on odd PRG-ROM address");
	CHECK(SNCPUGetCounter(branch.GetCpu(), SNCPU_COUNTER_FRAME) - branchStart ==
	      4 * SNCPU_CYCLE_FAST,
	      "SA-1 odd PRG-ROM branch must include extra internal cycle");
}

static void TestSharedBusContention(void)
{
	SNCpuT host;
	SNCpuT sa1cpu;
	SNCPUNew(&host);
	SNCPUNew(&sa1cpu);

	SNCPUSA1BusSetHost(&host);

	// Slow S-CPU ROM access overlapping SA-1 PRG-ROM costs one SA-1 tick.
	SNCPUSA1BusBeginLine();
	// Private WRAM is not connected to the cartridge's shared SA-1 bus.
	for (Uint32 i = 0; i < SNCPU_SA1_BUS_EVENT_MAX + 1; ++i)
		SNCPUSA1BusRecord(&host, 0x7E0000u + i, SNCPU_CYCLE_SLOW, 1);
	SNCPUSA1BusRecord(&host, 0x7FFFFFu, SNCPU_CYCLE_SLOW, 1);
	CHECK(g_SNCPU_SA1BusEventCount == 0 && SNCPUSA1BusGetDroppedEvents() == 0,
	      "private WRAM accesses must not occupy the SA-1 bus queue");
	host.Counter[SNCPU_COUNTER_LINE] = 8;
	host.Cycles = 0;
	SNCPUSA1BusRecord(&host, 0xC00000, SNCPU_CYCLE_SLOW, 1);
	SNCPUSA1BusFinalize(8);
	sa1cpu.Counter[SNCPU_COUNTER_LINE] = 0;
	sa1cpu.Cycles = 0;
	CHECK(SNCPUSA1BusPenalty(&sa1cpu, 0xC00000, SNCPU_CYCLE_FAST) ==
	      SNCPU_CYCLE_FAST,
	      "SA-1 ROM contention must add one internal tick");

	// BW-RAM conflict adds two SA-1 ticks, matching MesenCE arbitration.
	SNCPUSA1BusBeginLine();
	host.Counter[SNCPU_COUNTER_LINE] = 8;
	host.Cycles = 0;
	SNCPUSA1BusRecord(&host, 0x400000, SNCPU_CYCLE_SLOW, 1);
	SNCPUSA1BusFinalize(8);
	sa1cpu.Counter[SNCPU_COUNTER_LINE] = 0;
	sa1cpu.Cycles = 0;
	CHECK(SNCPUSA1BusPenalty(&sa1cpu, 0x400000, SNCPU_CYCLE_FAST * 2) ==
	      SNCPU_CYCLE_FAST * 2,
	      "SA-1 BW-RAM contention must add two internal ticks");
	sa1cpu.Counter[SNCPU_COUNTER_LINE]=0; sa1cpu.Cycles=0;
	CHECK(SNCPUSA1BusDMAPenaltyTicks(&sa1cpu,0,TRUE)==2,
	      "ROM-to-BW-RAM DMA contention must add two SA-1 ticks");

	// I-RAM overlapping a fast S-CPU access receives the second wait tick.
	SNCPUSA1BusBeginLine();
	host.Counter[SNCPU_COUNTER_LINE] = 6;
	host.Cycles = 0;
	SNCPUSA1BusRecord(&host, 0x003000, SNCPU_CYCLE_FAST, 1);
	SNCPUSA1BusFinalize(6);
	sa1cpu.Counter[SNCPU_COUNTER_LINE] = 0;
	sa1cpu.Cycles = 0;
	CHECK(SNCPUSA1BusPenalty(&sa1cpu, 0x003000, SNCPU_CYCLE_FAST) ==
	      SNCPU_CYCLE_FAST * 2,
	      "fast S-CPU I-RAM contention must add two internal ticks");
	sa1cpu.Counter[SNCPU_COUNTER_LINE]=0; sa1cpu.Cycles=0;
	CHECK(SNCPUSA1BusDMAPenaltyTicks(&sa1cpu,0,FALSE)==2,
	      "ROM-to-I-RAM DMA conflict with I-RAM must add two SA-1 ticks");

	// No overlap means no penalty.
	sa1cpu.Counter[SNCPU_COUNTER_LINE] = 24;
	sa1cpu.Cycles = 0;
	CHECK(SNCPUSA1BusPenalty(&sa1cpu, 0x003000, SNCPU_CYCLE_FAST) == 0,
	      "non-overlapping SA-1 access must not stall");

	// The EE sidecar extends a BW-RAM event one tick backwards, but
	// clears the entire previously touched range at the next line.
	SNCPUSA1BusBeginLine();
	host.Counter[SNCPU_COUNTER_LINE] = 108;
	SNCPUSA1BusRecord(&host, 0x400000, SNCPU_CYCLE_SLOW, 1);
	SNCPUSA1BusFinalize(108);
	CHECK(g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_BWRAM][49*SNCPU_CYCLE_FAST] == SNCPU_CYCLE_FAST*2,
	      "BW-RAM preceding tick must be marked");
	CHECK(g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_BWRAM][53*SNCPU_CYCLE_FAST] == SNCPU_CYCLE_FAST*2,
	      "BW-RAM final tick must be marked");
	SNCPUSA1BusBeginLine();
	CHECK(g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_BWRAM][49*SNCPU_CYCLE_FAST] == 0 &&
	      g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_BWRAM][53*SNCPU_CYCLE_FAST] == 0,
	      "new scanline must clear all dirty BW-RAM penalty bytes");

	SNCPUSA1BusSetHost(NULL);
	SNCPUDelete(&sa1cpu);
	SNCPUDelete(&host);
}

static Uint8 ReferenceHostBus(Uint32 addr)
{
    const Uint8 bank = (Uint8)(addr >> 16);
    const Uint16 low = (Uint16)addr;
    if (bank < 0x40 || (bank >= 0x80 && bank < 0xC0)) {
        if (low >= 0x8000) return 1;
        if (low >= 0x6000) return 2;
        if (low >= 0x3000 && low < 0x3800) return 3;
    }
    if (bank >= 0xC0) return 1;
    if (bank >= 0x40 && bank < 0x50) return 2;
    return 0;
}

// A whole ROM fetch can be packed only when no scheduler boundary lies
// inside it. Compare the grouped and byte-by-byte occupancy across both
// host speeds, odd/even clocks, and the end of the bus row.
static void TestGroupedROMFetch()
{
    SNCpuT host;
    SNCPUNew(&host);
    SNCPUSA1BusSetHost(&host);
    Uint8 reference[SNCPU_SA1_BUS_UNIT_MAX];
    unsigned cases=0;
    const Uint32 starts[]={0,1,2,3,31,32,97,1023,1337,1359,2018,2021,2047};
    for (Uint32 start: starts)
    for (Uint32 speed=6;speed<=8;speed+=2)
    for (Uint32 bytes=1; bytes<=3; ++bytes) {
        const Uint32 end=start+speed*bytes;
        if (end>SNCPU_SA1_BUS_TICK_MAX*2u) continue;
        Uint32 dirty=0;
        for (unsigned grouped=0; grouped<2; ++grouped) {
            SNCPUSA1BusBeginLine();
            const Uint32 prefix=(SNCPU_SA1_BUS_ROM<<19)|(speed==6?1u<<16:0);
            if (grouped)
                SNCPUSA1BusAppendEvent(end,prefix|(bytes<<17));
            else
                for (Uint32 i=1;i<=bytes;++i)
                    SNCPUSA1BusAppendEvent(start+i*speed,prefix|(1u<<17));
            SNCPUSA1BusFinalize(end);
            const Uint8 *row=g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_ROM];
            if (!grouped) {
                memcpy(reference,row,sizeof(reference));
                dirty=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM];
            } else {
                CHECK(!memcmp(reference,row,sizeof(reference)),"grouped ROM fetch occupancy");
                CHECK(dirty==g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM],"grouped ROM row extent");
            }
        }
        ++cases;
    }
    SNCPUSA1BusSetHost(NULL);
    SNCPUDelete(&host);
    printf("Grouped ROM fetch differential: %u cases PASS\n",cases);
}

static void TestPackedBusDifferential()
{
    SNCpuT host, sa1;
    SNCPUNew(&host); SNCPUNew(&sa1);
    SNCPUSA1BusSetHost(&host);
    for (Uint32 addr=0; addr<0x1000000u; ++addr) {
        Uint8 type=g_SNCPU_SA1HostBusPage[addr>>SNCPU_BANK_SHIFT];
        if (type==SNCPU_SA1_BUS_MIX_HIGH)
            type=(addr&0xF800u)==0x3000u?3:0;
        if (type!=ReferenceHostBus(addr)) {
            CHECK(false,"packed host page classifier differs from reference"); break;
        }
    }
    Uint32 rng=0x12345678u;
    const Uint32 addresses[]={0x003000,0x0037FF,0x003800,0x006000,0xC01234,0x400000,0x500000,0x7E4321,0x804212,0xBF8000,0x803005,0x004000};
    for (unsigned line=0; line<500; ++line) {
        Uint8 expected[4][SNCPU_SA1_BUS_UNIT_MAX]={};
        Uint8 bits[4][SNCPU_SA1_BUS_TICK_MAX]={};
        Uint32 count=0, clock=0;
        SNCPUSA1BusBeginLine(); host.Cycles=0; sa1.Cycles=0;
        for (unsigned i=0; i<170; ++i) {
            rng=rng*1664525u+1013904223u;
            const Uint32 addr=addresses[(rng>>16)%12];
            const Uint32 n=1+(rng%3), speed=(rng&8)?6:8;
            clock+=1+((rng>>8)%7);
            host.Counter[SNCPU_COUNTER_LINE]=(Int32)clock;
            SNCPUSA1BusRecord(&host,addr,speed,n);
            const Uint8 type=ReferenceHostBus(addr);
            if (type) {
                ++count;
                const Uint32 begin=clock>=speed*n?clock-speed*n:0;
                const Uint32 first=begin>>1,last=(clock-1)>>1;
                const Uint8 penalty=(type==2||(type==3&&speed==6))?12:6;
                for (Uint32 t=first;t<=last;++t) {
                    bits[type][t]=(bits[type][t]>penalty)?bits[type][t]:penalty;
                    Uint8 &v=expected[type][t*6]; if (v<penalty) v=penalty;
                    if (type==2&&t) expected[type][(t-1)*6]=12;
                }
            }
            if (i%13==0 || i==169) {
                SNCPUSA1BusFinalize(clock);
                CHECK(!memcmp(expected,g_SNCPU_SA1BusPenaltyUnits,sizeof(expected)),"packed bus penalty table differs from reference");
                const Uint32 t=(rng>>20)%400;
                static const Uint32 probe[]={0,0xC00000,0x400000,0x003000};
                // Compare aligned and sub-tick accesses of different widths
                // with the independent true-occupancy oracle (not the CPU row).
                for (unsigned phase=0;phase<6;++phase) {
                    sa1.Counter[SNCPU_COUNTER_LINE]=(Int32)(t*6+phase);
                    for (unsigned type=1;type<=3;++type)
                    for (unsigned ticks=1;ticks<=3;++ticks) {
                        Uint32 penalty=0;
                        for (unsigned j=0;j<ticks;++j)
                            if (bits[type][t+j]>penalty) penalty=bits[type][t+j];
                        const Uint32 prev=SNCPUSA1BusGetConflictTicks();
                        CHECK(SNCPUSA1BusPenalty(&sa1,probe[type],ticks*6)==penalty,
                              "CPU occupancy/width equivalence");
                        CHECK(SNCPUSA1BusGetConflictTicks()-prev==penalty/6,
                              "CPU conflict count equivalence");
                    }
                }
                const bool r=bits[1][t]!=0,b=bits[2][t]!=0,iRam=bits[3][t]!=0;
                for (unsigned src=0;src<3;++src)
                for (unsigned dst=0;dst<2;++dst) {
                    Uint32 penalty=0;
                    if (src==0&&!dst) penalty=(r||iRam)+iRam;
                    else if (src==0&&dst) penalty=b?2:0;
                    else if ((src==1&&!dst)||(src==2&&dst)) penalty=(b||iRam)+b;
                    const Uint32 prev=SNCPUSA1BusGetConflictTicks();
                    CHECK(SNCPUSA1BusDMAPenaltyTicks(&sa1,src,dst)==penalty,
                          "DMA true-occupancy equivalence");
                    CHECK(SNCPUSA1BusGetConflictTicks()-prev==penalty,
                          "DMA conflict count equivalence");
                }
            }
        }
        CHECK(g_SNCPU_SA1BusEventCount==count,"queue must only retain shared devices");
    }
    CHECK(SNCPUSA1BusGetDroppedEvents()==0,"filtered queue must not drop test events");
    SNCPUSA1BusSetHost(NULL); SNCPUDelete(&host); SNCPUDelete(&sa1);
    puts("Packed bus differential: 16777216 addresses, 85000 events PASS");
}

static void TestPremappedIRAMRecorder()
{
    SNCpuT host;
    SNCPUNew(&host);
    Uint32 baseline[SNCPU_SA1_BUS_EVENT_MAX];
    Uint32 drops=0;
    for (unsigned variant=0;variant<2;++variant) {
        SNCPUSA1BusSetHost(&host);
        for (unsigned i=0;i<350;++i) {
            const Uint32 speed=i&1?SNCPU_CYCLE_FAST:SNCPU_CYCLE_SLOW;
            const Uint32 addr=(i&2?0x803000u:0x003000u)+(i&0x7ffu);
            const Int32 clock=(Int32)i*6-17;
            host.Cycles=(Int32)(i&7);
            host.nAbortCycles=(Int32)(i&3);
            host.Counter[SNCPU_COUNTER_LINE]=clock+host.Cycles+host.nAbortCycles;
            if (variant) SNCPUSA1BusAppendEvent((Uint32)SNCPUGetCounter(&host,SNCPU_COUNTER_LINE),
                (SNCPU_SA1_BUS_IRAM<<19)|(1u<<17)|(speed<SNCPU_CYCLE_SLOW?1u<<16:0));
            else SNCPUSA1BusRecord(&host,addr,speed,1);
        }
        CHECK(g_SNCPU_SA1BusEventCount==SNCPU_SA1_BUS_EVENT_MAX,
              "premapped I-RAM event capacity");
        if (!variant) {
            memcpy(baseline,g_SNCPU_SA1BusEventInfo,sizeof(baseline));
            drops=SNCPUSA1BusGetDroppedEvents();
        } else {
            CHECK(!memcmp(baseline,g_SNCPU_SA1BusEventInfo,sizeof(baseline)),
                  "premapped I-RAM event timestamps/speed");
            CHECK(drops==SNCPUSA1BusGetDroppedEvents() && drops==94,
                  "premapped I-RAM event overflow");
        }
    }
    SNCPUSA1BusSetHost(NULL);
    SNCPUDelete(&host);
    puts("Premapped I-RAM recorder: 350 events, exact packed timestamps and overflow PASS");
}

static void RunDeferredBusFixture(bool lazy, SA1SaveState &saved, Uint32 &conflicts)
{
    std::vector<Uint8> rom(0x200000,0xEA), bwram(0x8000,0);
    const Uint8 code[]={0xA5,0x00,0xF0,0xFC,0x64,0x00,0x80,0xF8};
    memcpy(rom.data(),code,sizeof(code));
    SNSA1 sa1;
    sa1.SetMemory(rom.data(),(Uint32)rom.size(),bwram.data(),(Uint32)bwram.size());
    sa1.WriteRegister(0x2204,0x80); sa1.WriteRegister(0x2200,0);
    sa1.WriteRegister(0x2229,0xFF); sa1.WriteRegister(0x222A,0xFF);
    sa1.GetCpu()->Regs.rP |= SNCPU_FLAG_M | SNCPU_FLAG_Z;
    SNCpuT host; SNCPUNew(&host); SNCPUSA1BusSetHost(&host);
    for (unsigned line=0;line<100;++line) {
        SNCPUSA1BusBeginLine(); SNCPUResetCounter(sa1.GetCpu(),SNCPU_COUNTER_LINE);
        Uint32 prev=0;
        for (Uint32 clock=28;clock<=1344;clock+=28) {
            host.Counter[SNCPU_COUNTER_LINE]=(Int32)clock;
            SNCPUSA1BusRecord(&host,0xC08000,6,2);
            SNCPUSA1BusRecord(&host,0x003000,6,1);
            SNCPUSA1BusRecord(&host,0x400000,8,1);
            if (!lazy) SNCPUSA1BusFinalize(clock);
            sa1.StepMasterCycles((Int32)(clock-prev),lazy?(Int32)clock:-1);
            prev=clock;
            if (line%9==0 && clock==560) sa1.WriteIRAM(0,1);
            if (line%13==0 && clock==840) {
                sa1.WriteRegister(0x2230,0x80);
                sa1.WriteRegister(0x2232,0); sa1.WriteRegister(0x2233,0x80);
                sa1.WriteRegister(0x2234,0xC0);
                sa1.WriteRegister(0x2238,8); sa1.WriteRegister(0x2239,0);
                sa1.WriteRegister(0x2235,0); sa1.WriteRegister(0x2236,4);
            }
        }
        if (!lazy) SNCPUSA1BusFinalize(SNES_CYCLESPERLINE);
        sa1.StepMasterCycles((Int32)(SNES_CYCLESPERLINE-prev),lazy?SNES_CYCLESPERLINE:-1);
    }
    CHECK(sa1.GetIdleSleepSlices()>0,"deferred fixture must exercise persistent sleep");
    CHECK(sa1.GetState()->DMATransferredBytes>0,"deferred fixture must exercise DMA");
    sa1.SaveState(&saved); conflicts=SNCPUSA1BusGetConflictTicks();
    SNCPUSA1BusSetHost(NULL); SNCPUDelete(&host);
}

static void TestDeferredBusDifferential()
{
    SA1SaveState eager, lazy; Uint32 c1,c2;
    RunDeferredBusFixture(false,eager,c1);
    RunDeferredBusFixture(true,lazy,c2);
    CHECK(!memcmp(&eager,&lazy,sizeof(eager)),"deferred bus architectural state must equal eager bus");
    CHECK(c1==c2,"deferred bus conflict ticks must equal eager bus");
    puts("Deferred bus differential: 4900 slices per path, I-RAM wake and DMA PASS");
}

static void TestIRAMAndBWRAM(void)
{
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));

	SNSA1 sa1;
	sa1.SetMemory(NULL, 0, bwram, sizeof(bwram));
	sa1.WriteRegister(0x2226, 0x80);
	sa1.WriteRegister(0x2227, 0x80);
	sa1.WriteRegister(0x2228, 0x00);
	sa1.WriteRegister(0x2229, 0xFF);
	sa1.WriteRegister(0x222A, 0xFF);
	sa1.WriteIRAM(0x0123, 0xA5);
	CHECK(sa1.ReadIRAM(0x0123) == 0xA5, "I-RAM round trip");
	sa1.WriteIRAM(0x0923, 0x5A);
	CHECK(sa1.ReadIRAM(0x0123) == 0x5A, "I-RAM 2 KiB mirror");

	sa1.WriteRegister(0x2224, 0x03);
	sa1.WriteBWRAMWindow(0x6123, 0xCC);
	CHECK(bwram[0x6123] == 0xCC, "$2224 S-CPU BW-RAM window");

	sa1.WriteRegister(0x2225, 0x02);
	SNCPUWrite8(sa1.GetCpu(), 0x006055, 0x9A);
	CHECK(bwram[0x4055] == 0x9A, "$2225 SA-1 CPU BW-RAM window");
	CHECK(SNCPURead8(sa1.GetCpu(), 0x006055) == 0x9A, "SA-1 CPU BW-RAM read");

	sa1.WriteBWRAMDirect(0x430010, 0x77);
	CHECK(bwram[0x0010] == 0x77, "direct BW-RAM mirroring");
}

static void TestBWRAMMirroring(void)
{
    const unsigned sizes[] = {1, 3, 17, 8192, 32768, 65536, 98304, 262144};
    for (unsigned i = 0; i < sizeof(sizes)/sizeof(sizes[0]); ++i)
    {
        unsigned size = sizes[i];
        std::vector<Uint8> ram(size);
        SNSA1 sa1;
        sa1.SetMemory(NULL, 0, &ram[0], size);
        sa1.WriteRegister(0x2226, 0x80);
        for (unsigned off = 0; off < 0x40000; ++off)
        {
            Uint8 v = (Uint8)(off ^ (off >> 8) ^ (off >> 16));
            sa1.WriteBWRAMDirect(0x400000 + off, v);
            CHECK(ram[off % size] == v, "BW-RAM mirrored write");
            CHECK(sa1.ReadBWRAMDirect(0x400000 + off) == v, "BW-RAM mirrored read");
        }
    }
}

static void TestSA1BusDecode(void)
{
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));

	SNSA1 sa1;
	sa1.SetMemory(NULL, 0, bwram, sizeof(bwram));
	sa1.WriteRegister(0x2227, 0x80);
	sa1.WriteRegister(0x222A, 0xFF);

	// The 4 KiB I-RAM decode windows only implement their lower 2 KiB.
	SNCPUWrite8(sa1.GetCpu(), 0x000123, 0x11);
	CHECK(SNCPURead8(sa1.GetCpu(), 0x000123) == 0x11,
	      "$0000-$07FF must access SA-1 I-RAM");
	SNCPUWrite8(sa1.GetCpu(), 0x000923, 0x22);
	CHECK(SNCPURead8(sa1.GetCpu(), 0x000923) == 0x00,
	      "$0800-$0FFF must read zero");
	CHECK(sa1.ReadIRAM(0x0123) == 0x11,
	      "$0800-$0FFF writes must not mirror into I-RAM");

	SNCPUWrite8(sa1.GetCpu(), 0x003123, 0x33);
	CHECK(SNCPURead8(sa1.GetCpu(), 0x003123) == 0x33,
	      "$3000-$37FF must access SA-1 I-RAM");
	SNCPUWrite8(sa1.GetCpu(), 0x003923, 0x44);
	CHECK(SNCPURead8(sa1.GetCpu(), 0x003923) == 0x00,
	      "$3800-$3FFF must read zero");
	CHECK(sa1.ReadIRAM(0x0123) == 0x33,
	      "$3800-$3FFF writes must be ignored");

	// Unlike the S-CPU's $40-$4F view, the SA-1 CPU decodes $40-$5F.
	SNCPUWrite8(sa1.GetCpu(), 0x500123, 0x5A);
	CHECK(bwram[0x0123] == 0x5A,
	      "SA-1 direct BW-RAM must include bank $50");
	CHECK(SNCPURead8(sa1.GetCpu(), 0x5F0123) == 0x5A,
	      "SA-1 $40-$5F direct BW-RAM must mirror installed RAM");
}

static void TestVariableBusMappings(void)
{
    std::vector<Uint8> rom(0x800000);
    Uint8 bwram[0x8000];
    memset(bwram, 0xA5, sizeof(bwram));
    for (Uint32 i=0;i<rom.size();++i)
        rom[i]=(Uint8)((i>>20)*31u+(i>>15)*17u+(i>>8)*3u+i*83u);

    SNSA1 sa1;
    sa1.SetMemory(rom.data(), (Uint32)rom.size(), bwram, sizeof(bwram));
    unsigned cases=0;
    for (unsigned map=0;map<2;++map)
    {
        // Map all four MMC groups to different, upper ROM megabytes.
        for (unsigned g=0;g<4;++g)
            sa1.WriteRegister(0x2220+g,(Uint8)(map ? 0x80|(g+4):g));
        for (unsigned bank=0;bank<256;++bank)
        for (unsigned addr : {0u,1u,0x2210u,0x3001u,0x6000u,0x7fffu,0x8000u,0xffffu})
        {
            unsigned offset;
            const unsigned even=addr&0xfffeu;
            if (bank>=0xc0)
                offset=((bank-0xc0)>>4)*0x100000u+(map?0x400000u:0u)
                    +(bank&15)*0x10000u+even;
            else if (bank>=0x40 && bank<0x80)
                offset=(map?0x400000u:0u)+(even&0x7fffu);
            else
            {
                const unsigned group=(bank>=0x80?2u:0u)+((bank&0x20)?1u:0u);
                offset=(group+(map?4u:0u))*0x100000u+(bank&31)*0x8000u+(even&0x7fffu);
            }
            sa1.WriteRegister(0x2259,(Uint8)addr);
            sa1.WriteRegister(0x225A,(Uint8)(addr>>8));
            sa1.WriteRegister(0x225B,(Uint8)bank);
            CHECK(sa1.ReadRegister(0x230C)==rom[offset] &&
                  sa1.ReadRegister(0x230D)==rom[offset+1],
                  "VBR ROM-only mirrors, MMC and odd address alignment");
            ++cases;
        }
    }
    printf("SA-1 VBR ROM bus: %u mappings PASS\n",cases);
}

static void TestWriteProtection(void)
{
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));

	SNSA1 sa1;
	sa1.SetMemory(NULL, 0, bwram, sizeof(bwram));

	// With both write-enable bits clear, BWPA=0 protects the first $100 bytes.
	sa1.WriteRegister(0x2228, 0x00);
	sa1.WriteBWRAMDirect(0x400080, 0x11);
	CHECK(bwram[0x0080] == 0x00, "BWPA must protect first 256 bytes when SWEN/CWEN are clear");
	sa1.WriteBWRAMDirect(0x400100, 0x22);
	CHECK(bwram[0x0100] == 0x22, "BWPA must leave bytes at/above protection boundary writable");

	// Either write-enable bit disables BWPA protection for both bus masters.
	sa1.WriteRegister(0x2226, 0x80);
	sa1.WriteBWRAMDirect(0x400080, 0x33);
	CHECK(bwram[0x0080] == 0x33, "SWEN must allow S-CPU writes inside BWPA");
	sa1.WriteRegister(0x2226, 0x00);
	sa1.WriteRegister(0x2227, 0x80);
	SNCPUWrite8(sa1.GetCpu(), 0x400081, 0x44);
	CHECK(bwram[0x0081] == 0x44, "CWEN must allow SA-1 writes inside BWPA");

	// SIWP/CIWP bits are write enables, not protection bits.
	sa1.WriteRegister(0x2229, 0xFD); // page 1 disabled, page 2 enabled
	sa1.WriteIRAM(0x0100, 0x55);
	CHECK(sa1.ReadIRAM(0x0100) == 0x00, "SIWP clear bit must block selected S-CPU I-RAM page");
	sa1.WriteIRAM(0x0200, 0x66);
	CHECK(sa1.ReadIRAM(0x0200) == 0x66, "SIWP set bit must enable selected S-CPU I-RAM page");

	sa1.WriteRegister(0x222A, 0xFB); // page 2 disabled, page 3 enabled
	SNCPUWrite8(sa1.GetCpu(), 0x000200, 0x77);
	CHECK(sa1.ReadIRAM(0x0200) == 0x66, "CIWP clear bit must block selected SA-1 I-RAM page");
	SNCPUWrite8(sa1.GetCpu(), 0x000300, 0x88);
	CHECK(sa1.ReadIRAM(0x0300) == 0x88, "CIWP set bit must enable selected SA-1 I-RAM page");
}
static void TestBitmapModes(void)
{
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));

	SNSA1 sa1;
	sa1.SetMemory(NULL, 0, bwram, sizeof(bwram));
	sa1.WriteRegister(0x2227, 0x80);
	sa1.WriteRegister(0x2228, 0x00);
	sa1.WriteRegister(0x2225, 0x80);

	// 4bpp: two virtual pixels share one BW-RAM byte.
	sa1.WriteRegister(0x223F, 0x00);
	SNCPUWrite8(sa1.GetCpu(), 0x006200, 0x0A);
	SNCPUWrite8(sa1.GetCpu(), 0x006201, 0x05);
	CHECK(bwram[0x0100] == 0x5A, "4bpp bitmap must pack two pixels per byte");
	CHECK(SNCPURead8(sa1.GetCpu(), 0x006200) == 0x0A, "4bpp bitmap pixel 0 read");
	CHECK(SNCPURead8(sa1.GetCpu(), 0x006201) == 0x05, "4bpp bitmap pixel 1 read");

	// 2bpp: four virtual pixels share one BW-RAM byte.
	memset(bwram, 0, sizeof(bwram));
	sa1.WriteRegister(0x223F, 0x80);
	SNCPUWrite8(sa1.GetCpu(), 0x006400, 1);
	SNCPUWrite8(sa1.GetCpu(), 0x006401, 2);
	SNCPUWrite8(sa1.GetCpu(), 0x006402, 3);
	SNCPUWrite8(sa1.GetCpu(), 0x006403, 0);
	CHECK(bwram[0x0100] == 0x39, "2bpp bitmap must pack four pixels per byte");
}

static void TestRegisterPortIsolation(void)
{
	SNSA1 sa1;

	for (unsigned v = 0; v < 256; ++v)
	{
		CHECK(sa1.ReadSCPURegister(0x230E, (Uint8)v) == v, "S-CPU version port is open bus");
		CHECK(sa1.ReadSCPURegister(0x2301, (Uint8)v) == v, "S-CPU cannot read CFR");
		CHECK(sa1.ReadSCPURegister(0x2250, (Uint8)v) == v, "S-CPU write-only port is open bus");
		sa1.GetCpu()->uOpenBus = (Uint8)v;
		CHECK(SNCPURead8(sa1.GetCpu(), 0x00230E) == v, "SA-1 version port is open bus");
		CHECK(SNCPURead8(sa1.GetCpu(), 0x002300) == v, "SA-1 cannot read SFR");
		CHECK(SNCPURead8(sa1.GetCpu(), 0x002250) == v, "SA-1 write-only port is open bus");
	}

	// The S-CPU cannot program the SA-1 arithmetic unit directly.
	sa1.WriteSCPURegister(0x2250, 0x03);
	CHECK(sa1.ReadRegister(0x2250) == 0x00,
	      "S-CPU writes to SA-1-only arithmetic registers must be ignored");

	// Conversely, the SA-1 CPU cannot release/reset itself through CCNT.
	sa1.WriteSA1Register(0x2200, 0x00);
	CHECK(sa1.ReadRegister(0x2200) == 0x20 && !sa1.IsRunning(),
	      "SA-1 CPU writes to S-CPU-only CCNT must be ignored");

	// The proper S-CPU port can configure the vector and release reset.
	sa1.WriteSCPURegister(0x2203, 0x34);
	sa1.WriteSCPURegister(0x2204, 0x12);
	sa1.WriteSCPURegister(0x2200, 0x00);
	CHECK(sa1.IsRunning() && sa1.GetCpu()->Regs.rPC == 0x1234,
	      "S-CPU CCNT/vector port must control SA-1 reset");

	// SCNT belongs to the SA-1 side and must still signal the host CPU.
	sa1.WriteSA1Register(0x2209, 0x80);
	CHECK((sa1.ReadSCPURegister(0x2300) & 0x80) != 0,
	      "SA-1 SCNT request must appear in S-CPU SFR");
}

static void TestSCPUBridge(void)
{
	SNSA1 sa1;

	sa1.WriteRegister(0x220C, 0x34);
	sa1.WriteRegister(0x220D, 0x12);
	sa1.WriteRegister(0x220E, 0x78);
	sa1.WriteRegister(0x220F, 0x56);
	sa1.WriteRegister(0x2209, 0x50);
	CHECK(sa1.SCPUUseNMIVector(), "$2209 bit 4 must select SA-1 S-CPU NMI vector");
	CHECK(sa1.SCPUUseIRQVector(), "$2209 bit 6 must select SA-1 S-CPU IRQ vector");
	CHECK(sa1.GetSCPUNMIVector() == 0x1234, "$220C/$220D S-CPU NMI vector");
	CHECK(sa1.GetSCPUIRQVector() == 0x5678, "$220E/$220F S-CPU IRQ vector");

	sa1.WriteRegister(0x2201, 0x80);
	sa1.WriteRegister(0x2209, 0x80);
	CHECK(sa1.SCPUIRQPending(), "S-CPU IRQ request+enable must assert bridge");
	sa1.WriteRegister(0x2202, 0x80);
	CHECK(!sa1.SCPUIRQPending(), "$2202 must clear S-CPU IRQ bridge");
}

static void TestCharConvertType2(void)
{
	SNSA1 sa1;
	// CC2, 2bpp, destination I-RAM $0600.
	sa1.WriteRegister(0x2230, 0xA0);
	sa1.WriteRegister(0x2231, 0x02);
	sa1.WriteRegister(0x2235, 0x00);
	sa1.WriteRegister(0x2236, 0x06);
	sa1.WriteRegister(0x2237, 0x00);

	const Uint8 pixels0[8] = {0,1,2,3,0,1,2,3};
	for (int i = 0; i < 8; i++)
		sa1.WriteRegister((Uint16)(0x2240 + i), pixels0[i]);
	CHECK(sa1.ReadIRAM(0x0600) == 0x55, "CC2 plane 0 packing");
	CHECK(sa1.ReadIRAM(0x0601) == 0x33, "CC2 plane 1 packing");

	for (int i = 0; i < 8; i++)
		sa1.WriteRegister((Uint16)(0x2248 + i), 0x03);
	CHECK(sa1.ReadIRAM(0x0602) == 0xFF, "CC2 second line plane 0");
	CHECK(sa1.ReadIRAM(0x0603) == 0xFF, "CC2 second line plane 1");
}

static void TestCharConvertType1(void)
{
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));

	// One 2bpp tile, every pixel value = 1. Packed source is 01,01,...,
	// so planar output must be plane0=$FF, plane1=$00 on every row.
	for (int y = 0; y < 8; y++)
	{
		bwram[y * 2 + 0] = 0x55;
		bwram[y * 2 + 1] = 0x55;
	}

	SNSA1 sa1;
	sa1.SetMemory(NULL, 0, bwram, sizeof(bwram));
	sa1.WriteRegister(0x2201, 0x20);
	sa1.WriteRegister(0x2230, 0xB0);
	sa1.WriteRegister(0x2231, 0x02);
	sa1.WriteRegister(0x2232, 0x00);
	sa1.WriteRegister(0x2233, 0x00);
	sa1.WriteRegister(0x2234, 0x00);
	sa1.WriteRegister(0x2235, 0x00);
	sa1.WriteRegister(0x2236, 0x01);

	CHECK(sa1.IsCC1Active(), "CC1 must arm when DDA high is written");
	CHECK((sa1.ReadRegister(0x2300) & 0x20) != 0, "CC1 must latch S-CPU CHDMA flag");
	CHECK(sa1.SCPUIRQPending(), "CC1 flag + SIE must assert S-CPU IRQ bridge");

	// CC1 belongs to the S-CPU BW-RAM bus itself, not only to the MDMA->VRAM
	// shortcut. Raw/SA-1-side reads still see packed BW-RAM.
	CHECK(sa1.ReadBWRAMDirect(0x400000) == 0x55,
	      "raw BW-RAM must remain packed while CC1 is active");
	CHECK(sa1.ReadSCPUBWRAMDirect(0x400000) == 0xFF,
	      "S-CPU direct BW-RAM must expose CC1 planar byte 0");
	CHECK(sa1.ReadSCPUBWRAMDirect(0x400001) == 0x00,
	      "S-CPU direct BW-RAM must expose CC1 planar byte 1");

	// The $6000-$7FFF S-CPU window is the same wrapped BW-RAM handler.
	sa1.WriteRegister(0x2224, 0x00);
	CHECK(sa1.ReadSCPUBWRAMWindow(0x6000) == 0xFF &&
	      sa1.ReadSCPUBWRAMWindow(0x6001) == 0x00,
	      "S-CPU mapped BW-RAM window must also expose CC1 data");
	CHECK(sa1.ReadIRAM(0x0100) == 0xFF && sa1.ReadIRAM(0x0101) == 0x00,
	      "CC1 must buffer converted row in I-RAM");
	CHECK(sa1.ReadIRAM(0x0102) == 0xFF && sa1.ReadIRAM(0x0103) == 0x00,
	      "CC1 must convert all 8 rows");

	sa1.WriteRegister(0x2231, 0x82);
	CHECK(!sa1.IsCC1Active(), "CDMA CHDEND must stop CC1");
	CHECK(sa1.ReadSCPUBWRAMDirect(0x400000) == 0x55,
	      "ending CC1 must restore ordinary packed S-CPU BW-RAM reads");
}

static void TestNormalDMA(void)
{
	std::vector<Uint8> rom(0x200000, 0x00);
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));
	rom[0] = 0x11; rom[1] = 0x22; rom[2] = 0x33; rom[3] = 0x44;
	rom[0x0100] = 0xDB; // reset fixture at $8100: STP

	SNSA1 sa1;
	sa1.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));
	sa1.WriteRegister(0x2229, 0xFF);
	sa1.WriteRegister(0x2203, 0x00);
	sa1.WriteRegister(0x2204, 0x81);
	sa1.WriteRegister(0x2200, 0x00);
	sa1.WriteRegister(0x222A, 0xFF);
	sa1.StepMasterCycles(16);

	// ROM -> I-RAM, trigger on DDAH ($2236). DMA starts asynchronously and
	// consumes one SA-1 tick per byte for this device pair.
	sa1.WriteRegister(0x2230, 0x80);
	sa1.WriteRegister(0x2232, 0x00);
	sa1.WriteRegister(0x2233, 0x00);
	sa1.WriteRegister(0x2234, 0xC0);
	sa1.WriteRegister(0x2238, 4);
	sa1.WriteRegister(0x2239, 0);
	sa1.WriteRegister(0x2235, 0x00);
	sa1.WriteRegister(0x2236, 0x04);
	CHECK(sa1.IsDMARunning(), "normal DMA must arm instead of completing inside the register write");
	CHECK(sa1.ReadIRAM(0x0400) == 0x00, "normal DMA must not be instantaneous");

	Int32 dmaClockStart = SNCPUGetCounter(sa1.GetCpu(), SNCPU_COUNTER_FRAME);
	sa1.StepMasterCycles(4); // 2 SA-1 ticks -> 2 bytes
	CHECK(SNCPUGetCounter(sa1.GetCpu(), SNCPU_COUNTER_FRAME) - dmaClockStart ==
	      2 * SNCPU_CYCLE_FAST,
	      "normal DMA must advance the free-running SA-1 CPU clock");
	CHECK(sa1.ReadIRAM(0x0400) == 0x11 &&
	      sa1.ReadIRAM(0x0401) == 0x22 &&
	      sa1.ReadIRAM(0x0402) == 0x00,
	      "ROM->I-RAM DMA must advance according to scheduled ticks");
	CHECK(sa1.ReadRegister(0x2238) == 2,
	      "normal DMA terminal counter must update while transfer is active");

	sa1.StepMasterCycles(4);
	CHECK(sa1.ReadIRAM(0x0403) == 0x44 && !sa1.IsDMARunning(),
	      "ROM->I-RAM DMA must finish after the required ticks");
	CHECK((sa1.ReadRegister(0x2301) & 0x20) != 0,
	      "normal DMA completion must latch SA-1 DMA IRQ status");
	CHECK(sa1.ReadRegister(0x2232) == 0x04 &&
	      sa1.ReadRegister(0x2235) == 0x04,
	      "DMA source/destination registers must expose post-transfer addresses");

	// Clear DMA IRQ before the next transfer.
	sa1.WriteRegister(0x220B, 0x20);

	// BW-RAM -> I-RAM costs two SA-1 ticks per byte.
	bwram[0x0100] = 0xA1; bwram[0x0101] = 0xB2;
	sa1.WriteRegister(0x2230, 0x81);
	sa1.WriteRegister(0x2232, 0x00);
	sa1.WriteRegister(0x2233, 0x01);
	sa1.WriteRegister(0x2234, 0x00);
	sa1.WriteRegister(0x2238, 2);
	sa1.WriteRegister(0x2239, 0);
	sa1.WriteRegister(0x2235, 0x20);
	sa1.WriteRegister(0x2236, 0x04);
	sa1.StepMasterCycles(4); // 2 ticks -> one byte
	CHECK(sa1.ReadIRAM(0x0420) == 0xA1 &&
	      sa1.ReadIRAM(0x0421) == 0x00,
	      "BW-RAM->I-RAM DMA must use the slower BW-RAM timing");
	sa1.StepMasterCycles(4);
	CHECK(sa1.ReadIRAM(0x0421) == 0xB2 && !sa1.IsDMARunning(),
	      "BW-RAM->I-RAM DMA must complete incrementally");

	// I-RAM -> BW-RAM also costs two ticks per byte.
	sa1.WriteIRAM(0x0500, 0x5A);
	sa1.WriteIRAM(0x0501, 0xC3);
	sa1.WriteRegister(0x2230, 0x86);
	sa1.WriteRegister(0x2232, 0x00);
	sa1.WriteRegister(0x2233, 0x05);
	sa1.WriteRegister(0x2234, 0x00);
	sa1.WriteRegister(0x2238, 2);
	sa1.WriteRegister(0x2239, 0);
	sa1.WriteRegister(0x2235, 0x00);
	sa1.WriteRegister(0x2236, 0x03);
	sa1.WriteRegister(0x2237, 0x00);
	sa1.StepMasterCycles(8);
	CHECK(bwram[0x0300] == 0x5A && bwram[0x0301] == 0xC3,
	      "normal DMA must copy I-RAM to BW-RAM on scheduled time");

	// BWRAM -> BWRAM is an invalid device pair: addresses/DTC advance, but
	// memory is untouched and no scheduled DMA stall is created.
	bwram[0x0400] = 0x9A;
	sa1.WriteRegister(0x220B, 0x20);
	sa1.WriteRegister(0x2230, 0x85);
	sa1.WriteRegister(0x2232, 0x00);
	sa1.WriteRegister(0x2233, 0x04);
	sa1.WriteRegister(0x2234, 0x00);
	sa1.WriteRegister(0x2238, 1);
	sa1.WriteRegister(0x2239, 0);
	sa1.WriteRegister(0x2235, 0x10);
	sa1.WriteRegister(0x2236, 0x04);
	sa1.WriteRegister(0x2237, 0x00);
	CHECK(!sa1.IsDMARunning(), "invalid DMA pair must complete without scheduled bus work");
	CHECK(bwram[0x0410] == 0x00, "invalid DMA pair must not write destination memory");
	CHECK(sa1.ReadRegister(0x2232) == 0x01 &&
	      sa1.ReadRegister(0x2235) == 0x11 &&
	      sa1.ReadRegister(0x2238) == 0x00,
	      "invalid DMA pair must still consume DTC and advance DSA/DDA");
}
static void TestArithmetic(void)
{
	SNSA1 sa1;

	// signed -3 * 5 = -15. The previous result remains visible for four
	// SA-1 clocks; multiplication commits on the fifth.
	sa1.WriteRegister(0x2250, 0x00);
	sa1.WriteRegister(0x2251, 0xFD);
	sa1.WriteRegister(0x2252, 0xFF);
	sa1.WriteRegister(0x2253, 0x05);
	sa1.WriteRegister(0x2254, 0x00);
	CHECK(sa1.ReadRegister(0x2306) == 0x00,
	      "math result must remain old immediately after start");
	AdvanceSA1CpuClock(sa1, 4);
	CHECK(sa1.ReadRegister(0x2306) == 0x00,
	      "multiply result must not commit before five SA-1 clocks");
	AdvanceSA1CpuClock(sa1, 1);
	CHECK(sa1.ReadRegister(0x2306) == 0xF1 &&
	      sa1.ReadRegister(0x2307) == 0xFF &&
	      sa1.ReadRegister(0x2309) == 0xFF &&
	      sa1.ReadRegister(0x230A) == 0x00,
	      "signed multiplication must expose a 32-bit result in 40-bit MR");

	// signed dividend / unsigned divisor uses a non-negative remainder:
	// -10 = (-4 * 3) + 2.
	sa1.WriteRegister(0x2250, 0x01);
	sa1.WriteRegister(0x2251, 0xF6);
	sa1.WriteRegister(0x2252, 0xFF);
	sa1.WriteRegister(0x2253, 0x03);
	sa1.WriteRegister(0x2254, 0x00);
	AdvanceSA1CpuClock(sa1, 5);
	CHECK(sa1.ReadRegister(0x2306) == 0xFC &&
	      sa1.ReadRegister(0x2307) == 0xFF &&
	      sa1.ReadRegister(0x2308) == 0x02 &&
	      sa1.ReadRegister(0x2309) == 0x00,
	      "division must expose floor quotient with non-negative remainder");

	// Negative division uses a non-negative remainder: -11 = (-4 * 3) + 1.
	sa1.WriteRegister(0x2250, 0x01);
	sa1.WriteRegister(0x2251, 0xF5);
	sa1.WriteRegister(0x2252, 0xFF);
	sa1.WriteRegister(0x2253, 0x03);
	sa1.WriteRegister(0x2254, 0x00);
	AdvanceSA1CpuClock(sa1, 5);
	CHECK(sa1.ReadRegister(0x2306) == 0xFC &&
	      sa1.ReadRegister(0x2307) == 0xFF &&
	      sa1.ReadRegister(0x2308) == 0x01 &&
	      sa1.ReadRegister(0x2309) == 0x00,
	      "division must use a positive remainder for negative dividends");
	CHECK(sa1.ReadRegister(0x2251) == 0 && sa1.ReadRegister(0x2253) == 0,
	      "division must destroy MA and MB after completion");

	// SnesLab measured on a real cartridge: quotient -1 or +1 and
	// unsigned magnitude of the nonzero dividend as remainder.
	for (unsigned raw = 1; raw < 65536; ++raw)
	{
		const Int32 dividend = (Int16)raw;
		const Uint16 q = dividend < 0 ? 1 : 0xFFFF;
		const Uint16 r = dividend < 0 ? -dividend : dividend;
		sa1.WriteRegister(0x2251, (Uint8)raw);
		sa1.WriteRegister(0x2252, (Uint8)(raw >> 8));
		sa1.WriteRegister(0x2253, 0);
		sa1.WriteRegister(0x2254, 0);
		AdvanceSA1CpuClock(sa1, 5);
		CHECK((sa1.ReadRegister(0x2306) | (sa1.ReadRegister(0x2307) << 8)) == q &&
		      (sa1.ReadRegister(0x2308) | (sa1.ReadRegister(0x2309) << 8)) == r &&
		      sa1.ReadRegister(0x230A) == 0, "divide-by-zero result");
	}

	// Cumulative mode takes six clocks per multiply: 2*3 + 4*5 = 26.
	sa1.WriteRegister(0x2250, 0x02);
	sa1.WriteRegister(0x2251, 2); sa1.WriteRegister(0x2252, 0);
	sa1.WriteRegister(0x2253, 3); sa1.WriteRegister(0x2254, 0);
	AdvanceSA1CpuClock(sa1, 5);
	CHECK(sa1.ReadRegister(0x2306) == 0,
	      "cumulative multiply must remain pending for six clocks");
	AdvanceSA1CpuClock(sa1, 1);
	CHECK(sa1.ReadRegister(0x2306) == 6,
	      "first cumulative multiply must commit on sixth clock");
	CHECK(sa1.ReadRegister(0x2253) == 0,
	      "cumulative multiply must destroy MB after completion");

	sa1.WriteRegister(0x2251, 4); sa1.WriteRegister(0x2252, 0);
	sa1.WriteRegister(0x2253, 5); sa1.WriteRegister(0x2254, 0);
	AdvanceSA1CpuClock(sa1, 6);
	CHECK(sa1.ReadRegister(0x2306) == 26 && sa1.ReadRegister(0x2307) == 0,
	      "cumulative arithmetic must retain the 40-bit sum");

    // Signed accumulation: a negative product alone must not flag overflow.
    sa1.WriteRegister(0x2250, 2);
    sa1.WriteRegister(0x2251, 0xff); sa1.WriteRegister(0x2252, 0xff);
    sa1.WriteRegister(0x2253, 1); sa1.WriteRegister(0x2254, 0);
    AdvanceSA1CpuClock(sa1, 6);
    CHECK(sa1.ReadRegister(0x2306) == 0xff && sa1.ReadRegister(0x230a) == 0xff &&
          sa1.ReadRegister(0x230b) == 0, "negative signed 40-bit sum without overflow");
    // 512 products of (-32768)*(-32768) reach +2^39, beyond signed 40-bit.
    sa1.WriteRegister(0x2250, 2);
    sa1.WriteRegister(0x2251, 0); sa1.WriteRegister(0x2252, 0x80);
    for (unsigned k=0;k<512;++k) {
        sa1.WriteRegister(0x2253, 0); sa1.WriteRegister(0x2254, 0x80);
        AdvanceSA1CpuClock(sa1, 6);
        CHECK(sa1.ReadRegister(0x230b) == (k==511 ? 0x80 : 0), "signed 40-bit positive limit");
    }
    CHECK(sa1.ReadRegister(0x230a)==0x80 && sa1.ReadRegister(0x2309)==0,
          "signed 40-bit positive overflow wraps");
    // -32768 * 16384 gives -2^29. 1024 products hit the exact negative
    // limit (valid); the next product crosses it.
    sa1.WriteRegister(0x2250, 2);
    sa1.WriteRegister(0x2251, 0); sa1.WriteRegister(0x2252, 0x80);
    for (unsigned k=0;k<1025;++k) {
        sa1.WriteRegister(0x2253, 0); sa1.WriteRegister(0x2254, 0x40);
        AdvanceSA1CpuClock(sa1, 6);
        CHECK(sa1.ReadRegister(0x230b) == (k==1024 ? 0x80 : 0), "signed 40-bit negative limit");
    }

	// CCNT WAIT stops instruction execution, not the 10.74 MHz SA-1 clock.
	// A math operation already in flight must therefore complete while WAIT
	// is asserted. MesenCE advances the SA-1 cycle counter in this state.
	SNSA1 waitClock;
	waitClock.WriteSCPURegister(0x2200, 0x00);
	waitClock.WriteSA1Register(0x2250, 0x00);
	waitClock.WriteSA1Register(0x2251, 0x07);
	waitClock.WriteSA1Register(0x2252, 0x00);
	waitClock.WriteSA1Register(0x2253, 0x09);
	waitClock.WriteSA1Register(0x2254, 0x00);
	waitClock.WriteSCPURegister(0x2200, 0x40);
	Uint32 waitPC = waitClock.GetCpu()->Regs.rPC;
	Int32 waitStart = SNCPUGetCounter(waitClock.GetCpu(), SNCPU_COUNTER_FRAME);
	waitClock.StepMasterCycles(8);
	CHECK(waitClock.ReadRegister(0x2306) == 0x00,
	      "WAIT must not complete multiply before five SA-1 clocks");
	waitClock.StepMasterCycles(2);
	CHECK(waitClock.ReadRegister(0x2306) == 63,
	      "arithmetic clock must continue while CCNT WAIT is asserted");
	CHECK(waitClock.GetCpu()->Regs.rPC == waitPC,
	      "CCNT WAIT must not execute SA-1 instructions");
	CHECK(SNCPUGetCounter(waitClock.GetCpu(), SNCPU_COUNTER_FRAME) - waitStart ==
	      5 * SNCPU_CYCLE_FAST,
	      "CCNT WAIT must advance the independent SA-1 clock");
}

static void TestVariableLengthBit(void)
{
	std::vector<Uint8> rom(0x200000, 0x00);
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));
	rom[0x0000] = 0x34;
	rom[0x0001] = 0x12;
	rom[0x0002] = 0x78;
	rom[0x0003] = 0x56;

	SNSA1 sa1;
	sa1.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));
	sa1.WriteRegister(0x2259, 0x00);
	sa1.WriteRegister(0x225A, 0x80);
	sa1.WriteRegister(0x225B, 0x00);
	CHECK(sa1.ReadRegister(0x230C) == 0x34 && sa1.ReadRegister(0x230D) == 0x12,
	      "VBR address writes must expose an unshifted word");

	// Auto mode does not advance until VDPH is read.
	sa1.WriteRegister(0x2258, 0x84);
	CHECK(sa1.ReadRegister(0x230C) == 0x34, "VBR auto mode first low byte is unshifted");
	CHECK(sa1.ReadRegister(0x230D) == 0x12, "VBR auto mode first high byte is unshifted");
	CHECK(sa1.ReadRegister(0x230C) == 0x23 && sa1.ReadRegister(0x230D) == 0x81,
	      "VBR auto mode must advance by four bits after high-port read");

	// Four more bits cross one byte: VA increments by one and bit offset returns to 0.
	CHECK(sa1.ReadRegister(0x230C) == 0x12 && sa1.ReadRegister(0x230D) == 0x78,
	      "VBR auto mode must carry bit position into the byte address");

	// VBR must never expose SA-1 MMIO through $230C/$230D.
	sa1.WriteRegister(0x2259, 0x00);
	sa1.WriteRegister(0x225A, 0x22);
	sa1.WriteRegister(0x225B, 0x00);
	CHECK(sa1.ReadRegister(0x230C) == 0x00,
	      "VBR reads from MMIO space must not recurse into SA-1 registers");
}
static void TestNMI(void)
{
	std::vector<Uint8> rom(0x200000, 0xEA);
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));

	// Reset: WAI ; STP. NMI handler at $8200 writes $88 to I-RAM $12.
	rom[0x0000] = 0xCB;
	rom[0x0001] = 0xDB;
	rom[0x0200] = 0xA9;
	rom[0x0201] = 0x88;
	rom[0x0202] = 0x85;
	rom[0x0203] = 0x12;
	rom[0x0204] = 0xDB;

	SNSA1 sa1;
	sa1.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));
	sa1.WriteRegister(0x2203, 0x00); sa1.WriteRegister(0x2204, 0x80);
	sa1.WriteRegister(0x2205, 0x00); sa1.WriteRegister(0x2206, 0x82);
	sa1.WriteRegister(0x2200, 0x00);
	sa1.WriteRegister(0x222A, 0xFF);
	sa1.StepMasterCycles(64);
	CHECK((sa1.GetCpu()->uSignal & SNCPU_SIGNAL_WAI) != 0, "NMI fixture must enter WAI");
	sa1.WriteRegister(0x220A, 0x10);
	sa1.WriteRegister(0x2200, 0x10);
	sa1.StepMasterCycles(128);
	CHECK(sa1.ReadIRAM(0x0012) == 0x88, "SA-1 NMI must use $2205/$2206 vector");
}

static void TestTimerIRQ(void)
{
	std::vector<Uint8> rom(0x200000, 0xEA);
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));

	// Reset: CLI ; WAI ; STP. Timer handler at $8100 writes $99 to I-RAM $13.
	rom[0x0000] = 0x58;
	rom[0x0001] = 0xCB;
	rom[0x0002] = 0xDB;
	rom[0x0100] = 0xA9;
	rom[0x0101] = 0x99;
	rom[0x0102] = 0x85;
	rom[0x0103] = 0x13;
	rom[0x0104] = 0xDB;

	SNSA1 sa1;
	sa1.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));
	sa1.WriteRegister(0x2203, 0x00); sa1.WriteRegister(0x2204, 0x80);
	sa1.WriteRegister(0x2207, 0x00); sa1.WriteRegister(0x2208, 0x81);
	sa1.WriteRegister(0x2200, 0x00);
	sa1.WriteRegister(0x222A, 0xFF);
	sa1.StepMasterCycles(64);
	CHECK((sa1.GetCpu()->uSignal & SNCPU_SIGNAL_WAI) != 0, "timer fixture must enter WAI");

	sa1.WriteRegister(0x220A, 0x40);
	sa1.WriteRegister(0x2212, 20); // H=20 dots -> 80 master clocks
	sa1.WriteRegister(0x2213, 0);
	sa1.WriteRegister(0x2210, 0x01);
	sa1.StepMasterCycles(128);
	CHECK((sa1.ReadRegister(0x2301) & 0x40) != 0, "H timer must latch timer IRQ status");
	CHECK(sa1.ReadIRAM(0x0013) == 0x99, "timer IRQ must enter the SA-1 IRQ vector");
}

static void TestSaveStateRoundTrip(void)
{
	std::vector<Uint8> rom(0x800000, 0xEA);
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));

	// Make segment 2 visibly different after MMC reconstruction.
	rom[0x000000] = 0x10;
	rom[0x200000] = 0x32;

	SNSA1 sa1;
	sa1.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));
	sa1.WriteRegister(0x2220, 0x82);
	sa1.WriteRegister(0x2229, 0xFF);
	sa1.WriteIRAM(0x0123, 0xA5);
	sa1.WriteRegister(0x2203, 0x00);
	sa1.WriteRegister(0x2204, 0x80);
	sa1.WriteRegister(0x2200, 0x00);
	sa1.WriteRegister(0x222A, 0xFF);
	sa1.StepMasterCycles(32);
	sa1.GetCpu()->Regs.rA.w = 0xBEEF;
	sa1.GetCpu()->Regs.rX.w = 0x1234;

	SA1SaveState snap;
	sa1.GetCpu()->uOpenBus = 0xA7;
	sa1.SaveState(&snap);

	// Destroy live state and mapping before restore.
	sa1.WriteRegister(0x2220, 0x00);
	sa1.WriteIRAM(0x0123, 0x5A);
	sa1.GetCpu()->Regs.rA.w = 0;
	sa1.GetCpu()->Regs.rX.w = 0;

	sa1.GetCpu()->uOpenBus = 0x14;
	sa1.RestoreState(&snap);
	CHECK(sa1.GetCpu()->uOpenBus == 0xA7, "SA-1 save state must preserve the data bus");
	CHECK(sa1.ReadIRAM(0x0123) == 0xA5, "save state must restore SA-1 I-RAM");
	CHECK(sa1.GetCpu()->Regs.rA.w == 0xBEEF &&
	      sa1.GetCpu()->Regs.rX.w == 0x1234,
	      "save state must restore independent 65C816 registers");
	CHECK(sa1.GetState()->Registers[0x020] == 0x82,
	      "save state must restore MMC register state");
	CHECK(SNCPURead8(sa1.GetCpu(), 0x008000) == 0x32,
	      "restore must rebuild SA-1 ROM bank pointers from MMC state");
	CHECK(sa1.GetState()->MasterCycles == snap.State.MasterCycles &&
	      sa1.GetState()->ScheduledCycles == snap.State.ScheduledCycles,
	      "save state must restore scheduler counters");
}

static void TestMMCMapping(void)
{
	std::vector<Uint8> rom(0x800000, 0xFF);
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));

	for (Uint32 seg = 0; seg < 8; seg++)
	{
		rom[seg * 0x100000] = (Uint8)(0x10 + seg);
		rom[seg * 0x100000 + 0x8000] = (Uint8)(0x40 + seg);
	}

	SNSA1 sa1;
	sa1.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));

	CHECK(SNCPURead8(sa1.GetCpu(), 0xC00000) == 0x10,
	      "default $2220 maps segment 0 into bank C0");
	CHECK(SNCPURead8(sa1.GetCpu(), 0xD00000) == 0x11,
	      "default $2221 maps segment 1 into bank D0");
	CHECK(SNCPURead8(sa1.GetCpu(), 0x008000) == 0x10,
	      "default bank 00 LoROM window uses segment 0");

	// Without bit 7, the full C-bank map changes but the LoROM window keeps
	// its group-default segment.
	sa1.WriteRegister(0x2220, 0x02);
	CHECK(SNCPURead8(sa1.GetCpu(), 0xC00000) == 0x12,
	      "$2220 must remap C0-CF full-bank view");
	CHECK(SNCPURead8(sa1.GetCpu(), 0x008000) == 0x10,
	      "LoROM window keeps group segment while MMC bit 7 is clear");

	// Bit 7 overrides the LoROM group too.
	sa1.WriteRegister(0x2220, 0x82);
	CHECK(SNCPURead8(sa1.GetCpu(), 0x008000) == 0x12,
	      "MMC bit 7 must remap the matching LoROM window");
}

static void TestIdlePollingFastForward(void)
{
	std::vector<Uint8> rom(0x200000, 0xEA);
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));

	// Generic stable poll: LDA $00 ; BEQ back to LDA.
	rom[0x0000] = 0xA5;
	rom[0x0001] = 0x00;
	rom[0x0002] = 0xF0;
	rom[0x0003] = 0xFC;
	rom[0x0004] = 0xDB;

	SNSA1 sa1;
	sa1.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));
	sa1.WriteRegister(0x2203, 0x00);
	sa1.WriteRegister(0x2204, 0x80);
	sa1.WriteRegister(0x2200, 0x00);

	// Establish the state that one completed polling iteration would leave.
	sa1.GetCpu()->Regs.rA.w = 0x7F00;
	sa1.GetCpu()->Regs.rP |= SNCPU_FLAG_Z | SNCPU_FLAG_M;
	sa1.GetCpu()->Regs.rP &= (Uint8)~SNCPU_FLAG_N;

	Int32 nStart = SNCPUGetCounter(sa1.GetCpu(), SNCPU_COUNTER_FRAME);
	sa1.StepMasterCycles(200);
	CHECK((sa1.GetCpu()->Regs.rPC & 0xFFFF) == 0x8000,
	      "stable I-RAM polling fast-forward must preserve loop PC");
	CHECK((sa1.GetCpu()->Regs.rA.w & 0x00FF) == 0 &&
	      (sa1.GetCpu()->Regs.rP & SNCPU_FLAG_Z),
	      "stable polling fast-forward must preserve A/N/Z state");
	CHECK(SNCPUGetCounter(sa1.GetCpu(), SNCPU_COUNTER_FRAME) - nStart ==
	      100 * SNCPU_CYCLE_FAST,
	      "idle fast-forward must advance the full SA-1 clock slice");
	CHECK(sa1.GetIdleFastForwardTicks() == 100,
	      "stable polling loop should fast-forward all scheduled ticks");
	CHECK(sa1.IsIdlePollSleeping(),
	      "stable polling loop should latch persistent idle sleep");

	Int32 nSleepStart = SNCPUGetCounter(sa1.GetCpu(), SNCPU_COUNTER_FRAME);
	sa1.StepMasterCycles(200);
	CHECK(sa1.GetIdleFastForwardTicks() == 200,
	      "persistent idle sleep must fast-forward the next full slice");
	CHECK(sa1.GetIdleSleepSlices() == 1,
	      "second stable slice should use persistent sleep fast path");
	CHECK(SNCPUGetCounter(sa1.GetCpu(), SNCPU_COUNTER_FRAME) - nSleepStart ==
	      100 * SNCPU_CYCLE_FAST,
	      "persistent sleep must advance SA-1 counter without interpreter work");

	// The no-diagnostic R5900 backend can end a slice on the BEQ itself.
	// That phase must be recognized too, otherwise deep tracing accidentally
	// makes the diagnostic build faster by single-stepping back to LDA.
	SNSA1 branchPhase;
	branchPhase.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));
	branchPhase.WriteRegister(0x2203, 0x02);
	branchPhase.WriteRegister(0x2204, 0x80);
	branchPhase.WriteRegister(0x2200, 0x00);
	branchPhase.GetCpu()->Regs.rA.w = 0x0000;
	branchPhase.GetCpu()->Regs.rP |= SNCPU_FLAG_Z | SNCPU_FLAG_M;
	branchPhase.GetCpu()->Regs.rP &= (Uint8)~SNCPU_FLAG_N;
	branchPhase.StepMasterCycles(200);
	CHECK((branchPhase.GetCpu()->Regs.rPC & 0xFFFF) == 0x8002,
	      "branch-phase idle fast-forward must preserve branch PC");
	CHECK(branchPhase.GetIdleFastForwardTicks() == 100,
	      "branch-phase polling loop must fast-forward full scheduled slice");

	// Once the shared byte changes, the branch is no longer taken and the
	// optimizer must stand down so execution can leave the loop normally.
	sa1.WriteRegister(0x2229, 0xFF);
	sa1.WriteIRAM(0x0000, 0x01);
	sa1.StepMasterCycles(128);
	CHECK(sa1.GetIdleFastForwardTicks() == 200,
	      "changed I-RAM polling value must disable further fast-forward");
	CHECK(!sa1.IsIdlePollSleeping(),
	      "changed watched I-RAM byte must wake persistent idle sleep");
	CHECK((sa1.GetCpu()->Regs.rPC & 0xFFFF) != 0x8000,
	      "changed polling value must allow SA-1 to leave the idle loop");

	// An unread, completed multiplication must not permanently block idle.
	SNSA1 math;
	math.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));
	math.WriteRegister(0x2203, 0x00);
	math.WriteRegister(0x2204, 0x80);
	math.WriteRegister(0x2200, 0x00);
	math.WriteRegister(0x2250, 0);
	math.WriteRegister(0x2251, 3);
	math.WriteRegister(0x2252, 0);
	math.WriteRegister(0x2253, 7);
	math.WriteRegister(0x2254, 0);
	math.GetCpu()->Regs.rA.w = 0;
	math.GetCpu()->Regs.rP |= SNCPU_FLAG_Z | SNCPU_FLAG_M;
	math.GetCpu()->Regs.rP &= (Uint8)~SNCPU_FLAG_N;
	math.StepMasterCycles(200);
	math.StepMasterCycles(200);
	CHECK(!math.GetState()->ArithmeticPending && math.IsIdlePollSleeping(),
	      "completed unread math must allow stable polling sleep");
	CHECK(math.ReadRegister(0x2306) == 21,
	      "math retirement must preserve the multiplication result");

	// Remap the executing ROM to a different physical megabyte.
	// The watched I-RAM byte is unchanged, but the code is now STP.
	rom[0x100000] = 0xDB;
	rom[0x100002] = 0xDB;
	math.WriteRegister(0x2220, 0x81);
	CHECK(!math.IsIdlePollSleeping(), "MMC remap must invalidate idle latch");
	math.StepMasterCycles(200);
	CHECK((math.GetCpu()->uSignal & SNCPU_SIGNAL_STP) != 0,
	      "remapped idle code must execute new ROM contents");
}

static void TestInstructionExecution(void)
{
	std::vector<Uint8> rom(0x200000, 0xEA);
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));

	// $00:8000: LDA #$42 ; STA $10 ; STP
	rom[0x0000] = 0xA9;
	rom[0x0001] = 0x42;
	rom[0x0002] = 0x85;
	rom[0x0003] = 0x10;
	rom[0x0004] = 0xDB;

	SNSA1 sa1;
	sa1.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));
	sa1.WriteRegister(0x2203, 0x00);
	sa1.WriteRegister(0x2204, 0x80);
	sa1.WriteRegister(0x2200, 0x00);
	sa1.WriteRegister(0x222A, 0xFF);
	sa1.StepMasterCycles(256);

	CHECK(sa1.ReadIRAM(0x0010) == 0x42,
	      "independent SA-1 65C816 must execute ROM and write I-RAM");
	CHECK((sa1.GetCpu()->uSignal & SNCPU_SIGNAL_STP) != 0,
	      "SA-1 test program must reach STP");
	CHECK((sa1.GetCpu()->Regs.rPC & 0xFFFF) == 0x8005,
	      "SA-1 PC must advance independently through its program");
	CHECK(sa1.GetState()->ExecutionSlices != 0,
	      "scheduler must execute at least one SA-1 slice");
}

static void TestIRQVector(void)
{
	std::vector<Uint8> rom(0x200000, 0xEA);
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));

	// Reset: CLI ; WAI ; STP
	rom[0x0000] = 0x58;
	rom[0x0001] = 0xCB;
	rom[0x0002] = 0xDB;
	// IRQ handler at $8100: LDA #$66 ; STA $11 ; STP
	rom[0x0100] = 0xA9;
	rom[0x0101] = 0x66;
	rom[0x0102] = 0x85;
	rom[0x0103] = 0x11;
	rom[0x0104] = 0xDB;

	SNSA1 sa1;
	sa1.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));
	sa1.WriteRegister(0x2203, 0x00);
	sa1.WriteRegister(0x2204, 0x80);
	sa1.WriteRegister(0x2207, 0x00);
	sa1.WriteRegister(0x2208, 0x81);
	sa1.WriteRegister(0x2200, 0x00);
	sa1.WriteRegister(0x222A, 0xFF);
	sa1.StepMasterCycles(64);
	CHECK((sa1.GetCpu()->uSignal & SNCPU_SIGNAL_WAI) != 0,
	      "SA-1 program must enter WAI before IRQ");

	// Enable SA-1 IRQ then request it through CCNT.
	sa1.WriteRegister(0x220A, 0x80);
	sa1.WriteRegister(0x2200, 0x80);
	sa1.StepMasterCycles(256);
	CHECK(sa1.ReadIRAM(0x0011) == 0x66,
	      "SA-1 IRQ must use vector from $2207/$2208");
}

static void TestSA1BusMirrorsAndTimerLatch(void)
{
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));
	SNSA1 sa1;
	sa1.SetMemory(NULL, 0, bwram, sizeof(bwram));
	sa1.WriteRegister(0x222A, 0xFF);

	SNCPUWrite8(sa1.GetCpu(), 0x003123, 0x5A);
	CHECK(SNCPURead8(sa1.GetCpu(), 0x000123) == 0x5A,
	      "SA-1 I-RAM must mirror at $3000-$37FF");
	CHECK(SNCPURead8(sa1.GetCpu(), 0x500000) == bwram[0],
	      "$50-$5F must decode as SA-1 direct BW-RAM");

	sa1.WriteRegister(0x2211, 0x00);
	sa1.StepMasterCycles(40);
	CHECK(sa1.ReadRegister(0x2302) == 10, "HCR low read must latch H counter in dots");
	sa1.StepMasterCycles(8);
	CHECK(sa1.ReadRegister(0x2303) == 0, "HCR high must use previous latch");
	CHECK(sa1.ReadRegister(0x2304) == 0, "VCR must share HCR latch event");
	CHECK(sa1.ReadRegister(0x2302) == 12, "new HCR low read must refresh latch");

	sa1.SetVideoRegion(TRUE);
	sa1.WriteRegister(0x2211, 0x00);
	sa1.StepMasterCycles(SNES_CYCLESPERLINE * 262);
	CHECK(sa1.GetState()->VCounter == 262,
	      "PAL SA-1 timer must not wrap at NTSC 262-line boundary");

	// Exercise short-slice timer path with an odd fragment, line/frame
	// wrap and the linear timer. Compare with one large general-path step.
	for (int mode = 0; mode < 3; ++mode) {
		SNSA1 split, batch;
		const Uint32 line = mode == 2 ? 0x800u : SNES_CYCLESPERLINE;
		const Uint32 lines = mode == 2 ? 512u : (mode == 1 ? 312u : 262u);
		split.SetVideoRegion(mode == 1); batch.SetVideoRegion(mode == 1);
		split.WriteRegister(0x2210, mode == 2 ? 0x80 : 0);
		batch.WriteRegister(0x2210, mode == 2 ? 0x80 : 0);
		const Uint32 clocks = line*lines + 37;
		for (Uint32 elapsed = 0; elapsed < clocks;) {
			Uint32 n = clocks-elapsed;
			if (n>137) n=137;
			split.StepMasterCycles(n); elapsed+=n;
		}
		batch.StepMasterCycles(clocks);
		CHECK(split.GetState()->HCounter == batch.GetState()->HCounter &&
		      split.GetState()->VCounter == batch.GetState()->VCounter &&
		      split.GetState()->TimerRemainder == batch.GetState()->TimerRemainder &&
		      !split.GetState()->TimerMatch,
		      "short timer slices must match a batched advance");
	}
}

static int g_PoisonExecutorCalls = 0;
static Int32 PoisonGlobalExecutor(SNCpuT *pCpu)
{
	g_PoisonExecutorCalls++;
	pCpu->Cycles = 0;
	return 0;
}

static void TestIndependentCBackend(void)
{
	std::vector<Uint8> rom(0x200000, 0xEA);
	Uint8 bwram[0x8000];
	memset(bwram, 0, sizeof(bwram));
	rom[0x0000] = 0xA9; // LDA #$7B
	rom[0x0001] = 0x7B;
	rom[0x0002] = 0x85; // STA $20
	rom[0x0003] = 0x20;
	rom[0x0004] = 0xDB; // STP

	SNSA1 sa1;
	sa1.SetMemory(&rom[0], (Uint32)rom.size(), bwram, sizeof(bwram));
	sa1.WriteRegister(0x2203, 0x00);
	sa1.WriteRegister(0x2204, 0x80);

	g_PoisonExecutorCalls = 0;
	SNCPUSetExecuteFunc(PoisonGlobalExecutor);
	sa1.WriteRegister(0x2200, 0x00);
	sa1.WriteRegister(0x222A, 0xFF);
	sa1.StepMasterCycles(128);
	SNCPUSetExecuteFunc(SNCPUExecute_C);

	CHECK(g_PoisonExecutorCalls == 0,
	      "SA-1 execution must not use the S-CPU global backend selector");
	CHECK(sa1.ReadIRAM(0x0020) == 0x7B,
	      "SA-1 portable C backend must execute independently");
}

// Independent modulo-based oracle for the existing timer model, including
// odd fragments, compare-enabled modes, mode switches and long advances.
static void TestTimerSchedulerDifferential(void)
{
    SNSA1 sa1;
    Uint32 rng = 0xC5816A1u;
    const auto next = [&]() -> Uint32 { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; };
    Uint32 cases = 0;
    for (unsigned i = 0; i < 80000; ++i)
    {
        if (i % 13 == 0) sa1.SetVideoRegion((next() & 1) != 0);
        if (i % 19 == 0) sa1.WriteRegister(0x2211, 0);
        const Uint8 mode = (Uint8)(next() & 0x83);
        const Uint32 hc = next() & 511u, vc = next() & 511u;
        sa1.WriteRegister(0x2210, mode);
        sa1.WriteRegister(0x2212, (Uint8)hc);
        sa1.WriteRegister(0x2213, (Uint8)(hc >> 8));
        sa1.WriteRegister(0x2214, (Uint8)vc);
        sa1.WriteRegister(0x2215, (Uint8)(vc >> 8));
        sa1.WriteRegister(0x220B, 0x40);
        const SA1State old = *sa1.GetState();
        const Uint32 delta = (i % 97 == 0) ? (next() % 1000000u + 1u) : (next() % 2049u + 1u);
        const Uint32 clocks = mode & 0x80 ? 2048u : (Uint32)SNES_CYCLESPERLINE;
        const Uint32 lines = mode & 0x80 ? 512u : old.TimerScanlines;
        const Uint32 period = clocks * lines;
        const Uint32 advance = (delta + old.TimerRemainder) & ~1u;
        const Uint32 start = (old.VCounter * clocks + old.HCounter) % period;
        Uint32 h = old.HCounter, v = old.VCounter;
        Bool match = old.TimerMatch;
        if (advance)
        {
            match = FALSE;
            if ((mode & 3) == 1)
            {
                Uint32 d = (hc * 4u % clocks + clocks - old.HCounter % clocks) % clocks;
                match = (d ? d : clocks) <= advance;
            }
            else if (mode & 2)
            {
                Uint32 target = (vc * clocks + ((mode & 1) ? hc * 4u % clocks : 0u)) % period;
                Uint32 d = (target + period - start) % period;
                match = (d ? d : period) <= advance;
            }
            Uint32 end = (start + advance) % period;
            h = end % clocks; v = end / clocks;
        }
        sa1.StepMasterCycles((Int32)delta);
        const SA1State *actual = sa1.GetState();
        if (actual->HCounter != h || actual->VCounter != v || actual->TimerMatch != match ||
            actual->TimerRemainder != ((delta + old.TimerRemainder) & 1u) ||
            ((actual->Registers[0x101] & 0x40) != 0) != (match != 0))
        {
            CHECK(false, "timer differential mismatch");
            return;
        }
        ++cases;
    }
    printf("SA-1 timer scheduler differential: %u cases PASS\n", cases);
}

static void TestStoppedClock(void)
{
	SNSA1 sa1;
	sa1.WriteRegister(0x2200, 0);
	sa1.GetCpu()->uSignal |= SNCPU_SIGNAL_STP;
	Int32 before = SNCPUGetCounter(sa1.GetCpu(), SNCPU_COUNTER_FRAME);
	sa1.StepMasterCycles(40);
	CHECK(SNCPUGetCounter(sa1.GetCpu(), SNCPU_COUNTER_FRAME) - before == 20 * SNCPU_CYCLE_FAST,
	      "STP must not freeze the free-running SA-1 clock");
	CHECK(sa1.GetCpu()->uSignal & SNCPU_SIGNAL_STP, "STP remains asserted");
}

int main(void)
{
	SNCPUSetExecuteFunc(SNCPUExecute_C);

	TestResetDefaults();
	TestStoppedClock();
	TestTimerSchedulerDifferential();
	TestResetReleaseAndScheduler();
	TestSA1ControlFlowTiming();
	TestSharedBusContention();
	TestGroupedROMFetch();
	TestPackedBusDifferential();
	TestPremappedIRAMRecorder();
	TestDeferredBusDifferential();
	TestIRAMAndBWRAM();
	TestBWRAMMirroring();
	TestSA1BusDecode();
	TestVariableBusMappings();
	TestWriteProtection();
	TestBitmapModes();
	TestRegisterPortIsolation();
	TestSCPUBridge();
	TestCharConvertType2();
	TestCharConvertType1();
	TestNormalDMA();
	TestArithmetic();
	TestVariableLengthBit();
	TestSaveStateRoundTrip();
	TestMMCMapping();
	TestIdlePollingFastForward();
	TestInstructionExecution();
	TestIndependentCBackend();
	TestIRQVector();
	TestNMI();
	TestTimerIRQ();
	TestSA1BusMirrorsAndTimerLatch();

	if (g_Failures)
	{
		fprintf(stderr, "%d SA-1 test(s) failed\n", g_Failures);
		return 1;
	}
	printf("sa1_test: OK\n");
	return 0;
}
