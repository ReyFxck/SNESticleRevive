/*
 * SA-1 R5900 native block compiler.
 * Original implementation for SNESticle Revive. Immutable ROM code only;
 * native mode, direct IRAM/BW-RAM, immediate and register operations.
 * All other instructions retain the existing assembly interpreter.
 * Every dispatched guest opcode observes its original positive budget
 * boundary; every shared byte pays the original current contention row.
 */
#ifndef SN_SA1JIT_H
#define SN_SA1JIT_H
#include <kernel.h>
#include <stdint.h>
#include <malloc.h>
#include <stddef.h>
#ifndef SNCPU_SA1_NATIVE_VERIFY
#define SNCPU_SA1_NATIVE_VERIFY 0
#endif
#if SNCPU_SA1_NATIVE_VERIFY
extern void DLog(const char *fmt, ...);
#endif

#define SJ_SLOTS 128u
#define SJ_WORDS 512u
#define SJ_MAXOPS 10u
enum { SJ_ZR=0,SJ_V0=2,SJ_V1=3,SJ_CPU=4,SJ_PTR=5,SJ_ROM=6,SJ_CONFLICT=7,
       SJ_CLOCK=8,SJ_END=9,SJ_MC=10,SJ_P=11,SJ_A=12,SJ_X=13,SJ_Y=14,SJ_PC=15,
       SJ_BUS=24,SJ_DATA=25,SJ_RA=31 };
enum { SJ_LOAD=1,SJ_STORE,SJ_AND,SJ_OR,SJ_XOR,SJ_COMPARE,SJ_BIT,SJ_ADC,SJ_SBC,SJ_INCR,SJ_DECR,
       SJ_TRANSFER,SJ_SHIFT,SJ_FLAG,SJ_NOP,SJ_BRANCH };
enum { SJ_IMM=0,SJ_DP,SJ_DPX,SJ_DPY,SJ_ABS,SJ_ABSX,SJ_ABSY,SJ_LONG,SJ_LONGX,SJ_REG };

typedef struct {
    Uint32 pc, db, dp, flags, config, freeRows;
    const Uint8 *mapping;
    const Uint8 *iram,*bw;
    Uint32 bwMask,bwProtected;
} SJKey;
typedef struct {
    SJKey key;
    Uint16 visits,words;
    Uint8 loop;
#if SNCPU_SA1_NATIVE_VERIFY
    Uint16 ops, checks;
#endif
} SJSlot;
typedef struct {
    Uint32 *code,n,exits[32],exitCount;
    Bool failed;
} SJEmitter;
typedef struct {
    Uint8 kind,mode,width,reg,source,len,internal,branch;
    Uint32 operand;
} SJOp;
typedef struct {
    Uint32 base,lower,upper;
    Uint8 device,indexReg;
} SJAddress;
/* Keep lookup metadata densely packed in EE D-cache. Generated code
   lives in its own 64-byte-aligned executable arena. */
static SJSlot *g_SAJit;
static Uint32 (*g_SAJitCode)[SJ_WORDS];
static Bool g_SAJitNoMemory;
#if SNCPU_SA1_NATIVE_JIT
Uint32 g_SNCPU_SA1NativeCooldown[256];
#endif
static inline void SJDefer(Uint32 pc)
{
#if SNCPU_SA1_NATIVE_JIT && !SNCPU_SA1_NATIVE_VERIFY
    pc&=0xffffffu;
    g_SNCPU_SA1NativeCooldown[(pc^(pc>>8))&255u]=pc|(64u<<24);
#else
    (void)pc;
#endif
}
static Uint32 g_SAJitCalls,g_SAJitHits,g_SAJitBlocks,g_SAJitRetired;
#if SNCPU_SA1_NATIVE_VERIFY
/* Differential check uses private scratch only, and always commits the
   assembly reference result. No game bytes or memory dumps are logged. */
static Uint8 g_SJBeforeRAM[0x40000+0x800],g_SJNativeRAM[0x40000+0x800];
static Uint32 g_SJChecks,g_SJMismatches,g_SJReport;
#endif

static void SJRelease(void)
{
    free(g_SAJit);free(g_SAJitCode);g_SAJit=NULL;g_SAJitCode=NULL;g_SAJitNoMemory=FALSE;
#if SNCPU_SA1_NATIVE_JIT
    memset(g_SNCPU_SA1NativeCooldown,0,sizeof(g_SNCPU_SA1NativeCooldown));
#endif
    g_SAJitCalls=g_SAJitHits=g_SAJitBlocks=g_SAJitRetired=0;
}
void SNCPUSA1NativeInvalidate(void)
{
#if SNCPU_SA1_NATIVE_JIT
    memset(g_SNCPU_SA1NativeCooldown,0,sizeof(g_SNCPU_SA1NativeCooldown));
#endif
    if (g_SAJit) for (Uint32 i=0;i<SJ_SLOTS;++i) {
        g_SAJit[i].visits=g_SAJit[i].words=0;g_SAJit[i].loop=0;
#if SNCPU_SA1_NATIVE_VERIFY
        g_SAJit[i].ops=g_SAJit[i].checks=0;
#endif
    }
}
void SNCPUSA1NativeStats(Uint32 *calls,Uint32 *hits,Uint32 *blocks,Uint32 *retired)
{
    *calls=g_SAJitCalls;*hits=g_SAJitHits;*blocks=g_SAJitBlocks;*retired=g_SAJitRetired;
    g_SAJitCalls=g_SAJitHits=g_SAJitBlocks=g_SAJitRetired=0;
#if SNCPU_SA1_NATIVE_VERIFY
    DLog("[snes-sa1-jit-verify] checked=%u mismatch=%u cumulative=%u",g_SJChecks,g_SJMismatches,g_SJReport);
    g_SJChecks=g_SJMismatches=0;
#endif
}
static inline void SJEmit(SJEmitter *e,Uint32 word)
{
    if (e->n>=SJ_WORDS) {e->failed=TRUE;return;}
    e->code[e->n++]=word;
}
static inline void SJI(SJEmitter *e,Uint32 op,Uint32 rt,Uint32 rs,Uint32 imm)
{ SJEmit(e,(op<<26)|(rs<<21)|(rt<<16)|(imm&0xffffu)); }
static inline void SJR(SJEmitter *e,Uint32 fn,Uint32 rd,Uint32 rs,Uint32 rt)
{ SJEmit(e,(rs<<21)|(rt<<16)|(rd<<11)|fn); }
static inline void SJS(SJEmitter *e,Uint32 fn,Uint32 rd,Uint32 rt,Uint32 shift)
{ SJEmit(e,(rt<<16)|(rd<<11)|(shift<<6)|fn); }
static inline void SJLi(SJEmitter *e,Uint32 rd,Uint32 val)
{
    if (val>>16) {SJI(e,15,rd,0,val>>16);if (val&0xffffu) SJI(e,13,rd,rd,val);}
    else SJI(e,13,rd,0,val);
}
static inline void SJMove(SJEmitter *e,Uint32 rd,Uint32 rs)
{ if (rd!=rs) SJR(e,0x21,rd,rs,0); }
static inline void SJExitIf(SJEmitter *e,Uint32 op,Uint32 rs,Uint32 rt)
{
    if (e->exitCount>=32u) {e->failed=TRUE;return;}
    e->exits[e->exitCount++]=e->n;SJI(e,op,rt,rs,0);SJEmit(e,0);
}
/* Fetch or data access. For a row already behind the cursor the entire
   block is uncontended on that device; otherwise use the exact byte row.
   The BW row includes the preceding tick for a two-tick access. */
