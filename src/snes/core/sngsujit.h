// GSU -> R5900 native block compiler, original implementation.
// Integer-only leaf functions: a0 = SNGSU*, caller-saved GPRs only.
// Guest instruction bytes are never executed directly.
#ifndef SNGSUJIT_H
#define SNGSUJIT_H
#include "types.h"
#include <stddef.h>
#include <string.h>
#if SNGSU_JIT_TEST
#include <stdlib.h>
#endif

namespace GsuJit {
#ifndef SNGSU_JIT_WIDE
#define SNGSU_JIT_WIDE 1
#endif
#ifndef SNGSU_JIT_ROM_REGION
#define SNGSU_JIT_ROM_REGION 0
#endif
#ifndef SNGSU_JIT_DIRECT_TRACE
#define SNGSU_JIT_DIRECT_TRACE 0
#endif
#ifndef SNGSU_JIT_CONDITIONAL_CHAIN
#define SNGSU_JIT_CONDITIONAL_CHAIN 0
#endif
enum { MaxBytes=32, MaxOps=32, MaxWords=384 };
enum { ZS=1, CY=2, OV=4, AllFlags=7 };
// Every repeatable native leaf has a positive cost of at least three
// clocks. Precompute the unsigned reciprocal when compiling the leaf,
// not in the EE dispatcher. The high product rounds down by at most
// one; a single remainder correction recovers exact division.
inline Uint32 RepeatReciprocal(Uint32 cost) {
    // Only powers of two divide 2^32 exactly. This avoids a 64-bit
    // divide even in the cold compiler.
    return ~Uint32(0)/cost+((cost&(cost-1))==0);
}
inline Uint32 RepeatQuotient(Uint32 budget, Uint32 cost, Uint32 reciprocal) {
    const Uint32 q=(Uint32)((Uint64(budget)*reciprocal)>>32);
    return q+(budget-q*cost>=cost);
}

struct Prefix { Uint8 s,d,a1,a2,b; };
struct Op {
    Uint8 op, s,d,a1,a2,b, flags, reads, live;
    Uint16 pc, imm;
    Uint8 drain, romComplete, romStart;
};
struct Plan {
    Op ops[MaxOps];
    Prefix end;
    Uint16 pc;
    Uint8 count, bytes, next, flow;
    bool usesRam, writesRam, usesRom, usesPlot, writesR14;
    Uint8 pendingEnd, romPendingEnd;
    bool romManaged, romStarted;
    Uint16 target;
    Uint16 cost, last;
};
inline bool Eligible(Uint8 op) {
    return op==1 || (op>=3 && op<=0x0f) || (op>=0x30 && op<=0x3c) || (op>=0x10 && op<=0x2f) ||
        (op>=0x3d && op<=0x3f) || (op>=0x40 && op<=0x4c) || (op>=0x4d && op<=0x4f) ||
        (op>=0x50 && op<=0x8f) || (op>=0x90 && op<=0x97) ||
        (op>=0x98 && op<=0x9f) || (op>=0xa0 && op<=0xad) ||
        (op>=0xb0 && op<=0xdd) || op==0xdf || op==0xef || (op>=0xe0 && op<=0xed) ||
        (op>=0xf0 && op<=0xfd) || (SNGSU_JIT_WIDE && (op==0xae || op==0xde || op==0xee || op==0xfe));
}
inline bool Decode(Plan &p, Uint8 op, const Uint8 *bytes, unsigned available,
                   Uint16 pc, Prefix pre, unsigned initial, unsigned fetch,
                   unsigned budget, unsigned clock, bool fastMult, bool ramReady, bool romReady, bool storeReady, unsigned maxOps, unsigned initialPending=0, bool immutableCode=false,
                   bool manageRom=false, unsigned initialRomPending=0)
{
    p.count=p.bytes=p.cost=p.last=p.flow=0; p.target=0; p.usesRam=p.writesRam=p.usesRom=p.usesPlot=p.writesR14=false;
    unsigned pos=0, span=0, pending=initialPending;
    if(initialPending){p.usesRam=p.writesRam=true;}
    p.pendingEnd=0; p.romManaged=manageRom; p.romStarted=false;
    unsigned romPending=initialRomPending; p.romPendingEnd=0;
    while (pos<available && p.count<MaxOps && p.count<maxOps && p.cost<budget) {
        if (!Eligible(op)) break;
        const unsigned n=op&15, hi=op>>4;
        Op o={op,pre.s,pre.d,pre.a1,pre.a2,pre.b,0,0,0,(Uint16)(pc+pos),0,0};
        Prefix after=pre;
        unsigned operands=0, extra=0;
        bool prefix=false, writeDest=false, flow=false, ram=false, writing=false, writeR14=false;
        if (op>=5 && op<=0x0f) {
            operands=1; flow=true; prefix=true; // branch preserves prefixes
            if (pos+operands>=available) break;
            o.imm=(Uint16)(pc+pos+1+(Int8)bytes[pos]);
        } else if (op==0x3c) {
            o.flags=ZS; flow=true;
        } else if (op>=0x98 && op<=0x9d) {
            if(pre.a1)break; // LJMP changes PBR/CBR/cache
            flow=true;
        } else if (hi==1) {
            if (pre.b) { if(n>=15 || (n==14 && !SNGSU_JIT_WIDE)) break; writeR14=n==14; }
            else { after.d=n; prefix=true; }
        } else if (hi==2) { after.s=after.d=n; after.b=1; prefix=true; }
        else if (hi==0xb) {
            if (pre.b) { writeDest=true; o.flags=ZS|OV; }
            else { after.s=n; prefix=true; }
        } else if (op>=0x3d && op<=0x3f) {
            after.b=0; after.a1|=op&1; after.a2|=(op>>1)&1; prefix=true;
        } else if (hi==0xa || hi==0xf) {
            if (n>=15 || (n==14 && !SNGSU_JIT_WIDE) || (pre.a1 && !ramReady) || (!pre.a1 && pre.a2 && !storeReady)) break;
            operands=hi==0xa?1:2;
            if (pos+operands>=available) break;
            ram=pre.a1 || pre.a2; writing=!pre.a1 && pre.a2;
            writeR14=n==14 && !writing;
            if(pre.a1)extra=2*(4+clock);
            else if(writing)extra=4+clock;
            o.imm=operands==1 ? (ram ? (Uint16)(bytes[pos]*2) : (Uint16)(Int16)(Int8)bytes[pos]) :
                (Uint16)(bytes[pos] | (bytes[pos+1]<<8));
        } else if ((op>=0x30 && op<=0x3b) || op==0x90) {
            if(!storeReady)break;
            ram=writing=true;
            if(op==0x90 || !pre.a1)extra=4+clock;
        } else if (op>=0x40 && op<=0x4b) {
            if(!ramReady)break;
            ram=true;writeDest=true;extra=(pre.a1?1:2)*(4+clock);
        } else if(op==0x4c) {
            // Only entry PLOT can be guarded using live guest coordinates.
            // Flush and RPIX use the reference path.
            if(p.count || pre.a1 || fetch!=clock)break;
        } else if (op==0xef) {
            if(!romReady)break;
            writeDest=true;
        } else if (op==0xdf) {
            if(pre.a2 || !romReady)break; // RAMB/ROMB use the interpreter
        } else if (op==0x4e) { /* COLOR / CMODE */ }
        else if (hi==0xd || hi==0xe) {
            o.flags=ZS; writeR14=n==14;
        } else if (hi==5 || hi==6) {
            o.flags=AllFlags;
            if (pre.a1 && (hi==5 || !pre.a2)) o.reads=CY;
            writeDest=!(hi==6 && pre.a1 && pre.a2);
        } else if (op==0x70) { o.flags=AllFlags; writeDest=true; }
        else if (hi==7 || hi==0xc || (op>=0x40 && op<=0x4b) || (op>=0x4d && op<=0x4f) ||
                 op==0x95 || op==0x9e) { o.flags=ZS; writeDest=true; }
        else if (op==3 || op==4 || op==0x96 || op==0x97) {
            o.flags=ZS|CY; o.reads=(op==4 || op==0x97)?CY:0; writeDest=true;
        } else if (hi==8 || op==0x9f) {
            o.flags=ZS; writeDest=true;
            if (op==0x9f) { o.flags|=CY; extra=(fastMult?3:7)*clock; }
            else if (!fastMult) extra=clock;
        } else if (op>=0x91 && op<=0x94) { /* LINK */ }
        else if (op!=1) break;
        if (writeDest && (pre.d>=15 || (pre.d==14 && !SNGSU_JIT_WIDE))) break;
        writeR14|=writeDest && pre.d==14;
        // The region has a single immutable ROM data mapping and no RAM
        // or pixel events. Bank-changing instructions are never admitted.
        if(manageRom && (ram || op==0x4c))break;
        const unsigned fetchCost=(p.count?fetch:initial)+operands*fetch;
        // A write starts its latency at opcode completion. Cached fetches
        // and ALU clocks can retire it; a later bus access waits only for
        // the residual latency, as the interpreter does.
        const unsigned elapsed=ram?fetchCost:fetchCost+extra;
        const unsigned wait=ram && pending>elapsed?pending-elapsed:0;
        const bool readRom=op==0xef || op==0xdf;
        const unsigned romWait=manageRom && readRom && romPending>fetchCost ? romPending-fetchCost:0;
        unsigned cost=fetchCost+extra+wait+romWait;
        // No overshoot from JIT; leave the last partial opcode to Step.
        if (p.cost+cost>budget) break;
        pre=prefix ? after : Prefix{0,0,0,0,0};
        if(pending) {
            pending=pending>elapsed+wait?pending-elapsed-wait:0;
            o.drain=(Uint8)(pending+1);
        }
        if(writing)pending=clock+4;
        if(manageRom) {
            // Fetch, ALU latency and GETB/GETC waits all occur before an
            // instruction can publish a new R14 request. No other opcode
            // inside this region observes the ROM latch.
            if(romPending && romPending<=cost){o.romComplete=1;romPending=0;}
            else if(romPending)romPending-=cost;
            if(writeR14){o.romStart=1;p.romStarted=true;romPending=clock+4;}
        }
        p.ops[p.count++]=o; p.usesRam|=ram;p.writesRam|=writing;p.usesPlot|=op==0x4c;p.usesRom|=(op==0xef || op==0xdf);
        p.cost+=cost; p.last=cost;
        pos+=operands+1; op=bytes[pos-1];
        if(pos>span)span=pos;
        p.flow=0;
        // R14 writes start a timed ROM transfer at instruction retirement.
        // End the native leaf here; the dispatcher publishes that event
        // after advancing the exact preceding fetch/RAM clocks.
        if(writeR14 && !manageRom) { p.writesR14=true; break; }
        if(flow) {
            p.flow=o.op;p.target=o.imm;
            // An unconditional forward branch has a statically known
            // target and a prefetched delay slot. Follow it inside the
            // validated cached byte window. The slot fetch itself uses
            // the target PC, not the sequential byte after the branch.
            const unsigned target=(Uint16)(o.imm-pc);
            if(o.op==5 && fetch==clock && target>=pos && target<available) {
                pos=target;
                continue;
            }
            break;
        }
        // Uncached instruction fetch may itself contend with the buffered
        // write, or alias its address. Never extend such a block.
        if(writing && fetch!=clock && !immutableCode)break;
    }
    p.pendingEnd=pending; p.romPendingEnd=romPending;
    p.bytes=span; p.next=op; p.pc=(Uint16)(pc+pos); p.end=pre;
    // Backward flag liveness. No branch in a block observes Z/S or OV.
    unsigned live=AllFlags;
    for (int i=p.count-1;i>=0;--i) {
        Op &o=p.ops[i]; o.live=o.flags&live;
        live=(live&~o.flags)|o.reads;
    }
    return p.count>=3;
}

// Encodings are standard MIPS integer opcodes, supported on R5900.
// A separate checked interpreter for these emitted words is used by host tests.
struct Layout { unsigned regs,zs,cy,ov,ramMask,ramBank,lastRam,romByte,color,por,ramDelay,ramValid,ramAddr,ramData,scmr,pixColor,pixFlags;
    unsigned romDelay,romValid,romRead,romPendingAddr,romPendingBank,romBank; };
struct Asm {
    Uint32 code[MaxWords]; unsigned size=0; bool ok=true;
    void put(Uint32 w) { if(size<MaxWords) code[size++]=w; else ok=false; }
    void i(unsigned op,unsigned t,unsigned s,int imm) {
        put((op<<26)|(s<<21)|(t<<16)|(Uint16)imm);
    }
    void r(unsigned f,unsigned d,unsigned s,unsigned t,unsigned sh=0) {
        put((s<<21)|(t<<16)|(d<<11)|(sh<<6)|f);
    }
    void mov(unsigned d,unsigned s) { if(d!=s) r(0x25,d,s,0); }
    void li(unsigned d,unsigned v) { i(0xd,d,0,v); }
    void andi(unsigned d,unsigned s,unsigned v) { i(0xc,d,s,v); }
    void shift(unsigned f,unsigned d,unsigned s,unsigned n) { r(f,d,0,s,n); }
    void sign16(unsigned d,unsigned s) { shift(0,d,s,16); shift(3,d,d,16); }
    void sign8(unsigned d,unsigned s) { shift(0,d,s,24); shift(3,d,d,24); }
    void store(unsigned op,unsigned s,unsigned off) {
        if(off>32767) ok=false;
        i(op,s,4,off);
    }
    void load(unsigned op,unsigned d,unsigned off) {
        if(off>32767) ok=false;
        i(op,d,4,off);
    }
};
struct Compiler : Asm {
    // 8..15 are caller-saved in EE n32 and o32. a0 stays untouched.
    enum { A=2,B=3,T=5,U=6,F=7,C=24,V=25, Aux=1, Bank=14 };
    Layout l;
    int guest[8];
    unsigned age[8], seq=0, slots=8, latency=6;
    Uint16 touched=0;
    bool dirty[8], carryLoaded=false, carryDirty=false, ramRegs=false, zsDirty=false;
    bool romStarted=false, romCompleted=false;
    explicit Compiler(Layout v):l(v) {
        for(unsigned i=0;i<8;++i){guest[i]=-1;age[i]=0;dirty[i]=false;}
    }
    unsigned slot(unsigned n,bool loadOld) {
        touched|=(Uint16)(1u<<n);
        unsigned k=0;
        for(unsigned i=0;i<slots;++i) {
            if(guest[i]==(int)n){age[i]=++seq;return i+8;}
            if(guest[i]<0 || age[i]<age[k])k=i;
        }
        if(dirty[k])store(0x29,k+8,l.regs+guest[k]*2);
        guest[k]=n;age[k]=++seq;dirty[k]=false;
        if(loadOld)load(0x25,k+8,l.regs+n*2);
        return k+8;
    }
    void get(unsigned d,unsigned n,unsigned pc) {
        if(n==15)li(d,pc);else mov(d,slot(n,true));
    }
    void set(unsigned n,unsigned s) {
        unsigned h=slot(n,false); mov(h,s); dirty[h-8]=true;
    }
    void carry() { if(!carryLoaded){load(0x24,C,l.cy);carryLoaded=true;} }
    void setCarry(unsigned s) { mov(C,s);carryLoaded=carryDirty=true; }
    void saveZS(unsigned r) {
        if(SNGSU_JIT_WIDE && !ramRegs) {mov(Aux,r);zsDirty=true;}
        else store(0x2b,r,l.zs);
    }
    void readZS(unsigned r) {
        if(zsDirty)mov(r,Aux);else load(0x23,r,l.zs);
    }
    void zeroSign(unsigned t,bool byte=false) {
        const unsigned r=SNGSU_JIT_WIDE && !ramRegs?Aux:F;
        if(byte)sign8(r,t);else sign16(r,t);
        saveZS(r);
    }
    void getCommitted(unsigned d,unsigned n) {
        // Read the live host register even after the architectural
        // spill; no reload is needed to evaluate a terminal branch.
        if(SNGSU_JIT_WIDE)
            for(unsigned i=0;i<slots;++i)if(guest[i]==(int)n){mov(d,i+8);return;}
        load(0x25,d,l.regs+n*2);
    }
    void loadRam(bool byte,unsigned dest) {
        // A is the unmodified guest address. RAM base lives in r15.
        store(0x29,A,l.lastRam);
        if(byte)mov(T,A);else andi(T,A,0xfffe);
        if(ramRegs) {r(0x25,T,T,Bank);r(0x24,T,T,Aux);}
        else {
            load(0x24,U,l.ramBank);andi(U,U,1);shift(0,U,U,16);
            r(0x25,T,T,U);load(0x23,U,l.ramMask);r(0x24,T,T,U);
        }
        r(0x21,T,T,15);
        i(byte?0x24:0x25,T,T,0);
        if(!byte) {
            shift(0,U,T,8);shift(2,V,T,8);r(0x25,U,U,V);andi(U,U,0xffff);
            andi(F,A,1);r(0x0b,T,U,F);
        }
        set(dest,T);
    }
    void storeRam(bool byte,bool updateLast) {
        // No incoming events; the plan advances any previous store first.
        // A = address, B = value; STW commits low byte and buffers high.
        if(updateLast)store(0x29,A,l.lastRam);
        if(!byte) {
            shift(0,U,B,8);shift(2,V,B,8);r(0x25,U,U,V);andi(U,U,0xffff);
            andi(F,A,1);r(0x0b,B,U,F);andi(A,A,0xfffe);
        }
        if(ramRegs)r(0x25,A,A,Bank);
        else {load(0x24,U,l.ramBank);andi(U,U,1);shift(0,U,U,16);r(0x25,A,A,U);}
        if(!byte) {
            if(ramRegs)r(0x24,T,A,Aux);
            else {load(0x23,U,l.ramMask);r(0x24,T,A,U);}
            r(0x21,T,T,15);
            i(0x28,B,T,0); // native byte store in cartridge RAM
            i(9,A,A,1);shift(2,B,B,8);
        }
        store(0x2b,A,l.ramAddr);store(0x28,B,l.ramData);
        li(T,latency);store(0x2b,T,l.ramDelay);
        li(T,1);store(0x28,T,l.ramValid);
    }
    void drainRam(unsigned action) {
        if(!action)return;
        if(action==1) {
            load(0x23,A,l.ramAddr);
            if(ramRegs)r(0x24,A,A,Aux);
            else {load(0x23,B,l.ramMask);r(0x24,A,A,B);}
            r(0x21,A,A,15);
            load(0x24,B,l.ramData);i(0x28,B,A,0);
            store(0x2b,0,l.ramDelay);store(0x28,0,l.ramValid);
        } else {
            li(A,action-1);store(0x2b,A,l.ramDelay);
        }
    }
    void colorWrite() {
        // A = source byte. Select POR.2 before POR.3, matching ColorWrite.
        andi(A,A,255);load(0x24,B,l.color);andi(B,B,0xf0);
        load(0x24,V,l.por);andi(U,A,15);r(0x25,U,U,B);
        andi(F,V,8);r(0x0b,A,U,F);
        // Preserve the *original* high nibble for POR.2.
        // Caller has placed it in T before colorWrite.
        shift(2,T,T,4);r(0x25,T,T,B);andi(F,V,4);r(0x0b,A,T,F);
        store(0x28,A,l.color);
    }
    void plotInterior(unsigned pc) {
        // Native non-flushing PLOT. C++ validates the geometry before
        // entry; transparency and dither depend on live POR/SCMR/COLOR.
        get(A,1,pc);(void)slot(2,true);load(0x24,B,l.color);load(0x24,V,l.por);
        load(0x24,F,l.scmr);andi(F,F,3);
        // If color zero is transparent, select nibble or full byte.
        andi(T,B,15);li(U,3);r(0x26,U,U,F);
        andi(F,V,8);r(0x25,U,U,F);r(0x0b,B,T,U);
        // Keep original COLOR separately for drawing.
        andi(F,V,1);r(0x25,F,F,B);
        const unsigned skip=size;i(4,0,F,0);put(0);
        load(0x24,B,l.color);load(0x24,F,l.scmr);andi(F,F,3);
        // Dither only for mode != 3 and POR bit1.
        i(0xe,F,F,3);r(0x2b,F,0,F);andi(U,V,2);
        r(0x0a,U,0,F);
        get(T,2,pc);r(0x26,T,T,A);andi(T,T,1);
        shift(2,V,B,4);r(0x0a,V,B,T);andi(V,V,15);
        r(0x0b,B,V,U);
        andi(T,A,7);r(0x21,T,T,4);i(0x28,B,T,l.pixColor);
        andi(T,A,7);li(B,1);r(4,B,T,B); // sllv B,B,T
        load(0x24,F,l.pixFlags);r(0x25,F,F,B);store(0x28,F,l.pixFlags);
        code[skip]=(code[skip]&0xffff0000u)|(Uint16)(size-skip-1);
        i(9,A,A,1);andi(A,A,0xffff);set(1,A);
    }
    void emitBody(const Op &o) {
        drainRam(o.drain);
        unsigned op=o.op,n=op&15,hi=op>>4,live=o.live;
        if(op==1 || hi==2 || (op>=0x3d && op<=0x3f) ||
            (op>=5 && op<=0x0f) || (op>=0x98 && op<=0x9d))return;
        if(op==0x4c){plotInterior(o.pc);return;}
        if(op==0x3c) {
            unsigned h=slot(12,true);i(9,h,h,-1);andi(h,h,0xffff);dirty[h-8]=true;
            if(live&ZS)zeroSign(h);
            return;
        }
        if(hi==1) { if(o.b){get(A,o.s,o.pc);set(n,A);} return; }
        if(hi==0xb) {
            if(o.b) {
                get(A,n,o.pc);set(o.d,A);
                if(live&OV){shift(2,F,A,7);andi(F,F,1);store(0x28,F,l.ov);}
                if(live&ZS)zeroSign(A);
            }return;
        }
        if(hi==0xa || hi==0xf) {
            li(A,o.imm);
            if(o.a1)loadRam(false,n);
            else if(o.a2){get(B,n,o.pc);storeRam(false,true);}
            else set(n,A);
            return;
        }
        if((op>=0x30 && op<=0x3b) || op==0x90) {
            if(op==0x90)load(0x25,A,l.lastRam);else get(A,n,o.pc);
            get(B,o.s,o.pc);storeRam(op!=0x90 && o.a1,op!=0x90);return;
        }
        if(op>=0x40 && op<=0x4b) {
            get(A,n,o.pc);loadRam(o.a1,o.d);return;
        }
        if(op==0xef) {
            load(0x24,T,l.romByte);
            if(o.a1 && o.a2){sign8(T,T);andi(T,T,0xffff);}
            else if(o.a1){get(A,o.s,o.pc);andi(A,A,255);shift(0,T,T,8);r(0x25,T,T,A);}
            else if(o.a2){get(A,o.s,o.pc);andi(A,A,0xff00);r(0x25,T,T,A);}
            set(o.d,T);return;
        }
        if(op==0xdf || op==0x4e) {
            if(op==0xdf)load(0x24,A,l.romByte);else get(A,o.s,o.pc);
            if(op==0x4e && o.a1){andi(A,A,31);store(0x28,A,l.por);}
            else {andi(T,A,255);colorWrite();}
            return;
        }
        if(op>=0x91 && op<=0x94) {li(A,(Uint16)(o.pc+n));set(11,A);return;}
        if(hi==0xd || hi==0xe) {
            unsigned h=slot(n,true); i(9,h,h,hi==0xd?1:-1);andi(h,h,0xffff);dirty[h-8]=true;
            if(live&ZS)zeroSign(h);
            return;
        }
        if(op==0x70) {
            get(A,7,o.pc);get(B,8,o.pc);andi(A,A,0xff00);shift(2,B,B,8);r(0x25,T,A,B);
            if(live&OV){andi(F,T,0xc0c0);r(0x2b,F,0,F);store(0x28,F,l.ov);}
            if(live&CY){andi(F,T,0xe0e0);r(0x2b,F,0,F);setCarry(F);}
            if(live&ZS){
                andi(F,T,0xf0f0);i(0xb,F,F,1);
                andi(U,T,0x8080);r(0x2b,U,0,U);shift(0,U,U,31);
                r(0x25,F,F,U);saveZS(F);
            }
            set(o.d,T);return;
        }
        get(A,o.s,o.pc);
        if(hi==5 || hi==6) {
            if(o.a2 && (hi==5 || !o.a1))li(B,n);else get(B,n,o.pc);
            if(live&OV){r(0x26,V,A,B);if(hi==5)r(0x27,V,V,0);}
            if(hi==6){r(0x27,B,B,0);andi(B,B,0xffff);}
            r(0x21,T,A,B);
            if(o.reads&CY){carry();r(0x21,T,T,C);}
            else if(hi==6)i(9,T,T,1);
            if(live&OV){r(0x26,F,A,T);r(0x24,F,F,V);shift(2,F,F,15);andi(F,F,1);store(0x28,F,l.ov);}
            if(live&CY){shift(2,F,T,16);setCarry(F);}
            andi(T,T,0xffff);
            if(live&ZS)zeroSign(T);
            if(!(hi==6 && o.a1 && o.a2))set(o.d,T);
            return;
        }
        if(hi==7 || (hi==0xc && n)) {
            if(o.a2)li(B,n);else get(B,n,o.pc);
            if(hi==7){if(o.a1)r(0x27,B,B,0);r(0x24,T,A,B);}
            else r(o.a1?0x26:0x25,T,A,B);
        } else if(hi==8 || op==0x9f) {
            if(op==0x9f){get(B,6,o.pc);sign16(A,A);sign16(B,B);}
            else {
                if(o.a2)li(B,n);else get(B,n,o.pc);
                if(o.a1){andi(A,A,255);andi(B,B,255);}else{sign8(A,A);sign8(B,B);}
            }
            r(0x18,0,A,B);r(0x12,T,0,0); // MULT / MFLO
            if(op==0x9f) {
                if(live&CY){shift(2,F,T,15);andi(F,F,1);setCarry(F);}
                if(o.a1){andi(U,T,0xffff);set(4,U);}
                shift(2,T,T,16);
            }else andi(T,T,0xffff);
        } else switch(op) {
            case 3: shift(2,T,A,1);if(live&CY){andi(F,A,1);setCarry(F);}break;
            case 4:
                carry();shift(0,T,A,1);r(0x25,T,T,C);andi(T,T,0xffff);
                if(live&CY){shift(2,F,A,15);setCarry(F);}break;
            case 0x96:
                sign16(T,A);shift(3,T,T,1);andi(T,T,0xffff);
                if(o.a1){i(0xe,F,A,0xffff);r(0x2b,F,0,F);r(0x0a,T,0,F);} // MOVZ T,zero,F
                if(live&CY){andi(F,A,1);setCarry(F);}break;
            case 0x97:
                carry();shift(0,T,C,15);shift(2,U,A,1);r(0x25,T,T,U);
                if(live&CY){andi(F,A,1);setCarry(F);}break;
            case 0x4d:shift(0,T,A,8);shift(2,U,A,8);r(0x25,T,T,U);andi(T,T,0xffff);break;
            case 0x4f:r(0x27,T,A,0);andi(T,T,0xffff);break;
            case 0x95:sign8(T,A);andi(T,T,0xffff);break;
            case 0x9e:andi(T,A,255);break;
            case 0xc0:shift(2,T,A,8);break;
            default:ok=false;return;
        }
        if(live&ZS)zeroSign(T,op==0x9e || op==0xc0);
        set(o.d,T);
    }
    void emit(const Op &o) {
        if(o.romComplete) {
            // r15=ROM base, r14=mask. Read the *pending* address,
            // which can differ from the current R14 register.
            if(romStarted)get(A,14,o.pc);
            else load(0x25,A,l.romPendingAddr);
            r(0x24,A,A,14);r(0x21,A,A,15);
            i(0x24,T,A,0);store(0x28,T,l.romByte);
            romCompleted=true;
        }
        emitBody(o);
        // A newer R14 write replaces the pending address. No instruction
        // in this region can otherwise mutate R14 or the data ROM bank.
        // Retain the live guest register until completion or final exit.
        romStarted|=o.romStart!=0;
    }
    void commit() {
        for(unsigned i=0;i<8;++i)if(dirty[i])store(0x29,i+8,l.regs+guest[i]*2);
        if(carryDirty)store(0x28,C,l.cy);
        if(zsDirty)store(0x2b,Aux,l.zs);
    }
    void exitPC(const Plan &p) {
        // Select the architectural next prefetch PC; the latched successor
        // remains the delay slot. Dirty mapped registers are still live.
        li(T,p.pc);
        if(p.flow>=5 && p.flow<=0x0f) {
            li(U,p.target);
            switch(p.flow) {
                case 5:mov(T,U);break;
                case 6: case 7:
                    readZS(F);r(0x2a,F,F,0);load(0x24,V,l.ov);
                    r(0x26,F,F,V);r(p.flow==6?0x0a:0x0b,T,U,F);break;
                case 8: case 9:
                    readZS(F);andi(F,F,0xffff);
                    r(p.flow==9?0x0a:0x0b,T,U,F);break;
                case 0xa: case 0xb:
                    readZS(F);r(0x2a,F,F,0);
                    r(p.flow==0xa?0x0a:0x0b,T,U,F);break;
                case 0xc:case 0xd:
                    if(carryLoaded)mov(F,C);else load(0x24,F,l.cy);r(p.flow==0xc?0x0a:0x0b,T,U,F);break;
                case 0xe:case 0xf:
                    load(0x24,F,l.ov);r(p.flow==0xe?0x0a:0x0b,T,U,F);break;
            }
        } else if(p.flow==0x3c) {
            getCommitted(F,12);getCommitted(U,13);r(0x0b,T,U,F);
        } else if(p.flow>=0x98 && p.flow<=0x9d)
            getCommitted(T,p.flow&15);
    }
    bool finish(const Plan &p,unsigned memLatency,bool repeat=false,
                const Plan *sideExit=nullptr,unsigned predictedPc=0) {
        latency=memLatency;
        if(p.romManaged) {
            if(p.usesRam || repeat || sideExit)return false;
            slots=6;mov(15,5);mov(14,6); // a1=ROM base, a2=ROM mask
        }
        if(p.usesRam){
            slots=7;mov(15,5); // a1 = Game Pak RAM
            unsigned memoryOps=0;
            for(unsigned i=0;i<p.count;++i) {
                const unsigned op=p.ops[i].op,hi=op>>4;
                if((op>=0x30 && op<=0x3b) || (op>=0x40 && op<=0x4b) || op==0x90 ||
                   ((hi==0xa || hi==0xf) && (p.ops[i].a1 || p.ops[i].a2)))++memoryOps;
                if(p.ops[i].drain==1)++memoryOps;
            }
            // RAMBR cannot change in an admitted block. For two or more
            // accesses/drains, retain its bank and mask in caller-saved
            // registers, removing repeated EE loads and shifts.
            if(SNGSU_JIT_WIDE && memoryOps>=2) {
                ramRegs=true;slots=6;
                load(0x23,Aux,l.ramMask);
                load(0x24,Bank,l.ramBank);andi(Bank,Bank,1);shift(0,Bank,Bank,16);
            }
        }
        // A repeated leaf reserves r15 as the iteration counter. If the
        // entire live register set fits in the remaining host slots, pin
        // it across the native back edge instead of reloading/spilling.
        bool retained=false;
        const unsigned counter=p.usesRam?(ramRegs?13:14):15;
        if(repeat) {
            slots=p.usesRam?(ramRegs?5:6):7;mov(counter,6);
            Compiler scan(l);scan.slots=slots;scan.latency=memLatency;scan.ramRegs=ramRegs;
            for(unsigned i=0;i<p.count && scan.ok;++i)scan.emit(p.ops[i]);
            if(scan.ok && __builtin_popcount((unsigned)scan.touched)<=slots) {
                retained=true;
                unsigned k=0;
                for(unsigned n=0;n<16;++n)if(scan.touched&(1u<<n)) {
                    guest[k]=n;age[k]=++seq;
                    load(0x25,k+8,l.regs+n*2);++k;
                }
                // Flag carry can also survive the back edge in host C.
                if(scan.carryLoaded){load(0x24,C,l.cy);carryLoaded=true;}
            }
        }
        const unsigned loopStart=size;
        for(unsigned i=0;i<p.count && ok;++i) {
            if(sideExit && i==sideExit->count) {
                // Flags at this boundary are live on the side-exit path.
                // If the selected successor matches, keep all allocated
                // registers and flags live; otherwise commit A only.
                exitPC(*sideExit);
                li(U,predictedPc);
                const unsigned guard=size;this->i(4,U,T,0);put(0);
                commit();store(0x29,T,l.regs+15*2);
                li(A,0);r(8,0,31,0);put(0);
                if(!ok)return false;
                code[guard]=(code[guard]&0xffff0000u)|(Uint16)(size-guard-1);
            }
            emit(p.ops[i]);
        }
        if(retained) {
            i(9,counter,counter,-1);
            const int displacement=(int)loopStart-(int)size-1;
            i(5,0,counter,displacement);put(0);
        }
        if(p.romManaged) {
            if(romStarted) {
                get(A,14,p.pc);store(0x29,A,l.romPendingAddr);
                load(0x24,A,l.romBank);store(0x28,A,l.romPendingBank);
            }
            if(romCompleted){li(A,1);store(0x28,A,l.romValid);}
            li(A,p.romPendingEnd);store(0x2b,A,l.romDelay);
            li(A,p.romPendingEnd!=0);store(0x28,A,l.romRead);
        }
        commit();
        exitPC(p);
        store(0x29,T,l.regs+15*2);
        if(repeat && !retained) {
            i(9,counter,counter,-1);
            const int displacement=(int)loopStart-(int)size-1;
            i(5,0,counter,displacement);put(0); // bne r15,zero,body
        }
        if(sideExit)li(A,1);
        r(8,0,31,0);put(0); // jr ra / delay slot
        return ok;
    }
};
// Executes the exact emitted words on non-MIPS hosts, not a second GSU
// interpreter. Only enabled for differential tests; never in a PS2 ELF.
#if SNGSU_JIT_TEST
inline Uint32 ExecuteWords(const Uint32 *code,unsigned count,void *base,unsigned size,Uint8 *ram=nullptr,unsigned ramSize=0,unsigned iterations=1)
{
    Uint32 r[32]={},lo=0; r[5]=0x10000000u; r[6]=iterations;
    Uint8 *mem=(Uint8*)base;
    for(unsigned pc=0;pc<count;++pc) {
        Uint32 w=code[pc],op=w>>26,rs=(w>>21)&31,rt=(w>>16)&31,rd=(w>>11)&31,
            sh=(w>>6)&31,f=w&63,imm=w&65535;
        Int32 si=(Int16)imm;
        if(op==0) {
            switch(f) {
            case 0:r[rd]=r[rt]<<sh;break;
            case 2:r[rd]=r[rt]>>sh;break;
            case 3:r[rd]=(Uint32)((Int32)r[rt]>>sh);break;
            case 4:r[rd]=r[rt]<<(r[rs]&31);break;
            case 8:if(rs!=31 || pc+1>=count || code[pc+1])abort();return r[2];
            case 0x0a:if(!r[rt])r[rd]=r[rs];break;
            case 0x0b:if(r[rt])r[rd]=r[rs];break;
            case 0x12:r[rd]=lo;break;
            case 0x18:lo=(Uint32)((Int64)(Int32)r[rs]*(Int32)r[rt]);break;
            case 0x21:r[rd]=r[rs]+r[rt];break;
            case 0x24:r[rd]=r[rs]&r[rt];break;
            case 0x25:r[rd]=r[rs]|r[rt];break;
            case 0x26:r[rd]=r[rs]^r[rt];break;
            case 0x27:r[rd]=~(r[rs]|r[rt]);break;
            case 0x2a:r[rd]=(Int32)r[rs]<(Int32)r[rt];break;
            case 0x2b:r[rd]=r[rs]<r[rt];break;
            default:abort();
            }
        } else if(op==4 || op==5) {
            if(pc+1>=count || code[pc+1])abort();
            if((r[rs]!=r[rt])==(op==5)) {
                const Int32 target=(Int32)pc+1+si;
                if(target<0 || (unsigned)target>=count)abort();
                pc=(unsigned)target-1;
            } else ++pc;
        } else if(op==9)r[rt]=r[rs]+(Uint32)si;
        else if(op==0xb)r[rt]=r[rs]<(Uint32)si;
        else if(op==0xc)r[rt]=r[rs]&imm;
        else if(op==0xd)r[rt]=r[rs]|imm;
        else if(op==0xe)r[rt]=r[rs]^imm;
        else {
            unsigned n=(op==0x23 || op==0x2b)?4:(op==0x25 || op==0x29?2:1);
            if(op==0x23 || op==0x24 || op==0x25) {
                const Uint8 *src;
                if(rs==4) {
                    if(si<0 || (unsigned)si+n>size || (si&(n-1)))abort();
                    src=mem+si;
                } else {
                    Uint32 addr=r[rs]+si-0x10000000u;
                    if(!ram || addr>ramSize || n>ramSize-addr || (addr&(n-1)))abort();
                    src=ram+addr;
                }
                Uint32 v=0;for(unsigned i=0;i<n;++i)v|=(Uint32)src[i]<<(8*i);
                r[rt]=v;
            } else if(op==0x28 || op==0x29 || op==0x2b) {
                Uint8 *dst;
                const Uint32 objectAddress=r[rs]+si;
                if(rs==4 || objectAddress<size) {
                    if(objectAddress>size || n>size-objectAddress || (objectAddress&(n-1)))abort();
                    dst=mem+objectAddress;
                } else {
                    Uint32 addr=r[rs]+si-0x10000000u;
                    if(!ram || addr>=ramSize || n!=1)abort();
                    dst=ram+addr;
                }
                for(unsigned i=0;i<n;++i)dst[i]=(Uint8)(r[rt]>>(8*i));
            } else abort();
        }
        r[0]=0;
    }
    abort();
}
#endif

} // namespace GsuJit
#endif
