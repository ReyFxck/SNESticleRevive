/* Native EE regression for mapped SA-1 ROM/I-RAM accesses and short
   interpreter entries. Synthetic program/data only; run in strict PCSX2 or on PS2. */
#include <stdio.h>
#include <string.h>
#include <kernel.h>
#include <sio.h>
#include <stdarg.h>
#include "types.h"
#include "sncpu.h"
#include "sncpu_c.h"

extern Int32 SNCPUExecute_ASM_SA1(SNCpuT *);
extern Int32 SNCPUExecute_ASM_SA1Special(SNCpuT *);
extern Int32 SNCPUExecute_ASM(SNCpuT *);
extern Int32 SNCPUExecute_ASM_SA1Host(SNCpuT *);
static void report(const char *format, ...)
{
    char line[256];
    va_list ap;
    va_start(ap,format);
    vsnprintf(line,sizeof(line),format,ap);
    va_end(ap);
    sio_putsn(line);
}
static SNCpuT cpu, host;
static Uint8 rom[0x40000], iram[0x2000];
static Uint16 fixture_dp, fixture_x, fixture_y;
static Uint8 fixture_e, fixture_signal;
static Int32 fixture_line, fixture_event_base;
static unsigned fixture_speed=SNCPU_CYCLE_FAST;
static unsigned selector_clear,selector_busy,selector_after,selector_iram;
static SNCPUSA1WordPollCache word_poll_cache;
static unsigned word_values,word_admitted,word_cached_admitted;
static Uint64 word_retired;
static Uint8 abort_read(SNCpuT *pCpu, Uint32 addr)
{
    /* Exercise a callback changing the held execution budget. */
    SNCPUAbort(pCpu);
    return (Uint8)(addr ^ 0xA5);
}
typedef struct {
    SNCpuRegsT regs;
    Int32 cycles, abort, counter[SNCPU_COUNTER_NUM];
    Uint32 machine, conflicts;
    Uint8 bus, signal, memory[4];
} Result;