static void SJBus(SJEmitter *e,const SJKey *key,Uint32 device,Uint32 bytes)
{
    const Uint32 base=device==SNCPU_SA1_BUS_BWRAM?12u:6u;
    if (key->freeRows&(1u<<device)) {SJI(e,9,SJ_CLOCK,SJ_CLOCK,base*bytes);return;}
    for (Uint32 i=0;i<bytes;++i) {
        if (device==SNCPU_SA1_BUS_ROM) SJR(e,0x21,SJ_V0,SJ_ROM,SJ_CLOCK);
        else {
            SJLi(e,SJ_V0,(Uint32)(uintptr_t)g_SNCPU_SA1BusPenaltyUnits[device]);
            SJR(e,0x21,SJ_V0,SJ_V0,SJ_CLOCK);
        }
        SJI(e,0x24,SJ_V0,SJ_V0,0);
        SJI(e,9,SJ_CLOCK,SJ_CLOCK,base);
        SJR(e,0x21,SJ_CONFLICT,SJ_CONFLICT,SJ_V0);
        SJR(e,0x21,SJ_CLOCK,SJ_CLOCK,SJ_V0);
    }
}
static void SJNFlags(SJEmitter *e,Uint32 reg,Uint32 width)
{
    SJI(e,12,SJ_P,SJ_P,0x7du);
    SJI(e,0x0b,SJ_V0,reg,1);SJS(e,0,SJ_V0,SJ_V0,1);SJR(e,0x25,SJ_P,SJ_P,SJ_V0);
    if (width==2) SJS(e,2,SJ_V0,reg,8);else SJMove(e,SJ_V0,reg);
    SJI(e,12,SJ_V0,SJ_V0,0x80);SJR(e,0x25,SJ_P,SJ_P,SJ_V0);
}
static void SJSetReg(SJEmitter *e,Uint32 reg,Uint32 width,Uint32 src)
{
    if (reg==SJ_A && width==1) {
        SJI(e,12,SJ_A,SJ_A,0xff00);SJR(e,0x25,SJ_A,SJ_A,src);
    } else SJMove(e,reg,src);
}
/* Decode only operations whose complete memory/time effects are emitted.
   DP low-byte penalty is handled explicitly; no indirect/MMIO accesses. */
