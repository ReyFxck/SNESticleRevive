/* SPDX-License-Identifier: GPL-3.0-or-later
 * SETA ST018: ARMv3 interpreter and cartridge mailbox. Derived independently
 * from the ARM instruction specification, Fullsnes, and firmware traces.
 * Firmware is external; no game or firmware data is embedded.
 */
#ifndef SNST018_H
#define SNST018_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

class SNST018 {
public:
    static constexpr unsigned FirmwareBytes=160*1024, RamBytes=16*1024;
    struct State {
        uint32_t magic, firmware, r[16], cpsr, timer, timerLatch;
        uint32_t faultPC, faultOp, faultAddress;
        uint8_t ram[RamBytes], vectors[64];
        uint8_t input, output, inputReady, outputReady, reset, fault;
    };
    SNST018():rom(nullptr),s{} {}
    ~SNST018(){Unload();}
    SNST018(const SNST018&)=delete;
    SNST018& operator=(const SNST018&)=delete;
    bool Ready() const{return rom!=nullptr;}
    bool Fault() const{return s.fault!=0;}
    void Unload(){free(rom);rom=nullptr;memset(&s,0,sizeof(s));}
    bool Load(const uint8_t *data,size_t n){
        Unload(); if(!data||n!=FirmwareBytes)return false;
        rom=(uint8_t*)malloc(n);if(!rom)return false;
        memcpy(rom,data,n);
        uint32_t h=2166136261u;
        for(size_t i=0;i<n;++i) h=(h^rom[i])*16777619u;
        s.firmware=h;Reset();return true;
    }
    void Reset(){
        const uint32_t id=s.firmware;
        memset(&s,0,sizeof(s));s.magic=0x38315453;s.firmware=id;s.cpsr=0xd3;
    }
    const State& GetState()const{return s;}
    bool Restore(const State& v){
        if(!Ready()||v.magic!=0x38315453||v.firmware!=s.firmware||
           (v.r[15]&3)||v.inputReady>1||v.outputReady>1||v.reset>1||v.fault>1||
           v.timer>0xffffff||v.timerLatch>0xffffff)return false;
        s=v;return true;
    }
    uint8_t ReadPort(unsigned address){
        Run(32);
        switch(address&0xffff){
        case 0x3800:{uint8_t v=s.output;s.outputReady=0;return v;}
        case 0x3802:return 0;
        case 0x3804:return s.reset||s.fault?0: uint8_t(0x80|(s.outputReady?1:0)|(!s.inputReady?4:0)|(s.inputReady?0x10:0));
        default:return 0;
        }
    }
    void WritePort(unsigned address,uint8_t data){
        switch(address&0xffff){
        case 0x3802: if(!s.reset&&!s.inputReady){s.input=data;s.inputReady=1;Run(32);}break;
        case 0x3804:{
            const bool held=(data&1)!=0;
            if(held&&!s.reset)Reset();
            s.reset=held;
            if(!held)Run(32);
            break;
        }
        }
    }
    void Run(unsigned budget){
        if(!Ready()||s.reset||s.fault)return;
        while(budget--){
            if(s.timer)--s.timer;
            const uint32_t pc=s.r[15];
            // Verified idle entry in the reference microcode. No guest
            // state changes until a host command arrives; don't burn EE
            // cycles on the ARM polling loop while the menu waits.
            if(s.firmware==0x721d6adfu && !s.timer) {
                if(pc==0x1a0 && s.r[12]==0xe0 && !s.inputReady) return;
                // Mailbox polling subroutine; flags will be read again
                // after a host transfer, so preserve the exact wait entry.
                if(pc==0x2c8 && (s.r[3]==1||s.r[3]==8)) {
                    const unsigned flags=(s.outputReady?1:0)|(s.inputReady?8:0);
                    if((flags&s.r[3])!=s.r[2]) return;
                }
            }
            if(pc>=128*1024 && !(pc>=0xe0000000u&&pc<0xe0000000u+RamBytes)){
                Fail(pc,0,pc);return;
            }
            const uint32_t op=Read32(pc);s.r[15]=pc+4;
            if(Condition(op>>28)) Step(op,pc);
            if(s.fault)return;
        }
    }
private:
    uint8_t *rom; State s;
    static constexpr uint32_t N=1u<<31,Z=1u<<30,C=1u<<29,V=1u<<28;
    static uint32_t Ror(uint32_t x,unsigned n){n&=31;return n?(x>>n)|(x<<(32-n)):x;}
    static int64_t Signed(uint32_t x){return int64_t(x)-(x&N?0x100000000LL:0);}
    void Fail(uint32_t pc,uint32_t op,uint32_t addr=0){s.fault=1;s.faultPC=pc;s.faultOp=op;s.faultAddress=addr;}
    uint8_t Read8(uint32_t a){
        if(a<128*1024)return rom[a];
        if(a>=0xa0000000u&&a<0xa0008000u)return rom[128*1024+(a&0x7fff)];
        if(a>=0xe0000000u&&a<0xe0000000u+RamBytes)return s.ram[a& (RamBytes-1)];
        if(a>=0x60000000u&&a<0x60000040u)return s.vectors[a&63];
        switch(a){
        case 0x40000010: s.inputReady=0;return s.input;
        case 0x40000020:return uint8_t((s.outputReady?1:0)|(s.inputReady?8:0)|(s.timer?0x80:0));
        default:return 0;
        }
    }
    void Write8(uint32_t a,uint8_t v){
        if(a>=0xe0000000u&&a<0xe0000000u+RamBytes){s.ram[a&(RamBytes-1)]=v;return;}
        if(a>=0x60000000u&&a<0x60000040u){s.vectors[a&63]=v;return;}
        switch(a){
        case 0x40000000:s.output=v;s.outputReady=1;break;
        case 0x40000020:s.timerLatch=(s.timerLatch&0xffff00)|v;break;
        case 0x40000024:s.timerLatch=(s.timerLatch&0xff00ff)|(uint32_t(v)<<8);break;
        case 0x40000028:s.timerLatch=(s.timerLatch&0x00ffff)|(uint32_t(v)<<16);break;
        case 0x4000002c:s.timer=s.timerLatch;break;
        default:break;
        }
    }
    uint32_t Read32(uint32_t a){
        const uint32_t b=a&~3u;
        const uint32_t v=uint32_t(Read8(b))|(uint32_t(Read8(b+1))<<8)|
                         (uint32_t(Read8(b+2))<<16)|(uint32_t(Read8(b+3))<<24);
        return Ror(v,(a&3)*8);
    }
    void Write32(uint32_t a,uint32_t v){
        a&=~3u;for(unsigned i=0;i<4;++i)Write8(a+i,uint8_t(v>>(8*i)));
    }
    bool Condition(unsigned c)const{
        const bool n=s.cpsr&N,z=s.cpsr&Z,k=s.cpsr&C,v=s.cpsr&V;
        switch(c){
        case 0:return z;case 1:return !z;case 2:return k;case 3:return !k;
        case 4:return n;case 5:return !n;case 6:return v;case 7:return !v;
        case 8:return k&&!z;case 9:return !k||z;case 10:return n==v;case 11:return n!=v;
        case 12:return !z&&n==v;case 13:return z||n!=v;case 14:return true;default:return false;
        }
    }
    uint32_t Reg(unsigned i,uint32_t pc)const{return i==15?pc+8:s.r[i];}
    void Put(unsigned i,uint32_t value){s.r[i]=i==15?value&~3u:value;}
    void SetFlags(uint32_t r,bool carry,bool ov){
        s.cpsr=(s.cpsr&0x0fffffff)|(r&N)|(r==0?Z:0)|(carry?C:0)|(ov?V:0);
    }
    // ARM barrel shifter including immediate zero encodings and RRX.
    uint32_t Shift(uint32_t x,unsigned t,unsigned n,bool reg,bool &carry)const{
        if(reg&&!n)return x;
        if(!n){
            if(t==0)return x;
            if(t==3){const uint32_t r=(x>>1)|(carry?N:0);carry=x&1;return r;}
            n=32;
        }
        switch(t){
        case 0: carry=n<=32?((x>>(32-n))&1):false;return n<32?x<<n:0;
        case 1: carry=n<=32?((x>>(n-1))&1):false;return n<32?x>>n:0;
        case 2:
            if(n>=32){carry=x&N;return carry?0xffffffffu:0;}
            carry=(x>>(n-1))&1;return (x>>n)|((x&N)?(~0u<<(32-n)):0);
        default:{const uint32_t r=Ror(x,n);carry=r&N;return r;}
        }
    }
    uint32_t Operand(uint32_t op,uint32_t pc,bool &carry)const{
        if(op&(1u<<25)){const unsigned n=((op>>8)&15)*2;
            const uint32_t r=Ror(op&255,n);if(n)carry=r&N;return r;}
        const bool reg=op&16;const unsigned rm=op&15;
        const uint32_t x=rm==15?pc+(reg?12:8):s.r[rm];
        const unsigned n=reg?(Reg((op>>8)&15,pc)&255):((op>>7)&31);
        return Shift(x,(op>>5)&3,n,reg,carry);
    }
    void Step(uint32_t op,uint32_t pc){
        const unsigned rd=(op>>12)&15,rn=(op>>16)&15,rm=op&15;
        const unsigned group=(op>>25)&7;
        if(group==5){ // B/BL
            uint32_t off=(op&0xffffff)<<2;if(off&0x02000000)off|=0xfc000000;
            if(op&(1u<<24))s.r[14]=pc+4;
            s.r[15]=pc+8+off;return;
        }
        if(group==4){ // LDM/STM
            const unsigned list=op&0xffff;
            if(!list||(op&(1u<<22))){Fail(pc,op);return;}
            const bool up=op&(1u<<23),pre=op&(1u<<24),load=op&(1u<<20);
            unsigned count=0;for(unsigned i=0;i<16;++i)count+=(list>>i)&1;
            const uint32_t base=Reg(rn,pc),end=up?base+4*count:base-4*count;
            uint32_t addr=up?base+(pre?4:0):end+(pre?0:4);
            for(unsigned i=0;i<16;++i)if(list&(1u<<i)){
                if(load)Put(i,Read32(addr));else Write32(addr,i==15?pc+12:s.r[i]);
                addr+=4;
            }
            if((op&(1u<<21))&&(!load||!(list&(1u<<rn))))Put(rn,end);
            return;
        }
        if(group==2||group==3){ // word/byte LDR/STR
            if(group==3&&(op&16)){Fail(pc,op);return;}
            bool carry=s.cpsr&C;
            const uint32_t offset=group==2?op&0xfff:Shift(Reg(rm,pc),(op>>5)&3,(op>>7)&31,false,carry);
            const uint32_t base=Reg(rn,pc),next=(op&(1u<<23))?base+offset:base-offset;
            const bool pre=op&(1u<<24),byte=op&(1u<<22),load=op&(1u<<20);
            const uint32_t a=pre?next:base;
            if(load)Put(rd,byte?Read8(a):Read32(a));
            else if(byte)Write8(a,uint8_t(Reg(rd,pc)));else Write32(a,rd==15?pc+12:s.r[rd]);
            if((!pre||(op&(1u<<21)))&&(!load||rn!=rd))Put(rn,next);
            return;
        }
        if((op&0x0fbf0fff)==0x010f0000){ // MRS CPSR
            if(op&(1u<<22)){Fail(pc,op);return;}
            Put(rd,s.cpsr);return;
        }
        if((op&0x0db0f000)==0x0120f000){ // MSR register/immediate
            if(op&(1u<<22)){Fail(pc,op);return;}
            bool carry=false;const uint32_t val=Operand(op,pc,carry);
            uint32_t mask=0;for(unsigned i=0;i<4;++i)if(op&(1u<<(16+i)))mask|=0xffu<<(8*i);
            s.cpsr=(s.cpsr&~mask)|(val&mask);return;
        }
        if((op&0x0fc000f0)==0x00000090){ // MUL/MLA
            const uint32_t result=Reg(rm,pc)*Reg((op>>8)&15,pc)+((op&(1u<<21))?Reg(rd,pc):0);
            Put(rn,result);
            if(op&(1u<<20))SetFlags(result,s.cpsr&C,s.cpsr&V);
            return;
        }
        if((op&0x0fb00ff0)==0x01000090){ // SWP/SWPB
            const uint32_t a=Reg(rn,pc),v=Reg(rm,pc);
            if(op&(1u<<22)){const uint8_t r=Read8(a);Write8(a,uint8_t(v));Put(rd,r);}
            else{const uint32_t r=Read32(a);Write32(a,v);Put(rd,r);}return;
        }
        if(group<=1){ // data processing
            if(group==0&&(op&0x90)==0x90){Fail(pc,op);return;}
            const unsigned code=(op>>21)&15;
            bool carry=s.cpsr&C,ov=s.cpsr&V;
            const bool oldCarry=carry;
            const uint32_t b=Operand(op,pc,carry),a=Reg(rn,pc);
            uint32_t r=0;
            const bool arith=(code>=2&&code<=7)||code==10||code==11;
            if(arith){
                const bool reverse=code==3||code==7;
                const bool sub=code==2||code==3||code==6||code==7||code==10;
                const uint32_t x=reverse?b:a,y=reverse?a:b;
                const unsigned extra=code==5?unsigned(oldCarry):((code==6||code==7)?unsigned(!oldCarry):0);
                const uint64_t sum=uint64_t(y)+extra;
                if(sub){r=uint32_t(uint64_t(x)-sum);carry=uint64_t(x)>=sum;}
                else{const uint64_t total=uint64_t(x)+sum;r=uint32_t(total);carry=total>>32;}
                const int64_t signedResult=Signed(x)+(sub?-Signed(y)-extra:Signed(y)+extra);
                ov=signedResult< -2147483648LL||signedResult>2147483647LL;
            }else switch(code){
                case 0:case 8:r=a&b;break;case 1:case 9:r=a^b;break;
                case 12:r=a|b;break;case 13:r=b;break;case 14:r=a&~b;break;case 15:r=~b;break;
                default:Fail(pc,op);return;
            }
            const bool test=code>=8&&code<=11;
            if(test||(op&(1u<<20))){
                if(!test&&rd==15){Fail(pc,op);return;}
                SetFlags(r,carry,ov);
            }
            if(!test)Put(rd,r);
            return;
        }
        Fail(pc,op);
    }
};
#endif