static Result execute(Uint32 pc, Uint8 flags, Int32 budget, int shared, int native, int fixture)
{
    Result result;
    memset(&result,0,sizeof(result));
    SNCPUNew(&cpu);
    SNCPUSetBank(&cpu,0xC00000,sizeof(rom),rom,FALSE);
    if (fixture) {
        memset(iram,0x69,sizeof(iram));
        if (word_values) {
            iram[0x10]=0x12; iram[0x11]=(word_values&1)?0x80:0x00;
            iram[0x12]=0x34; iram[0x13]=(word_values&2)?0x80:0x40;
        }
        SNCPUSetBank(&cpu,0,sizeof(iram),iram,TRUE);
        SNCPUSetTrap(&cpu,0x2000,0x2000,abort_read,NULL);
        SNCPUSA1FastMemConfig(iram,0xFF,NULL,0,FALSE,0,0);
    }
    SNCPUSetMemSpeed(&cpu,0,SNCPU_MEM_SIZE,fixture_speed);
    SNCPUSA1BusTagCpu(&cpu);
    SNCPUSA1BusSetHost(&host);
    SNCPUSA1BusSetExecCpu(&cpu);
    if (shared) {
        /* Overlapping and disjoint accesses in the first few SA-1 ticks. */
        for (Uint32 clock=8;clock<=48;clock+=8) {
            host.Counter[SNCPU_COUNTER_LINE]=(Int32)clock+fixture_event_base;
            if (shared==1) SNCPUSA1BusRecord(&host,0xC10000,8,1);
            if (fixture) SNCPUSA1BusRecord(&host,0x003000,6,1);
        }
        SNCPUSA1BusFinalize(48+fixture_event_base);
    }
    cpu.Regs.rPC=pc;
    cpu.Regs.rP=flags;
    cpu.Regs.rE=fixture_e;
    cpu.Regs.rDP=fixture_dp;
    cpu.Regs.rA.w=0x9A57;
    cpu.Regs.rX.w=fixture_x;
    cpu.Regs.rY.w=fixture_y;
    cpu.uSignal=fixture_signal;
    cpu.Regs.rS.w=0x1ff;
    cpu.uOpenBus=0xAB;
    SNCPUAddCycles(&cpu,budget);
    cpu.Counter[SNCPU_COUNTER_LINE]+=fixture_line;
    cpu.bRunning=TRUE;
    if (native==4) {
        Uint32 done=SNCPUSA1ExecuteCachedWordPoll(&cpu,&word_poll_cache);
        if (done) ++word_cached_admitted;
        else done=SNCPUSA1ExecuteWordPoll(&cpu,&word_poll_cache);
        if (done) { ++word_admitted;word_retired+=done; }
        if (cpu.Cycles>0) SNCPUExecute_ASM_SA1Dispatch(&cpu);
    } else if (native==3) {
        const unsigned end=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_ROM];
        if (SNCPUSA1CanOmitROMChecks(&cpu)) {
            ++selector_clear;
            if (end) ++selector_after;
            if (!end && g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_IRAM]) ++selector_iram;
        } else ++selector_busy;
        SNCPUExecute_ASM_SA1Dispatch(&cpu);
    }
    else if (native==2) SNCPUExecute_ASM_SA1Special(&cpu);
    else if (native) SNCPUExecute_ASM_SA1(&cpu);
    else {
        SNCPUSetSA1TimingCPU(&cpu);
        SNCPUExecute_C(&cpu);
        SNCPUSetSA1TimingCPU(NULL);
    }
    result.regs=cpu.Regs;
    result.cycles=cpu.Cycles;
    result.abort=cpu.nAbortCycles;
    memcpy(result.counter,cpu.Counter,sizeof(result.counter));
    result.machine=cpu.uCpuCycleCount;
    result.conflicts=SNCPUSA1BusGetConflictTicks();
    result.bus=cpu.uOpenBus;
    result.signal=cpu.uSignal;
    if (fixture) memcpy(result.memory,iram+((fixture_dp+0x10)&0x1fff),sizeof(result.memory));
    SNCPUSA1FastMemConfig(NULL,0,NULL,0,FALSE,0,0);
    SNCPUSA1BusSetHost(NULL);
    SNCPUSA1BusSetExecCpu(NULL);
    return result;
}

/* Compare the exact shared host's event stream with the dedicated S-CPU.
   ROM, private WRAM and mixed I-RAM pages exercise all recorder outcomes. */