static Bool SJDecode(SJOp *o,const Uint8 *code,Uint32 available,const SJKey *k)
{
    if (!available) return FALSE;
    memset(o,0,sizeof(*o));o->reg=SJ_A;o->width=(k->flags&SNCPU_FLAG_M)?1:2;
    const Uint8 op=code[0];
    switch(op) {
#define SJ_MEM(code_,kind_,mode_,reg_) case code_:o->kind=kind_;o->mode=mode_;o->reg=reg_;break
    SJ_MEM(0xa9,SJ_LOAD,SJ_IMM,SJ_A);SJ_MEM(0xa5,SJ_LOAD,SJ_DP,SJ_A);
    SJ_MEM(0xb5,SJ_LOAD,SJ_DPX,SJ_A);SJ_MEM(0xaf,SJ_LOAD,SJ_LONG,SJ_A);SJ_MEM(0xbf,SJ_LOAD,SJ_LONGX,SJ_A);
    SJ_MEM(0xad,SJ_LOAD,SJ_ABS,SJ_A);SJ_MEM(0xbd,SJ_LOAD,SJ_ABSX,SJ_A);SJ_MEM(0xb9,SJ_LOAD,SJ_ABSY,SJ_A);
    SJ_MEM(0xa2,SJ_LOAD,SJ_IMM,SJ_X);SJ_MEM(0xa6,SJ_LOAD,SJ_DP,SJ_X);SJ_MEM(0xae,SJ_LOAD,SJ_ABS,SJ_X);
    SJ_MEM(0xb6,SJ_LOAD,SJ_DPY,SJ_X);SJ_MEM(0xbe,SJ_LOAD,SJ_ABSY,SJ_X);
    SJ_MEM(0xa0,SJ_LOAD,SJ_IMM,SJ_Y);SJ_MEM(0xa4,SJ_LOAD,SJ_DP,SJ_Y);SJ_MEM(0xac,SJ_LOAD,SJ_ABS,SJ_Y);
    SJ_MEM(0xb4,SJ_LOAD,SJ_DPX,SJ_Y);SJ_MEM(0xbc,SJ_LOAD,SJ_ABSX,SJ_Y);
    SJ_MEM(0x85,SJ_STORE,SJ_DP,SJ_A);SJ_MEM(0x8d,SJ_STORE,SJ_ABS,SJ_A);
    SJ_MEM(0x95,SJ_STORE,SJ_DPX,SJ_A);SJ_MEM(0x8f,SJ_STORE,SJ_LONG,SJ_A);SJ_MEM(0x9f,SJ_STORE,SJ_LONGX,SJ_A);
    SJ_MEM(0x9d,SJ_STORE,SJ_ABSX,SJ_A);SJ_MEM(0x99,SJ_STORE,SJ_ABSY,SJ_A);
    SJ_MEM(0x86,SJ_STORE,SJ_DP,SJ_X);SJ_MEM(0x8e,SJ_STORE,SJ_ABS,SJ_X);
    SJ_MEM(0x96,SJ_STORE,SJ_DPY,SJ_X);
    SJ_MEM(0x84,SJ_STORE,SJ_DP,SJ_Y);SJ_MEM(0x8c,SJ_STORE,SJ_ABS,SJ_Y);
    SJ_MEM(0x94,SJ_STORE,SJ_DPX,SJ_Y);
    SJ_MEM(0x64,SJ_STORE,SJ_DP,SJ_ZR);SJ_MEM(0x74,SJ_STORE,SJ_DPX,SJ_ZR);
    SJ_MEM(0x9c,SJ_STORE,SJ_ABS,SJ_ZR);SJ_MEM(0x9e,SJ_STORE,SJ_ABSX,SJ_ZR);
    SJ_MEM(0x29,SJ_AND,SJ_IMM,SJ_A);SJ_MEM(0x25,SJ_AND,SJ_DP,SJ_A);SJ_MEM(0x2d,SJ_AND,SJ_ABS,SJ_A);
    SJ_MEM(0x35,SJ_AND,SJ_DPX,SJ_A);SJ_MEM(0x3d,SJ_AND,SJ_ABSX,SJ_A);SJ_MEM(0x39,SJ_AND,SJ_ABSY,SJ_A);SJ_MEM(0x2f,SJ_AND,SJ_LONG,SJ_A);SJ_MEM(0x3f,SJ_AND,SJ_LONGX,SJ_A);
    SJ_MEM(0x09,SJ_OR,SJ_IMM,SJ_A);SJ_MEM(0x05,SJ_OR,SJ_DP,SJ_A);SJ_MEM(0x0d,SJ_OR,SJ_ABS,SJ_A);
    SJ_MEM(0x15,SJ_OR,SJ_DPX,SJ_A);SJ_MEM(0x1d,SJ_OR,SJ_ABSX,SJ_A);SJ_MEM(0x19,SJ_OR,SJ_ABSY,SJ_A);SJ_MEM(0x0f,SJ_OR,SJ_LONG,SJ_A);SJ_MEM(0x1f,SJ_OR,SJ_LONGX,SJ_A);
    SJ_MEM(0x49,SJ_XOR,SJ_IMM,SJ_A);SJ_MEM(0x45,SJ_XOR,SJ_DP,SJ_A);SJ_MEM(0x4d,SJ_XOR,SJ_ABS,SJ_A);
    SJ_MEM(0x55,SJ_XOR,SJ_DPX,SJ_A);SJ_MEM(0x5d,SJ_XOR,SJ_ABSX,SJ_A);SJ_MEM(0x59,SJ_XOR,SJ_ABSY,SJ_A);SJ_MEM(0x4f,SJ_XOR,SJ_LONG,SJ_A);SJ_MEM(0x5f,SJ_XOR,SJ_LONGX,SJ_A);
    SJ_MEM(0xc9,SJ_COMPARE,SJ_IMM,SJ_A);SJ_MEM(0xc5,SJ_COMPARE,SJ_DP,SJ_A);SJ_MEM(0xcd,SJ_COMPARE,SJ_ABS,SJ_A);
    SJ_MEM(0xd5,SJ_COMPARE,SJ_DPX,SJ_A);SJ_MEM(0xdd,SJ_COMPARE,SJ_ABSX,SJ_A);SJ_MEM(0xd9,SJ_COMPARE,SJ_ABSY,SJ_A);SJ_MEM(0xcf,SJ_COMPARE,SJ_LONG,SJ_A);SJ_MEM(0xdf,SJ_COMPARE,SJ_LONGX,SJ_A);
    SJ_MEM(0xe0,SJ_COMPARE,SJ_IMM,SJ_X);SJ_MEM(0xe4,SJ_COMPARE,SJ_DP,SJ_X);SJ_MEM(0xec,SJ_COMPARE,SJ_ABS,SJ_X);
    SJ_MEM(0xc0,SJ_COMPARE,SJ_IMM,SJ_Y);SJ_MEM(0xc4,SJ_COMPARE,SJ_DP,SJ_Y);SJ_MEM(0xcc,SJ_COMPARE,SJ_ABS,SJ_Y);
    SJ_MEM(0x69,SJ_ADC,SJ_IMM,SJ_A);SJ_MEM(0x65,SJ_ADC,SJ_DP,SJ_A);
    SJ_MEM(0x6d,SJ_ADC,SJ_ABS,SJ_A);SJ_MEM(0x7d,SJ_ADC,SJ_ABSX,SJ_A);SJ_MEM(0x79,SJ_ADC,SJ_ABSY,SJ_A);
    SJ_MEM(0x75,SJ_ADC,SJ_DPX,SJ_A);SJ_MEM(0x6f,SJ_ADC,SJ_LONG,SJ_A);SJ_MEM(0x7f,SJ_ADC,SJ_LONGX,SJ_A);
    SJ_MEM(0xe9,SJ_SBC,SJ_IMM,SJ_A);SJ_MEM(0xe5,SJ_SBC,SJ_DP,SJ_A);
    SJ_MEM(0xed,SJ_SBC,SJ_ABS,SJ_A);SJ_MEM(0xfd,SJ_SBC,SJ_ABSX,SJ_A);SJ_MEM(0xf9,SJ_SBC,SJ_ABSY,SJ_A);
    SJ_MEM(0xf5,SJ_SBC,SJ_DPX,SJ_A);SJ_MEM(0xef,SJ_SBC,SJ_LONG,SJ_A);SJ_MEM(0xff,SJ_SBC,SJ_LONGX,SJ_A);
    SJ_MEM(0x89,SJ_BIT,SJ_IMM,SJ_A);SJ_MEM(0x24,SJ_BIT,SJ_DP,SJ_A);SJ_MEM(0x2c,SJ_BIT,SJ_ABS,SJ_A);
    SJ_MEM(0x34,SJ_BIT,SJ_DPX,SJ_A);SJ_MEM(0x3c,SJ_BIT,SJ_ABSX,SJ_A);
    SJ_MEM(0xe8,SJ_INCR,SJ_REG,SJ_X);SJ_MEM(0xc8,SJ_INCR,SJ_REG,SJ_Y);
    SJ_MEM(0xca,SJ_DECR,SJ_REG,SJ_X);SJ_MEM(0x88,SJ_DECR,SJ_REG,SJ_Y);
    SJ_MEM(0x1a,SJ_INCR,SJ_REG,SJ_A);SJ_MEM(0x3a,SJ_DECR,SJ_REG,SJ_A);
#undef SJ_MEM
    case 0xaa:o->kind=SJ_TRANSFER;o->reg=SJ_X;o->source=SJ_A;break;
    case 0xa8:o->kind=SJ_TRANSFER;o->reg=SJ_Y;o->source=SJ_A;break;
    case 0x8a:o->kind=SJ_TRANSFER;o->reg=SJ_A;o->source=SJ_X;break;
    case 0x98:o->kind=SJ_TRANSFER;o->reg=SJ_A;o->source=SJ_Y;break;
    case 0x9b:o->kind=SJ_TRANSFER;o->reg=SJ_Y;o->source=SJ_X;break;
    case 0xbb:o->kind=SJ_TRANSFER;o->reg=SJ_X;o->source=SJ_Y;break;
    case 0x0a:case 0x2a:case 0x4a:case 0x6a:o->kind=SJ_SHIFT;break;
    case 0x18:case 0x38:case 0xb8:o->kind=SJ_FLAG;o->operand=op;break;
    case 0xea:o->kind=SJ_NOP;break;
    case 0x10:case 0x30:case 0x50:case 0x70:case 0x90:case 0xb0:
    case 0xd0:case 0xf0:case 0x80:o->kind=SJ_BRANCH;o->branch=op;break;
    default:return FALSE;
    }
    if ((o->kind==SJ_ADC || o->kind==SJ_SBC) && (k->flags&SNCPU_FLAG_D)) return FALSE;
    if (o->reg==SJ_X || o->reg==SJ_Y) o->width=(k->flags&SNCPU_FLAG_X)?1:2;
    if (o->kind>=SJ_INCR && o->kind!=SJ_BRANCH) {o->mode=SJ_REG;o->len=1;o->internal=1;return TRUE;}
    if (o->kind==SJ_BRANCH) {if (available<2) return FALSE;o->len=2;o->operand=code[1];return TRUE;}
    const Bool dp=o->mode==SJ_DP||o->mode==SJ_DPX||o->mode==SJ_DPY;
    const Bool lng=o->mode==SJ_LONG||o->mode==SJ_LONGX;
    o->len=o->mode==SJ_IMM?1+o->width:dp?2:lng?4:3;
    if (available<o->len) return FALSE;
    o->operand=code[1]|(o->len>=3?(Uint32)code[2]<<8:0)|
        (o->len==4?(Uint32)code[3]<<16:0);
    if (dp) o->internal=((k->dp&0xffu)?1:0)+(o->mode!=SJ_DP?1:0);
    /* Indexed reads with X=8 have dynamic page crossing. Use the general
       core for that case; native X=16 and all indexed stores cost one. */
    if (o->mode==SJ_ABSX || o->mode==SJ_ABSY) {
        if (o->kind!=SJ_STORE && (k->flags&SNCPU_FLAG_X)) return FALSE;
        o->internal=1;
    }
    return TRUE;
}
static Bool SJResolve(const SNCpuT *cpu,const SJOp *o,const SJKey *k,SJAddress *a)
{
    memset(a,0,sizeof(*a));
    if (o->mode==SJ_IMM || o->mode==SJ_REG || o->kind==SJ_BRANCH) return TRUE;
    const Bool dp=o->mode==SJ_DP||o->mode==SJ_DPX||o->mode==SJ_DPY;
    const Bool lng=o->mode==SJ_LONG||o->mode==SJ_LONGX;
    const Uint32 addr=dp?(Uint16)(k->dp+o->operand):lng?o->operand:k->db|o->operand;
    const Uint32 bank=addr>>16,low=addr&0xffffu;
    const Bool sys=bank<0x40u||(bank>=0x80u&&bank<0xc0u);
    const Bool indexed=o->mode==SJ_ABSX||o->mode==SJ_ABSY||o->mode==SJ_DPX||
        o->mode==SJ_DPY||o->mode==SJ_LONGX;
    const Uint8 indexReg=(o->mode==SJ_ABSY||o->mode==SJ_DPY)?SJ_Y:SJ_X;
    const Bool write=o->kind==SJ_STORE;
    if (sys && ((low<0x800u && low+o->width<=0x800u) ||
         (low>=0x3000u && low+o->width<=0x3800u))) {
        Uint32 physical=low&0x7ffu;
        if (!k->iram) return FALSE;
        if (indexed) {
            /* Restrict dynamic accesses to the same physical I-RAM
               mirror. Indexed stores require every protection bit open. */
            if (write && (k->config&0xffu)!=0xffu) return FALSE;
            const Uint32 mirror=low&~0x7ffu;
            a->base=(Uint32)(uintptr_t)k->iram-mirror;
            a->lower=low;a->upper=mirror+0x800u-o->width+1u;
            a->indexReg=indexReg;a->device=SNCPU_SA1_BUS_IRAM;
            return TRUE;
        }
        if (write) {
            const Uint32 mask=(1u<<(physical>>8))|(1u<<((physical+o->width-1u)>>8));
            if ((k->config&mask)!=mask) return FALSE;
        }
        a->base=(Uint32)(uintptr_t)(k->iram+physical);a->device=SNCPU_SA1_BUS_IRAM;return TRUE;
    }
    /* Linear BW-RAM window only, not bitmap or alias wrap. A dynamic X/Y
       index is range-checked before retiring the opcode. */
    const Uint32 map=(k->config>>8)&0xffu;
    if (sys && low>=0x6000u && low<0x8000u && !(map&0x80u) &&
        k->bw && k->bwMask!=0xffffffffu && k->bwMask>=0x1fffu) {
        const Uint32 page=(map&0x1fu)<<13;
        if (write && !(k->config&0x10000u) && page<k->bwProtected) return FALSE;
        const Uint32 off=page&k->bwMask;
        a->device=SNCPU_SA1_BUS_BWRAM;
        if (indexed) {
            a->base=(Uint32)(uintptr_t)(k->bw+off)-0x6000u;
            a->lower=low;a->upper=0x8000u-o->width+1u;
            a->indexReg=indexReg;
            return TRUE;
        }
        if (low+o->width>0x8000u) return FALSE;
        a->base=(Uint32)(uintptr_t)(k->bw+off+(low-0x6000u));return TRUE;
    }
    /* Immutable data ROM uses the same exact byte contention row as
       opcode fetch. Indexed reads stay in the live mapped page; crossing
       or wrapping reads are handed back before the opcode starts. */
    if (!write && SNCPUSA1BusType(addr,TRUE)==SNCPU_SA1_BUS_ROM) {
        const SNCpuBankT *dataBank=&cpu->Bank[addr>>SNCPU_BANK_SHIFT];
        const Uint32 end=(low&~(Uint32)SNCPU_BANK_MASK)+SNCPU_BANK_SIZE;
        if (!dataBank->pMem || dataBank->bRAM ||
            dataBank->uBankCycle!=SNCPU_CYCLE_FAST || low+o->width>end) return FALSE;
        a->device=SNCPU_SA1_BUS_ROM;
        if (indexed) {
            a->base=(Uint32)(uintptr_t)(dataBank->pMem+(addr&0xff0000u));
            a->lower=low;a->upper=end-o->width+1u;
            a->indexReg=indexReg;
        } else a->base=(Uint32)(uintptr_t)(dataBank->pMem+addr);
        return TRUE;
    }
    if (bank>=0x40 && bank<0x60 && k->bw && k->bwMask!=0xffffffffu) {
        const Uint32 off=addr&0x3ffffu;
        if (write && !(k->config&0x10000u) && off<k->bwProtected) return FALSE;
        if ((off&k->bwMask)+o->width>k->bwMask+1u || off+o->width>0x40000u) return FALSE;
        if (indexed) {
            const Uint32 physical=off&k->bwMask;
            const Uint32 upperBank=0x10000u-o->width+1u;
            const Uint32 upperPhysical=low+k->bwMask+1u-physical-o->width+1u;
            a->base=(Uint32)(uintptr_t)(k->bw+physical)-low;
            a->lower=low;a->upper=upperBank<upperPhysical?upperBank:upperPhysical;
            a->indexReg=indexReg;a->device=SNCPU_SA1_BUS_BWRAM;return TRUE;
        }
        a->base=(Uint32)(uintptr_t)(k->bw+(off&k->bwMask));a->device=SNCPU_SA1_BUS_BWRAM;return TRUE;
    }
    return FALSE;
}
static void SJEmitOp(SJEmitter *e,const SJKey *key,const SJOp *o,const SJAddress *a)
{
    if (a->device) {
        if (a->indexReg) {
            SJLi(e,SJ_V0,a->lower);SJR(e,0x21,SJ_V0,SJ_V0,a->indexReg);
            SJLi(e,SJ_V1,a->upper);SJR(e,0x2b,SJ_V1,SJ_V0,SJ_V1);SJExitIf(e,4,SJ_V1,0);
            SJLi(e,SJ_PTR,a->base);SJR(e,0x21,SJ_PTR,SJ_PTR,SJ_V0);
        } else SJLi(e,SJ_PTR,a->base);
    }
    SJBus(e,key,SNCPU_SA1_BUS_ROM,o->len);
    if (o->internal) SJI(e,9,SJ_CLOCK,SJ_CLOCK,6u*o->internal);
    const Uint32 width=o->width,mask=width==2?0xffffu:0xffu;
    if (o->kind==SJ_BRANCH) {
        SJLi(e,SJ_BUS,o->operand&0xffu);
        SJI(e,9,SJ_PC,SJ_PC,2);SJI(e,9,SJ_MC,SJ_MC,2);
        if (o->branch!=0x80) {
            const Uint32 flag=o->branch<0x40?SNCPU_FLAG_N:o->branch<0x80?SNCPU_FLAG_V:
                o->branch<0xc0?SNCPU_FLAG_C:SNCPU_FLAG_Z;
            SJI(e,12,SJ_V0,SJ_P,flag);
            SJExitIf(e,(o->branch&0x20)?4:5,SJ_V0,0);
        }
        /* Caller excludes program-bank wrapping candidates. */
        SJI(e,9,SJ_PC,SJ_PC,(Int8)o->operand);
        SJI(e,9,SJ_CLOCK,SJ_CLOCK,6);SJI(e,9,SJ_MC,SJ_MC,1);
        return;
    }
    if (o->mode==SJ_REG) {
        /* Last bus byte is the opcode. The caller fills it before emission. */
        SJLi(e,SJ_BUS,o->branch);
        if (o->kind==SJ_INCR || o->kind==SJ_DECR) {
            SJI(e,9,SJ_DATA,o->reg,o->kind==SJ_INCR?1:0xffffu);
            SJI(e,12,SJ_DATA,SJ_DATA,mask);SJSetReg(e,o->reg,width,SJ_DATA);SJNFlags(e,SJ_DATA,width);
        } else if (o->kind==SJ_TRANSFER) {
            SJI(e,12,SJ_DATA,o->source,mask);SJSetReg(e,o->reg,width,SJ_DATA);SJNFlags(e,SJ_DATA,width);
        } else if (o->kind==SJ_SHIFT) {
            const Bool right=(o->branch&0x40)!=0;
            const Bool rotate=(o->branch&0x20)!=0;
            SJI(e,12,SJ_DATA,SJ_A,mask);
            if (rotate) SJI(e,12,SJ_V1,SJ_P,SNCPU_FLAG_C);
            if (right) SJI(e,12,SJ_V0,SJ_DATA,1);
            else SJS(e,2,SJ_V0,SJ_DATA,width==2?15:7);
            SJI(e,12,SJ_P,SJ_P,0xfe);SJR(e,0x25,SJ_P,SJ_P,SJ_V0);
            SJS(e,right?2:0,SJ_DATA,SJ_DATA,1);
            if (rotate) {
                if (right) SJS(e,0,SJ_V1,SJ_V1,width==2?15:7);
                SJR(e,0x25,SJ_DATA,SJ_DATA,SJ_V1);
            }
            SJI(e,12,SJ_DATA,SJ_DATA,mask);SJSetReg(e,SJ_A,width,SJ_DATA);
            SJNFlags(e,SJ_DATA,width);
        } else if (o->kind==SJ_FLAG) {
            if (o->operand==0x38) SJI(e,13,SJ_P,SJ_P,SNCPU_FLAG_C);
            else SJI(e,12,SJ_P,SJ_P,o->operand==0x18?0xfe:0xbf);
        }
    } else {
        if (o->kind==SJ_STORE) {
            SJBus(e,key,a->device,width);SJI(e,0x28,o->reg,SJ_PTR,0);
            if (width==2) {SJS(e,2,SJ_BUS,o->reg,8);SJI(e,0x28,SJ_BUS,SJ_PTR,1);}
            else SJI(e,12,SJ_BUS,o->reg,0xff);
        } else {
            if (o->mode==SJ_IMM) {SJLi(e,SJ_DATA,o->operand);SJLi(e,SJ_BUS,width==2?o->operand>>8:o->operand);}
            else {
                SJBus(e,key,a->device,width);SJI(e,0x24,SJ_DATA,SJ_PTR,0);
                if (width==2) {SJI(e,0x24,SJ_BUS,SJ_PTR,1);SJS(e,0,SJ_V0,SJ_BUS,8);SJR(e,0x25,SJ_DATA,SJ_DATA,SJ_V0);}
                else SJMove(e,SJ_BUS,SJ_DATA);
            }
            switch(o->kind) {
            case SJ_LOAD:SJSetReg(e,o->reg,width,SJ_DATA);SJNFlags(e,SJ_DATA,width);break;
            case SJ_AND:case SJ_OR:case SJ_XOR:
                SJR(e,o->kind==SJ_AND?0x24:o->kind==SJ_OR?0x25:0x26,SJ_DATA,o->reg,SJ_DATA);
                SJI(e,12,SJ_DATA,SJ_DATA,mask);SJSetReg(e,o->reg,width,SJ_DATA);SJNFlags(e,SJ_DATA,width);break;
            case SJ_COMPARE:
                SJI(e,12,SJ_V1,o->reg,mask);SJR(e,0x2b,SJ_V0,SJ_V1,SJ_DATA);
                SJI(e,14,SJ_V0,SJ_V0,1);SJI(e,12,SJ_P,SJ_P,0xfe);
                SJR(e,0x25,SJ_P,SJ_P,SJ_V0);
                SJR(e,0x23,SJ_DATA,SJ_V1,SJ_DATA);SJI(e,12,SJ_DATA,SJ_DATA,mask);SJNFlags(e,SJ_DATA,width);break;
            case SJ_ADC:case SJ_SBC:
                /* Binary ADC and SBC (complemented operand), with the
                   full carry-out and signed-overflow rule. Decimal mode
                   never enters these leaves. Preserve B for 8-bit A. */
                SJI(e,12,SJ_V1,SJ_A,mask);
                if (o->kind==SJ_SBC) SJI(e,14,SJ_DATA,SJ_DATA,mask);
                SJI(e,12,SJ_V0,SJ_P,SNCPU_FLAG_C);
                SJR(e,0x21,SJ_PTR,SJ_V1,SJ_DATA);
                SJR(e,0x21,SJ_PTR,SJ_PTR,SJ_V0);
                SJR(e,0x26,SJ_V0,SJ_V1,SJ_DATA);
                SJR(e,0x27,SJ_V0,SJ_V0,0);
                SJR(e,0x26,SJ_V1,SJ_V1,SJ_PTR);
                SJR(e,0x24,SJ_V0,SJ_V0,SJ_V1);
                SJS(e,2,SJ_V0,SJ_V0,width==2?9:1);
                SJI(e,12,SJ_V0,SJ_V0,SNCPU_FLAG_V);
                SJI(e,12,SJ_P,SJ_P,0xbe);
                SJR(e,0x25,SJ_P,SJ_P,SJ_V0);
                SJS(e,2,SJ_V0,SJ_PTR,width==2?16:8);
                SJR(e,0x25,SJ_P,SJ_P,SJ_V0);
                SJI(e,12,SJ_DATA,SJ_PTR,mask);
                SJSetReg(e,SJ_A,width,SJ_DATA);SJNFlags(e,SJ_DATA,width);break;
            case SJ_BIT:
                if (o->mode!=SJ_IMM) {
                    SJI(e,12,SJ_P,SJ_P,0x3f);
                    if (width==2) SJS(e,2,SJ_V0,SJ_DATA,8);else SJMove(e,SJ_V0,SJ_DATA);
                    SJI(e,12,SJ_V0,SJ_V0,0xc0);SJR(e,0x25,SJ_P,SJ_P,SJ_V0);
                }
                SJR(e,0x24,SJ_V0,o->reg,SJ_DATA);SJI(e,0x0b,SJ_V0,SJ_V0,1);
                SJS(e,0,SJ_V0,SJ_V0,1);SJI(e,12,SJ_P,SJ_P,0xfd);SJR(e,0x25,SJ_P,SJ_P,SJ_V0);break;
            }
        }
    }
    SJI(e,9,SJ_PC,SJ_PC,o->len);
    SJI(e,9,SJ_MC,SJ_MC,o->len+o->internal+(a->device?width:0));
}
static Uint16 SJCompile(const SNCpuT *cpu,SJSlot *slot,const SJKey *key)
{
    Uint32 *nativeCode=g_SAJitCode[slot-g_SAJit];
    SJEmitter e={nativeCode,0,{0},0,FALSE};
    SJOp plan[SJ_MAXOPS];SJAddress addresses[SJ_MAXOPS];
    Uint32 pc=key->pc,planned=0,need=0,dirty=0;
    while (planned<SJ_MAXOPS) {
        if ((pc>>SNCPU_BANK_SHIFT)!=(key->pc>>SNCPU_BANK_SHIFT)) break;
        Uint32 avail=SNCPU_BANK_SIZE-(pc&SNCPU_BANK_MASK);
        if (avail>0x10000u-(pc&0xffffu)) avail=0x10000u-(pc&0xffffu);
        const Uint8 *code=key->mapping+pc;
        SJOp *o=&plan[planned];SJAddress *a=&addresses[planned];
        if (!SJDecode(o,code,avail,key)||!SJResolve(cpu,o,key,a)||
            (pc&0xffffu)+o->len>=0x10000u) break;
        if (o->kind==SJ_BRANCH) {
            const Int32 dest=(Int32)(pc&0xffffu)+2+(Int8)o->operand;
            if (dest<0||dest>0xffff||avail<=2) break;
        }
        if (o->mode==SJ_REG) o->branch=code[0];
        if (a->indexReg) need|=1u<<a->indexReg;
        if (o->kind!=SJ_NOP) {
            if (o->kind!=SJ_FLAG && o->kind!=SJ_BRANCH) need|=1u<<o->reg;
            if (o->kind==SJ_TRANSFER) need|=1u<<o->source;
            if (o->kind!=SJ_STORE) need|=1u<<SJ_P;
            if (o->kind!=SJ_STORE && o->kind!=SJ_BRANCH) {
                dirty|=1u<<SJ_P;
                if (o->kind!=SJ_COMPARE && o->kind!=SJ_BIT && o->kind!=SJ_FLAG)
                    dirty|=1u<<o->reg;
            }
        }
        ++planned;pc+=o->len;
        if (o->kind==SJ_BRANCH) break;
    }
    SJI(&e,0x23,SJ_END,SJ_CPU,32);SJI(&e,0x23,SJ_V0,SJ_CPU,20);
    SJR(&e,0x23,SJ_CLOCK,SJ_END,SJ_V0);SJMove(&e,SJ_MC,0);SJMove(&e,SJ_CONFLICT,0);
    if (need&(1u<<SJ_A)) SJI(&e,0x25,SJ_A,SJ_CPU,0);
    if (need&(1u<<SJ_X)) SJI(&e,0x25,SJ_X,SJ_CPU,2);
    if (need&(1u<<SJ_Y)) SJI(&e,0x25,SJ_Y,SJ_CPU,4);
    if (need&(1u<<SJ_P)) SJI(&e,0x24,SJ_P,SJ_CPU,8);
    SJI(&e,0x23,SJ_PC,SJ_CPU,12);SJI(&e,0x24,SJ_BUS,SJ_CPU,52);
    if (!(key->freeRows&(1u<<SNCPU_SA1_BUS_ROM)))
        SJLi(&e,SJ_ROM,(Uint32)(uintptr_t)g_SNCPU_SA1BusPenaltyUnits[SNCPU_SA1_BUS_ROM]);
    const Uint32 bodyStart=e.n;
    Uint32 ops=0, emittedPC=key->pc;
    slot->loop=0;
    for (;ops<planned && e.n<SJ_WORDS-110u;) {
        const SJOp *o=&plan[ops];
        SJEmitOp(&e,key,o,&addresses[ops]);++ops;emittedPC+=o->len;
        if (o->kind==SJ_BRANCH) {
            /* A closed native back edge keeps guest registers live. The
               branch itself has already paid its exact fetch/taken clocks;
               no next iteration enters on a depleted original budget.
               Only immutable ROM, direct RAM and fixed M/X/D modes are
               admitted. Dynamic address guards remain inside every pass. */
            const Uint32 target=(emittedPC&0xff0000u)|
                ((emittedPC+(Int8)o->operand)&0xffffu);
            if (target==key->pc) {
                SJR(&e,0x2b,SJ_V0,SJ_CLOCK,SJ_END);
                const Int32 rel=(Int32)bodyStart-(Int32)e.n-1;
                SJI(&e,5,0,SJ_V0,rel);SJEmit(&e,0);
                slot->loop=1;
            }
            break;
        }
        SJR(&e,0x2b,SJ_V0,SJ_CLOCK,SJ_END);SJExitIf(&e,4,SJ_V0,0);
    }
    /* One- and two-op leaves rarely amortize EE entry/exit. Retain them
       for the verifier, but reject them for native timing experiments. */
#if SNCPU_SA1_NATIVE_VERIFY
    if (!ops || e.failed) return 0;
#else
    if (ops<3 || e.failed) return 0;
#endif
    const Uint32 exit=e.n;
    for (Uint32 i=0;i<e.exitCount;++i) e.code[e.exits[i]]|=(exit-e.exits[i]-1u)&0xffffu;
    SJR(&e,0x23,SJ_V0,SJ_END,SJ_CLOCK);SJI(&e,0x2b,SJ_V0,SJ_CPU,20);
    if (dirty&(1u<<SJ_A)) SJI(&e,0x29,SJ_A,SJ_CPU,0);
    if (dirty&(1u<<SJ_X)) SJI(&e,0x29,SJ_X,SJ_CPU,2);
    if (dirty&(1u<<SJ_Y)) SJI(&e,0x29,SJ_Y,SJ_CPU,4);
    if (dirty&(1u<<SJ_P)) SJI(&e,0x28,SJ_P,SJ_CPU,8);
    SJI(&e,0x2b,SJ_PC,SJ_CPU,12);SJI(&e,0x28,SJ_BUS,SJ_CPU,52);
    SJI(&e,0x23,SJ_V0,SJ_CPU,56);SJR(&e,0x21,SJ_V0,SJ_V0,SJ_MC);SJI(&e,0x2b,SJ_V0,SJ_CPU,56);
    SJR(&e,8,0,SJ_RA,0);SJMove(&e,SJ_V0,SJ_CONFLICT);
    if (e.failed) return 0;
#if SNCPU_SA1_NATIVE_VERIFY
    slot->ops=(Uint16)ops;
    slot->checks=0;
#endif
    SyncDCache(nativeCode,nativeCode+e.n);FlushCache(2);
    return (Uint16)e.n;
}

