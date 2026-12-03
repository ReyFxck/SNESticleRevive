#include <string.h>
#include <stddef.h>
#include "types.h"
#include "sncpu.h"
#include "sncpu_c.h"
static SNCpuT cpu;
static unsigned char memory[SNCPU_MEM_SIZE];
static int traps;
static int abortWrites;
void FixtureAbortWrites(int enabled) { abortWrites=enabled; }
static Uint32 trapEvents[128][5];
static Uint32 trapCount;
static void RecordTrap(SNCpuT *pCpu, Uint32 addr, Uint32 data, Uint32 write) {
 if(trapCount<128) {
  Uint32 *e=trapEvents[trapCount++];
  e[0]=addr;e[1]=(Uint32)SNCPUGetCounter(pCpu,SNCPU_COUNTER_LINE);
  e[2]=pCpu->uCpuCycleCount;e[3]=data;e[4]=write;
 }
}
Uint32 FixtureTrapCount(void) { return trapCount; }
void FixtureTrapGet(Uint32 i, Uint32 *out) { memcpy(out,trapEvents[i],sizeof trapEvents[i]); }
void FixtureTraps(int enabled) { traps=enabled; }
static Uint8 SNCPU_TRAPFUNC TrapRead(SNCpuT *pCpu, Uint32 addr) {
 RecordTrap(pCpu,addr,pCpu->uOpenBus,0);
 pCpu->Cycles-=3;
 return memory[addr] ^ pCpu->uOpenBus;
}
static void SNCPU_TRAPFUNC TrapWrite(SNCpuT *pCpu, Uint32 addr, Uint8 data) {
 RecordTrap(pCpu,addr,data,1);
 pCpu->Cycles-=3;
 memory[addr]=data ^ 0x3c;
 if(abortWrites) SNCPUAbort(pCpu);
}
unsigned char *FixtureMemory(void) { return memory; }
void FixtureRun(unsigned char *state) {
 trapCount=0;
 memset(&cpu,0,sizeof cpu); memcpy(&cpu.Regs,state,20);
 memcpy(&cpu.Cycles,state+20,4);memcpy(cpu.Counter,state+24,16);
 cpu.uSignal=state[49];cpu.uOpenBus=state[52];
 memcpy(&cpu.uCpuCycleCount,state+56,4);
 SNCPUSetBank(&cpu,0,SNCPU_MEM_SIZE,memory,TRUE);
 SNCPUSetMemSpeed(&cpu,0,SNCPU_MEM_SIZE,8);
 if(traps) {
  SNCPUSetTrap(&cpu,0x2000,8192,TrapRead,TrapWrite);
  SNCPUSetTrap(&cpu,0x20000,8192,TrapRead,TrapWrite);
 }
 cpu.bRunning=TRUE;
 SNCPUExecute_C(&cpu);
 cpu.bRunning=FALSE;
 cpu.Cycles+=cpu.nAbortCycles;
 cpu.nAbortCycles=0;
 memcpy(state,&cpu.Regs,20);memcpy(state+20,&cpu.Cycles,4);
 memcpy(state+24,cpu.Counter,16);state[49]=cpu.uSignal;state[52]=cpu.uOpenBus;
 memcpy(state+56,&cpu.uCpuCycleCount,4);
}