typedef struct {
    Result result;
    Uint32 count, dropped, callback_count, callback_hash, events[SNCPU_SA1_BUS_EVENT_MAX];
    Uint8 mirror_end[4];
} HostResult;
static Uint8 hostram[0x2000], mixedram[0x2000];
static const Uint8 *host_program;
static unsigned callback_count, callback_hash, callback_remap;
static Uint8 host_abort_read(SNCpuT *pCpu, Uint32 addr)
{
    /* Check visibility at callback entry, then mutate the recorder before
       the interpreter reloads its private count. */
    callback_count=g_SNCPU_SA1BusEventCount;
    callback_hash=callback_hash*16777619u ^ (addr+((Uint32)pCpu->uOpenBus<<24));
    callback_hash=callback_hash*16777619u ^ (Uint32)SNCPUGetCounter(pCpu,SNCPU_COUNTER_LINE);
    SNCPUSA1BusRecord(pCpu,0xC10000,8,1);
    if (callback_remap) {
        // The high byte must resolve the new page and access speed even
        // when the low byte already aborted the active dispatch.
        SNCPUSetBank(pCpu,0x2000,sizeof(mixedram),mixedram,TRUE);
        SNCPUSetMemSpeed(pCpu,0x2000,sizeof(mixedram),SNCPU_CYCLE_FAST);
        callback_remap=0;
    }
    return abort_read(pCpu,addr);
}
static void host_abort_write(SNCpuT *pCpu, Uint32 addr, Uint8 data)
{
    (void)host_abort_read(pCpu,addr);
    callback_hash=callback_hash*16777619u ^ data;
}
static HostResult execute_host(Uint32 pc, Uint8 flags, Int32 budget,
                               unsigned speed, int variant, int trap)
{
    HostResult out;
    memset(&out,0,sizeof(out));
    SNCPUNew(&cpu);
    memset(hostram,0xEA,sizeof(hostram));
    memset(mixedram,0xEA,sizeof(mixedram));
    callback_count=callback_hash=0; callback_remap=trap==2;
    if ((pc>>16)==0 && pc>=0x2000 && pc<0x4000 && host_program) {
        for (unsigned i=0;i<8 && (pc&0x1fff)+i<0x2000;++i)
            mixedram[(pc&0x1fff)+i]=host_program[i];
    } else if ((pc>>16)==0x7E && host_program) {
        memcpy(hostram+(pc&0x1fff),host_program,8);
    }
    SNCPUSetBank(&cpu,0xC00000,sizeof(rom),rom,FALSE);
    SNCPUSetBank(&cpu,0,sizeof(hostram),hostram,TRUE);
    SNCPUSetBank(&cpu,0x7E0000,sizeof(hostram),hostram,TRUE);
    if (trap)
        SNCPUSetTrap(&cpu,0x2000,0x2000,host_abort_read,host_abort_write);
    else
        SNCPUSetBank(&cpu,0x2000,sizeof(mixedram),mixedram,TRUE);
    SNCPUSetMemSpeed(&cpu,0,SNCPU_MEM_SIZE,speed);
    /* Bank-zero WRAM is inherently slow in both native interpreters. */
    SNCPUSetMemSpeed(&cpu,0,sizeof(hostram),SNCPU_CYCLE_SLOW);
    SNCPUSA1BusSetHost(&cpu);
    SNCPUSA1BusRecord(&cpu,0xC10000,8,1);
    cpu.Regs.rPC=pc;
    cpu.Regs.rP=flags&0x7F;
    cpu.Regs.rE=(flags>>7)&1;

    cpu.Regs.rA.w=0x9A57;
    cpu.Regs.rX.w=0;
    cpu.Regs.rY.w=0;
    cpu.Regs.rS.w=0x1ff;
    cpu.uOpenBus=0xAB;
    SNCPUAddCycles(&cpu,budget);
    cpu.bRunning=TRUE;
    if (variant) SNCPUExecute_ASM_SA1Host(&cpu);
    else SNCPUExecute_ASM(&cpu);
    out.result.regs=cpu.Regs;
    out.result.cycles=cpu.Cycles;
    out.result.abort=cpu.nAbortCycles;
    memcpy(out.result.counter,cpu.Counter,sizeof(out.result.counter));
    out.result.machine=cpu.uCpuCycleCount;
    out.result.bus=cpu.uOpenBus;
    out.result.signal=cpu.uSignal;
    memcpy(out.result.memory,mixedram+0x1000,sizeof(out.result.memory));
    memcpy(out.mirror_end,mixedram+0x17fc,sizeof(out.mirror_end));
    out.count=g_SNCPU_SA1BusEventCount;
    out.callback_count=callback_count;
    out.callback_hash=callback_hash;
    out.dropped=SNCPUSA1BusGetDroppedEvents();
    memcpy(out.events,g_SNCPU_SA1BusEventInfo,out.count*sizeof(Uint32));
    SNCPUSA1BusSetHost(NULL);
    return out;
}

