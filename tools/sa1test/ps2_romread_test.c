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
        SNCPUSetBank(&cpu,0,sizeof(iram),iram,TRUE);
        SNCPUSetTrap(&cpu,0x2000,0x2000,abort_read,NULL);
        SNCPUSA1FastMemConfig(iram,0xFF,NULL,0,FALSE,0,0);
    }
    SNCPUSetMemSpeed(&cpu,0,SNCPU_MEM_SIZE,SNCPU_CYCLE_FAST);
    SNCPUSA1BusTagCpu(&cpu);
    SNCPUSA1BusSetHost(&host);
    SNCPUSA1BusSetExecCpu(&cpu);
    if (shared) {
        /* Overlapping and disjoint accesses in the first few SA-1 ticks. */
        for (Uint32 clock=8;clock<=48;clock+=8) {
            host.Counter[SNCPU_COUNTER_LINE]=(Int32)clock;
            SNCPUSA1BusRecord(&host,0xC10000,8,1);
            if (fixture) SNCPUSA1BusRecord(&host,0x003000,6,1);
        }
        SNCPUSA1BusFinalize(48);
    }
    cpu.Regs.rPC=pc;
    cpu.Regs.rP=flags;
    cpu.Regs.rE=0;
    cpu.Regs.rA.w=0x9A57;
    cpu.Regs.rX.w=0;
    cpu.Regs.rY.w=0;
    cpu.Regs.rS.w=0x1ff;
    cpu.uOpenBus=0xAB;
    SNCPUAddCycles(&cpu,budget);
    cpu.bRunning=TRUE;
    if (native==2) SNCPUExecute_ASM_SA1Special(&cpu);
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
    if (fixture) memcpy(result.memory,iram+0x10,sizeof(result.memory));
    SNCPUSA1FastMemConfig(NULL,0,NULL,0,FALSE,0,0);
    SNCPUSA1BusSetHost(NULL);
    SNCPUSA1BusSetExecCpu(NULL);
    return result;
}

/* Compare the exact shared host's event stream with the dedicated S-CPU.
   ROM, private WRAM and mixed I-RAM pages exercise all recorder outcomes. */
typedef struct {
    Result result;
    Uint32 count, dropped, callback_count, events[SNCPU_SA1_BUS_EVENT_MAX];
} HostResult;
static Uint8 hostram[0x2000], mixedram[0x2000];
static const Uint8 *host_program;
static unsigned callback_count;
static Uint8 host_abort_read(SNCpuT *pCpu, Uint32 addr)
{
    /* Check visibility at callback entry, then mutate the recorder before
       the interpreter reloads its private count. */
    callback_count=g_SNCPU_SA1BusEventCount;
    SNCPUSA1BusRecord(pCpu,0xC10000,8,1);
    return abort_read(pCpu,addr);
}
static HostResult execute_host(Uint32 pc, Uint8 flags, Int32 budget,
                               unsigned speed, int variant, int trap)
{
    HostResult out;
    memset(&out,0,sizeof(out));
    SNCPUNew(&cpu);
    memset(hostram,0xEA,sizeof(hostram));
    memset(mixedram,0xEA,sizeof(mixedram));
    callback_count=0;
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
        SNCPUSetTrap(&cpu,0x2000,0x2000,host_abort_read,NULL);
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
    out.count=g_SNCPU_SA1BusEventCount;
    out.callback_count=callback_count;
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
        for (int native=1;native<=2;++native) {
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
    for (unsigned shared=0;shared<2;++shared) {
        memset(rom,0xEA,sizeof(rom));
        memcpy(rom+0x8000,fixtures[f],sizeof(fixtures[f]));
        const Uint8 flags=width ? 0x34 : 0x04;
        const Result ref=execute(0xC08000,flags,budgets[b],shared,0,1);
        for (int native=1;native<=2;++native) {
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
    report("SA1 ROM native differential: %u cases, %u failures\n",cases,failures);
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
        {0xAD,0xFF,0x37,0xEA,0xEA,0xEA,0xEA,0xEA}
    };
    for (unsigned f=0; f<sizeof(hostops)/sizeof(hostops[0]); ++f)
    for (unsigned p=0; p<sizeof(hostpcs)/sizeof(hostpcs[0]); ++p)
    for (unsigned b=0; b<sizeof(hostbudgets)/sizeof(hostbudgets[0]); ++b)
    for (unsigned w=0; w<3; ++w)
    for (unsigned speed=6; speed<=8; speed+=2)
    for (unsigned trap=0; trap<2; ++trap) {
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