#if SNCPU_SA1_NATIVE_VERIFY
typedef Uint32 (*SJVerifyFunc)(SNCpuT *);
static Uint32 SJVerify(SNCpuT *cpu,SJSlot *slot,const SJKey *key)
{
    /* Only sample compiled leaves; the original interpreter takes all
       unsampled slices. Limit memory copies to native RAM configurations. */
    if (slot->checks>=16 || !key->iram) return 0;
    if (key->bw && key->bwMask>0x3ffffu) return 0;
    ++slot->checks;
    const Uint32 bw=key->bw?key->bwMask+1u:0;
    const Uint32 head=offsetof(SNCpuT,Bank);
    Uint8 before[offsetof(SNCpuT,Bank)],native[offsetof(SNCpuT,Bank)];
    memcpy(before,cpu,head);
    memcpy(g_SJBeforeRAM,key->iram,0x800);
    if (bw) memcpy(g_SJBeforeRAM+0x800,key->bw,bw);
    const Uint32 conflicts=g_SNCPU_SA1BusConflictTicks;
    const Uint32 jitConflict=((SJVerifyFunc)(void *)g_SAJitCode[slot-g_SAJit])(cpu)/SNCPU_CYCLE_FAST;
    memcpy(native,cpu,head);
    memcpy(g_SJNativeRAM,key->iram,0x800);
    if (bw) memcpy(g_SJNativeRAM+0x800,key->bw,bw);
    memcpy(cpu,before,head);
    memcpy((void *)key->iram,g_SJBeforeRAM,0x800);
    if (bw) memcpy((void *)key->bw,g_SJBeforeRAM+0x800,bw);
    g_SNCPU_SA1BusConflictTicks=conflicts;
    const Uint32 initial=cpu->uCpuCycleCount;
    for (Uint32 i=0;i<slot->ops && cpu->Cycles>0;) {
        const Uint32 pc=cpu->Regs.rPC;
        if ((pc>>SNCPU_BANK_SHIFT)!=(key->pc>>SNCPU_BANK_SHIFT)) break;
        Uint32 avail=SNCPU_BANK_SIZE-(pc&SNCPU_BANK_MASK);
        if (avail>0x10000u-(pc&0xffffu)) avail=0x10000u-(pc&0xffffu);
        SJOp op; SJAddress addr;
        if (!SJDecode(&op,key->mapping+pc,avail,key)||!SJResolve(cpu,&op,key,&addr)) break;
        if (addr.indexReg) {
            const Uint32 index=addr.indexReg==SJ_X?cpu->Regs.rX.w:cpu->Regs.rY.w;
            if (addr.lower+index>=addr.upper) break;
        }
        /* Force a single opcode while retaining the exact start clock. */
        const Int32 adjust=1-cpu->Cycles;
        SNCPUAddCycles(cpu,adjust);
        SNCPUExecute_ASM_SA1Dispatch(cpu);
        SNCPUAddCycles(cpu,-adjust);
        ++i;
        if (cpu->uSignal || cpu->nAbortCycles) break;
        if (op.kind==SJ_BRANCH) {
            if (slot->loop && cpu->Regs.rPC==key->pc) i=0;
            else break;
        }
    }
    ++g_SJChecks;
    const Uint32 refConflict=g_SNCPU_SA1BusConflictTicks-conflicts;
    if (memcmp(native,cpu,head) || jitConflict!=refConflict ||
        memcmp(g_SJNativeRAM,key->iram,0x800) ||
        (bw && memcmp(g_SJNativeRAM+0x800,key->bw,bw))) {
        ++g_SJMismatches;
        if (++g_SJReport<=24) {
            SNCpuRegsT nr;
            Int32 jitCycles;
            Uint32 jitMachine;
            memcpy(&nr,native,sizeof(nr));
            memcpy(&jitCycles,native+offsetof(SNCpuT,Cycles),sizeof(jitCycles));
            memcpy(&jitMachine,native+offsetof(SNCpuT,uCpuCycleCount),sizeof(jitMachine));
            DLog("[snes-sa1-jit-diverge] pc=%06X ops=%u mode=%02X native/ref pc=%06X/%06X p=%02X/%02X a=%04X/%04X x=%04X/%04X y=%04X/%04X cyc=%d/%d machine=%u/%u bus=%02X/%02X conflict=%u/%u ram=%u/%u",
                 key->pc,slot->ops,key->flags,nr.rPC,cpu->Regs.rPC,nr.rP,cpu->Regs.rP,
                 nr.rA.w,cpu->Regs.rA.w,nr.rX.w,cpu->Regs.rX.w,nr.rY.w,cpu->Regs.rY.w,
                 jitCycles,cpu->Cycles,jitMachine,cpu->uCpuCycleCount,
                 native[offsetof(SNCpuT,uOpenBus)],cpu->uOpenBus,jitConflict,refConflict,
                 memcmp(g_SJNativeRAM,key->iram,0x800)!=0,
                 bw && memcmp(g_SJNativeRAM+0x800,key->bw,bw)!=0);
        }
        slot->words=0xffffu;
    }
    return cpu->uCpuCycleCount-initial;
}
#endif