int main(void)
{
    static const Uint32 pcs[]={0xC08000,0xC09FFC,0xC09FFF,0xC0FFFE};
    static const Uint32 data[]={0xC10000,0xC10001,0xC11FFE,0xC11FFF,0xC1FFFF};
    static const Uint8 ops[]={0xAF,0xBF,0x2F,0xCF};
    static const Int32 budgets[]={1,7,24,48};
    unsigned cases=0, failures=0;
    sio_init(38400,0,0,0,0);
    report("SA1 ROM native differential start\n");
    SNCPUNew(&host);
    for (unsigned p=0;p<sizeof(pcs)/sizeof(pcs[0]);++p)
    for (unsigned a=0;a<sizeof(data)/sizeof(data[0]);++a)
    for (unsigned o=0;o<sizeof(ops)/sizeof(ops[0]);++o)
    for (unsigned b=0;b<sizeof(budgets)/sizeof(budgets[0]);++b)
    for (unsigned width=0;width<2;++width)
    for (unsigned shared=0;shared<2;++shared) {
        const Uint32 pc=pcs[p],addr=data[a];
        const Uint8 prog[]={ops[o],(Uint8)addr,(Uint8)(addr>>8),(Uint8)(addr>>16),0xEA,0xEA,0xEA,0xEA,0xEA};
        memset(rom,0xEA,sizeof(rom));
        for (unsigned i=0;i<sizeof(prog);++i)
            rom[(pc&0x30000u)|((pc+i)&0xFFFFu)]=prog[i];
        rom[addr-0xC00000]=0xD3; rom[addr-0xC00000+1]=0x91;
        const Uint8 flags=width ? 0x34 : 0x04;
        const Result ref=execute(pc,flags,budgets[b],shared,0,0);
        for (int native=1;native<=3;++native) {
            const Result got=execute(pc,flags,budgets[b],shared,native,0);
            ++cases;
            if (memcmp(&ref,&got,sizeof(ref))) {
                if (++failures<=8)
                    report("SA1 ROM FAIL pc=%06X addr=%06X op=%02X P=%02X budget=%d shared=%d native=%d cycles=%d/%d machine=%u/%u conflicts=%u/%u A=%04X/%04X PC=%06X/%06X bus=%02X/%02X\n",
                        pc,addr,ops[o],flags,budgets[b],shared,native,ref.cycles,got.cycles,
                        ref.machine,got.machine,ref.conflicts,got.conflicts,ref.regs.rA.w,got.regs.rA.w,
                        ref.regs.rPC,got.regs.rPC,ref.bus,got.bus);
            }
        }
    }
    /* I-RAM direct reads/writes plus memory traps which abort an entry,
       tested with both widths and with active ROM/I-RAM collision rows. */
    static const Uint8 fixtures[][8]={
        {0xA5,0x10,0x85,0x12,0xEA,0xEA,0xEA,0xEA},
        {0xAD,0x10,0x00,0x8D,0x12,0x00,0xEA,0xEA},
        {0xAD,0x00,0x20,0xEA,0xEA,0xEA,0xEA,0xEA},
        {0xAF,0x00,0x20,0x00,0xEA,0xEA,0xEA,0xEA}
    };
    for (unsigned f=0;f<sizeof(fixtures)/sizeof(fixtures[0]);++f)
    for (unsigned b=0;b<sizeof(budgets)/sizeof(budgets[0]);++b)
    for (unsigned width=0;width<2;++width)
    for (unsigned shared=0;shared<3;++shared) {
        memset(rom,0xEA,sizeof(rom));
        memcpy(rom+0x8000,fixtures[f],sizeof(fixtures[f]));
        const Uint8 flags=width ? 0x34 : 0x04;
        const Result ref=execute(0xC08000,flags,budgets[b],shared,0,1);
        for (int native=1;native<=3;++native) {
            const Result got=execute(0xC08000,flags,budgets[b],shared,native,1);
            ++cases;
            if (memcmp(&ref,&got,sizeof(ref))) {
                if (++failures<=8)
                    report("SA1 IRAM/trap FAIL fixture=%u P=%02X budget=%d shared=%u native=%d cycles=%d/%d abort=%d/%d conflicts=%u/%u A=%04X/%04X PC=%06X/%06X bus=%02X/%02X\n",
                        f,flags,budgets[b],shared,native,ref.cycles,got.cycles,ref.abort,got.abort,
                        ref.conflicts,got.conflicts,ref.regs.rA.w,got.regs.rA.w,
                        ref.regs.rPC,got.regs.rPC,ref.bus,got.bus);
            }
        }
    }
    /* Width-change masks must preserve decomposed N/Z/C, truncate the
       index registers when X is set, and return to the right opcode table. */
    static const Uint8 masks[]={0,0x10,0x20,0x30,0x01,0x24,0xFF};
    static const Uint8 initial_p[]={0x04,0x87,0x35,0xB7,0x00,0xC2};
    fixture_x=0xAB12; fixture_y=0xCD34;
    for (unsigned op=0;op<2;++op)
    for (unsigned m=0;m<sizeof(masks);++m)
    for (unsigned f=0;f<sizeof(initial_p);++f)
    for (unsigned e=0;e<2;++e)
    for (unsigned irq=0;irq<2;++irq)
    for (unsigned shared=0;shared<2;++shared) {
        fixture_e=e; fixture_signal=irq?SNCPU_SIGNAL_IRQ:0;
        const Uint8 flags=initial_p[f]|(e?0x30:0);
        const Uint8 program[]={op?0xC2:0xE2,masks[m],0xA5,0x10,0x85,0x12,0xE8,0xC8};
        memset(rom,0xEA,sizeof(rom));
        memcpy(rom+0x8000,program,sizeof(program));
        const Result ref=execute(0xC08000,flags,48,shared,1,1);
        for (int native=2;native<=3;++native) {
        const Result got=execute(0xC08000,flags,48,shared,native,1);
        ++cases;
        if (memcmp(&ref,&got,sizeof(ref)) && ++failures<=8)
            report("SA1 WIDTH FAIL op=%02X mask=%02X P=%02X E=%u IRQ=%u PC=%06X/%06X P=%02X/%02X X=%04X/%04X Y=%04X/%04X\n",
                program[0],masks[m],flags,e,irq,ref.regs.rPC,got.regs.rPC,
                ref.regs.rP,got.regs.rP,ref.regs.rX.w,got.regs.rX.w,ref.regs.rY.w,got.regs.rY.w);
        }
    }
    fixture_x=fixture_y=fixture_e=fixture_signal=0;
    /* Nonzero D, page edges, and non-IRAM accesses. Compare both native
       implementations, including the canonical byte fallback. */
    static const Uint16 dps[]={0,0x0001,0x00EF,0x00F0,0x06FF,0x07EF,0x07F0,0x0800,0xFFF0};
    for (unsigned d=0;d<sizeof(dps)/sizeof(dps[0]);++d)
    for (unsigned width=0;width<2;++width)
    for (unsigned shared=0;shared<2;++shared)
    for (unsigned e=0;e<2;++e) {
        fixture_dp=dps[d]; fixture_e=e;
        const Uint8 flags=width||e?0x34:0x04;
        memset(rom,0xEA,sizeof(rom));
        memcpy(rom+0x8000,fixtures[0],sizeof(fixtures[0]));
        const Result ref=execute(0xC08000,flags,48,shared,1,1);
        for (int native=2;native<=3;++native) {
        const Result got=execute(0xC08000,flags,48,shared,native,1);
        ++cases;
        if (memcmp(&ref,&got,sizeof(ref)) && ++failures<=8)
            report("SA1 DP FAIL D=%04X P=%02X E=%u shared=%u PC=%06X/%06X A=%04X/%04X cycles=%d/%d\n",
                fixture_dp,flags,e,shared,ref.regs.rPC,got.regs.rPC,ref.regs.rA.w,got.regs.rA.w,ref.cycles,got.cycles);
        }
    }
    fixture_dp=fixture_e=0;
    /* ROM spans near the beginning, end and outside the penalty row.
       6- and 8-unit mapped pages also exercise nonaligned clocks. */
    static const Int32 line_offsets[]={-15,-6,0,6,120,138,139,140,5600,6072,6138,6144};
    for (unsigned l=0;l<sizeof(line_offsets)/sizeof(line_offsets[0]);++l)
    for (unsigned o=0;o<2;++o)
    for (unsigned speed=6;speed<=8;speed+=2)
    for (unsigned shared=0;shared<2;++shared) {
        fixture_line=line_offsets[l]; fixture_event_base=line_offsets[l]>=5600?1992:0; fixture_speed=speed;
        const Uint8 program[]={o?0xAF:0xAD,0x00,0x10,o?0xC1:0xEA,0xEA,0xEA,0xEA,0xEA};
        memset(rom,0xEA,sizeof(rom));
        memcpy(rom+0x8000,program,sizeof(program));
        const Result ref=execute(0xC08000,0x04,48,shared,1,1);
        for (int native=2;native<=3;++native) {
        const Result got=execute(0xC08000,0x04,48,shared,native,1);
        ++cases;
        if (memcmp(&ref,&got,sizeof(ref)) && ++failures<=8)
            report("SA1 SPAN FAIL clock=%d op=%02X speed=%u shared=%u cycles=%d/%d conflicts=%u/%u\n",
                fixture_line,program[0],speed,shared,ref.cycles,got.cycles,ref.conflicts,got.conflicts);
        }
    }
    fixture_line=fixture_event_base=0; fixture_speed=SNCPU_CYCLE_FAST;
    /* Cached native BIT polling, arbitrary instruction phase, changing
       shared words and both ROM/I-RAM contention histories. The reference
       is the normal native backend rather than the portable timing model. */
    static const Int32 pollbudgets[]={1,7,12,18,24,48,90,180,512,1364};
    static const Uint8 pollflags[]={0x04,0x84,0x46};
    static const Uint32 pollphase[]={0,3,5,8};
    unsigned wordcases=0,wordfail=0;
    for (unsigned type=0;type<3;++type)
    for (unsigned mirror=0;mirror<2;++mirror) {
        memset(&word_poll_cache,0,sizeof(word_poll_cache));
        const Uint8 hi=mirror?0x30:0x00;
        const Uint8 program[]={0x2c,0x10,hi,type==0?0x10:type==1?0x30:0xf0,
            type==0?0xfb:0x05,0x2c,0x12,hi,type==2?0x70:0x30,0xf6,0xea,0xea};
        memset(rom+0x8000,0xea,64);
        memcpy(rom+0x8000,program,sizeof(program));
        for (unsigned phase=0;phase<(type==0?2:4);++phase)
        for (unsigned vals=0;vals<3;++vals)
        for (unsigned shared=0;shared<3;++shared)
        for (unsigned b=0;b<sizeof(pollbudgets)/sizeof(pollbudgets[0]);++b)
        for (unsigned f=0;f<sizeof(pollflags);++f) {
            word_values=vals+2; fixture_line=vals==0?0:vals==1?3:144;
            const Uint32 pc=0xc08000+pollphase[phase];
            const Result ref=execute(pc,pollflags[f],pollbudgets[b],shared,2,1);
            const Result got=execute(pc,pollflags[f],pollbudgets[b],shared,4,1);
            ++wordcases;
            if (memcmp(&ref,&got,sizeof(ref)) && ++wordfail<=12)
                report("SA1 WORD POLL FAIL type=%u mirror=%u phase=%u values=%u shared=%u budget=%d p=%02X pc=%06X/%06X cyc=%d/%d machine=%u/%u conflict=%u/%u\n",
                    type,mirror,phase,vals,shared,pollbudgets[b],pollflags[f],
                    ref.regs.rPC,got.regs.rPC,ref.cycles,got.cycles,ref.machine,got.machine,ref.conflicts,got.conflicts);
        }
    }
    /* Guard the direct-row headroom at both ends of its boundary. Use
       short budgets (including one full instruction's overshoot). */
    {
        const Uint8 edgeProgram[]={0x2c,0x10,0x00,0x10,0xfb,0xea};
        const Int32 edgeClocks[]={SNCPU_SA1_BUS_UNIT_MAX-129,
            SNCPU_SA1_BUS_UNIT_MAX-128,SNCPU_SA1_BUS_UNIT_MAX-127,
            SNCPU_SA1_BUS_UNIT_MAX-120,SNCPU_SA1_BUS_UNIT_MAX-119,
            SNCPU_SA1_BUS_UNIT_MAX-97,SNCPU_SA1_BUS_UNIT_MAX-1,
            SNCPU_SA1_BUS_UNIT_MAX};
        memset(&word_poll_cache,0,sizeof(word_poll_cache));
        memset(rom+0x8000,0xea,64);
        memcpy(rom+0x8000,edgeProgram,sizeof(edgeProgram));
        word_values=2; fixture_event_base=2000;
        for (unsigned i=0;i<sizeof(edgeClocks)/sizeof(edgeClocks[0]);++i)
        for (unsigned phase=0;phase<2;++phase)
        for (unsigned b=0;b<5;++b) {
            fixture_line=edgeClocks[i];
            const Uint32 pc=0xc08000+pollphase[phase];
            const Result ref=execute(pc,0x04,pollbudgets[b],1,2,1);
            const Result got=execute(pc,0x04,pollbudgets[b],1,4,1);
            ++wordcases;
            if (memcmp(&ref,&got,sizeof(ref)) && ++wordfail<=12)
                report("SA1 WORD POLL EDGE FAIL clock=%d phase=%u budget=%d\n",
                       fixture_line,phase,pollbudgets[b]);
        }
    }
    word_values=fixture_line=fixture_event_base=0;
    report("SA1 word poll differential: %u cases, %u admitted, %llu retired, %u failures\n",
           wordcases,word_admitted,(unsigned long long)word_retired,wordfail);
    report("SA1 cached short poll coverage: %u slices\n",word_cached_admitted);
    failures+=wordfail+(!word_admitted)+(!word_cached_admitted);
    if (!selector_clear || !selector_busy || !selector_after || !selector_iram) ++failures;
    report("SA1 selector coverage: clear=%u busy=%u post-row=%u IRAM-only=%u\n",
        selector_clear,selector_busy,selector_after,selector_iram);
    report("SA1 ROM native differential: %u cases, %u failures\n",cases,failures);
    /* Verify the inlined single slow I-RAM event against the normal
       finalizer on the EE, including overlap with a faster access. */
    {
        static Uint8 expected[SNCPU_SA1_BUS_UNIT_MAX];
        unsigned buscases=0,busfail=0;
        const Uint32 slow=(SNCPU_SA1_BUS_IRAM<<19)|(1u<<17);
        for(Uint32 e=8;e<=2048;e+=3) {
            Uint32 dirty=0, finalized=0;
            for(unsigned run=0;run<2;++run) {
                SNCPUSA1BusBeginLine();
                SNCPUSA1BusAppendEvent(e-1,slow|(1u<<16));
                SNCPUSA1BusFinalize(e-1);
                SNCPUSA1BusAppendEvent(e,slow);
                if(run) {
                    if(!SNCPUSA1BusFinalizeSingleIRAM(e-1) ||
                       g_SNCPU_SA1BusFinalized!=1 ||
                       !SNCPUSA1BusFinalizeSingleIRAM(e)) ++busfail;
                } else SNCPUSA1BusFinalize(e);
                if(!run) {
                    memcpy(expected,g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_IRAM],sizeof(expected));
                    dirty=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_IRAM];
                    finalized=g_SNCPU_SA1BusFinalized;
                } else if(memcmp(expected,g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_IRAM],sizeof(expected)) ||
                          dirty!=g_SNCPU_SA1BusDirtyEnd[SNCPU_SA1_BUS_IRAM] ||
                          finalized!=g_SNCPU_SA1BusFinalized) ++busfail;
            }
            ++buscases;
        }
        SNCPUSA1BusBeginLine();
        report("SA1 single I-RAM finalize differential: %u cases, %u failures\n",buscases,busfail);
        failures+=busfail;
    }

    unsigned hostcases=0, hostfailures=0;
    static const Uint32 hostpcs[]={0xC08000,0xC09FFC,0xC09FFF,0xC0FFFE,0x002800,0x003000,0x0037FE,0x7E0100};
    static const Int32 hostbudgets[]={1,7,24,48,3800};
    static const Uint8 hostops[][8]={
        {0xAF,0x00,0x00,0xC1,0xEA,0xEA,0xEA,0xEA},
        {0xAD,0x00,0x30,0x85,0x10,0xEA,0xEA,0xEA},
        {0x8D,0x00,0x30,0xEA,0xEA,0xEA,0xEA,0xEA},
        {0xA9,0x49,0x01,0x69,0x99,0x00,0xEA,0xEA},
        {0xF0,0x02,0xEA,0xEA,0xEA,0xEA,0xEA,0xEA},
        {0xAD,0x00,0x20,0xEA,0xEA,0xEA,0xEA,0xEA},
        {0xAD,0xFF,0x37,0xEA,0xEA,0xEA,0xEA,0xEA},
        {0x8D,0xFE,0x37,0xEA,0xEA,0xEA,0xEA,0xEA},
        {0x2C,0x00,0x30,0xD0,0xFB,0xEA,0xEA,0xEA}
    };
    for (unsigned f=0; f<sizeof(hostops)/sizeof(hostops[0]); ++f)
    for (unsigned p=0; p<sizeof(hostpcs)/sizeof(hostpcs[0]); ++p)
    for (unsigned b=0; b<sizeof(hostbudgets)/sizeof(hostbudgets[0]); ++b)
    for (unsigned w=0; w<3; ++w)
    for (unsigned speed=6; speed<=8; speed+=2)
    for (unsigned trap=0; trap<3; ++trap) {
        memset(rom,0xEA,sizeof(rom));
        const Uint32 pc=hostpcs[p];
        if (trap && pc>=0x2000 && pc<0x4000) continue;
        host_program=hostops[f];
        if ((pc>>16)==0xC0)
            for (unsigned i=0;i<sizeof(hostops[f]);++i)
                rom[(pc&0x30000u)|((pc+i)&0xffffu)]=hostops[f][i];
        const Uint8 flags=(w==2?0xB4:w?0x34:0x04)|(f==3?SNCPU_FLAG_D:0);
        const HostResult ref=execute_host(pc,flags,hostbudgets[b],speed,0,trap);
        const HostResult got=execute_host(pc,flags,hostbudgets[b],speed,1,trap);
        ++hostcases;
        if (memcmp(&ref,&got,sizeof(ref))) {
            if (++hostfailures<=8)
                report("SA1 HOST FAIL fixture=%u pc=%06X P=%02X budget=%d speed=%u trap=%u count=%u/%u PC=%06X/%06X cycles=%d/%d\n",
                       f,pc,flags,hostbudgets[b],speed,trap,ref.count,got.count,ref.result.regs.rPC,got.result.regs.rPC,ref.result.cycles,got.result.cycles);
        }
    }
    report("SA1 HOST recorder differential: %u cases, %u failures\n",hostcases,hostfailures);
    failures+=hostfailures;
    SleepThread();
    return failures!=0;
}