Uint32 SNCPUSA1ExecuteNative(SNCpuT *cpu)
{
    /* Very short slices are precisely where native register setup costs
       matter. Only immutable code is eligible; mode/sidecar changes select
       a different entry. No guessed timing or skipped guest instruction. */
    if (cpu->Cycles<=0||cpu->Regs.rE||cpu->uSignal||cpu->nAbortCycles||cpu->uIrqPending||
        !g_SNCPU_SA1IRAM || ((cpu->Regs.rP&SNCPU_FLAG_X) &&
        ((cpu->Regs.rX.w|cpu->Regs.rY.w)&0xff00u))) return 0;
    const Int32 now=SNCPUGetCounter(cpu,SNCPU_COUNTER_LINE);
    if (now<0||(Uint32)cpu->Cycles>=SNCPU_SA1_BUS_UNIT_MAX-128u||
        (Uint32)now>SNCPU_SA1_BUS_UNIT_MAX-128u-(Uint32)cpu->Cycles) return 0;
    const Uint32 pc=cpu->Regs.rPC;
    const SNCpuBankT *bank=&cpu->Bank[pc>>SNCPU_BANK_SHIFT];
    if (!bank->pMem||bank->bRAM||bank->uBankCycle!=SNCPU_CYCLE_FAST||
        SNCPUSA1BusType(pc,TRUE)!=SNCPU_SA1_BUS_ROM) {SJDefer(pc);return 0;}
    if (!g_SAJit) {
        if (g_SAJitNoMemory) return 0;
        g_SAJit=(SJSlot *)memalign(64,SJ_SLOTS*sizeof(SJSlot));
        g_SAJitCode=memalign(64,SJ_SLOTS*sizeof(*g_SAJitCode));
        if (!g_SAJit || !g_SAJitCode) {
            free(g_SAJit);free(g_SAJitCode);g_SAJit=NULL;g_SAJitCode=NULL;
            g_SAJitNoMemory=TRUE;return 0;
        }
        memset(g_SAJit,0,SJ_SLOTS*sizeof(SJSlot));
    }
    const Uint32 db=cpu->Regs.rDB, dp=cpu->Regs.rDP;
    const Uint32 flags=cpu->Regs.rP&(SNCPU_FLAG_M|SNCPU_FLAG_X|SNCPU_FLAG_D);
    Uint32 freeRows=0;
    for (Uint32 i=1;i<=SNCPU_SA1_BUS_IRAM;++i)
        if ((Uint32)now>=g_SNCPU_SA1BusDirtyEnd[i]) freeRows|=1u<<i;
    const Uint32 hash=(pc^(pc>>8)^(flags<<1)^(freeRows<<3)^db^(db>>12))&(SJ_SLOTS-1u);
    SJSlot *slot=&g_SAJit[hash];
    ++g_SAJitCalls;
    /* Reject occupied hash collisions using the cheap architectural
       prefix before fetching every sidecar or building a temporary key. */
    const Bool tagMatch=slot->visits && slot->key.pc==pc &&
        slot->key.db==db && slot->key.dp==dp &&
        slot->key.flags==flags && slot->key.freeRows==freeRows;
    if (!tagMatch && slot->words && slot->words!=0xffffu) {SJDefer(pc);return 0;}
    const Uint32 config=g_SNCPU_SA1CIWP|(g_SNCPU_SA1BWRAMMap<<8)|(g_SNCPU_SA1BWRAMWriteEnabled<<16);
    const Bool fullMatch=tagMatch && slot->key.config==config &&
        slot->key.mapping==bank->pMem && slot->key.iram==g_SNCPU_SA1IRAM &&
        slot->key.bw==g_SNCPU_SA1BWRAM && slot->key.bwMask==g_SNCPU_SA1BWRAMMask &&
        slot->key.bwProtected==g_SNCPU_SA1BWRAMProtectedBytes;
    if (!fullMatch) {
        if (slot->words && slot->words!=0xffffu) {SJDefer(pc);return 0;}
        const SJKey key={pc,db,dp,flags,config,freeRows,bank->pMem,
                         g_SNCPU_SA1IRAM,g_SNCPU_SA1BWRAM,
                         g_SNCPU_SA1BWRAMMask,g_SNCPU_SA1BWRAMProtectedBytes};
        slot->key=key;slot->visits=1;slot->words=0;slot->loop=0;return 0;
    }
    if (slot->words==0xffffu) {SJDefer(pc);return 0;}
    if (!slot->words) {
        if (++slot->visits<8u) return 0;
        slot->words=SJCompile(cpu,slot,&slot->key);
        if (!slot->words) {slot->words=0xffffu;SJDefer(pc);return 0;}
        ++g_SAJitBlocks;
    }
#if SNCPU_SA1_NATIVE_VERIFY
    return SJVerify(cpu,slot,&slot->key);
#else
    typedef Uint32 (*SJFunc)(SNCpuT *);
    const Uint32 before=cpu->uCpuCycleCount;
    const Uint32 conflict=((SJFunc)(void *)g_SAJitCode[hash])(cpu);
    const Uint32 retired=cpu->uCpuCycleCount-before;
    g_SNCPU_SA1BusConflictTicks+=conflict/SNCPU_CYCLE_FAST;
    if (retired) {++g_SAJitHits;g_SAJitRetired+=retired;}
    return retired;
#endif
}
#endif


