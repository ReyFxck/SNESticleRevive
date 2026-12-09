/* SPDX-License-Identifier: GPL-3.0-or-later
 * SETA ST011 / NEC uPD96050 instruction core, independently implemented
 * from the Fullsnes hardware specification. External firmware only.
 */
#ifndef SNST011_H
#define SNST011_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

class SNST011 {
public:
    static constexpr unsigned FirmwareBytes=53248, RamBytes=4096;
    // All fields are fixed-width and pointer-free. RAM is separately saved as SRAM.
    struct State {
        uint32_t magic, firmware;
        uint16_t pc, dp, rp, a[2], tr, trb, dr, sr, si, so, k, l, stack[8];
        uint8_t sp, flags[2], fault;
    };
    static constexpr uint32_t Magic=0x31315453u; // ST11
    SNST011() : rom(nullptr), s{} {}
    ~SNST011() { Unload(); }
    SNST011(const SNST011&)=delete;
    SNST011& operator=(const SNST011&)=delete;
    bool Ready() const { return rom!=nullptr; }
    bool Fault() const { return s.fault!=0; }
    void Unload() { free(rom); rom=nullptr; memset(&s,0,sizeof(s)); }
    bool Load(const uint8_t *data,size_t bytes) {
        Unload();
        if(!data || bytes!=FirmwareBytes) return false;
        rom=(uint8_t*)malloc(bytes);
        if(!rom) return false;
        memcpy(rom,data,bytes);
        // Identify firmware for save states without storing ROM bytes.
        uint32_t h=2166136261u;
        for(size_t i=0;i<bytes;++i) h=(h^rom[i])*16777619u;
        s.firmware=h; Reset(); return true;
    }
    void Reset() {
        const uint32_t hash=s.firmware;
        memset(&s,0,sizeof(s)); s.magic=Magic; s.firmware=hash; s.rp=0x3ff;
    }
    const State &GetState() const { return s; }
    bool Restore(const State &v) {
        if(!Ready() || v.magic!=Magic || v.firmware!=s.firmware ||
           v.pc>=16384 || v.dp>=2048 || v.rp>=2048 || v.sp>=8 ||
           v.flags[0]>=64 || v.flags[1]>=64 || v.fault>1) return false;
        for(uint16_t a:v.stack) if(a>=16384) return false;
        s=v; return true;
    }
    uint8_t ReadPort(uint8_t *ram,unsigned address) {
        Run(ram,16);
        if(address&1) return uint8_t(s.sr>>8);
        const uint8_t data=uint8_t(s.dr>>(((s.sr&0x1400)==0x1000)?8:0));
        CompleteTransfer();
        return data;
    }
    void WritePort(uint8_t *ram,unsigned address,uint8_t data) {
        if(address&1) return;
        Run(ram,16);
        if(s.sr&0x0400) s.dr=uint16_t((s.dr&0xff00)|data);
        else if(s.sr&0x1000) s.dr=uint16_t((s.dr&0x00ff)|(unsigned(data)<<8));
        else s.dr=uint16_t((s.dr&0xff00)|data);
        CompleteTransfer();
        Run(ram,16);
    }
    void Run(uint8_t *ram,unsigned budget) {
        if(!Ready() || s.fault) return;
        while(budget--) {
            const uint16_t old=s.pc;
            const unsigned offset=3u*old;
            const uint32_t op=uint32_t(rom[offset])|(uint32_t(rom[offset+1])<<8)|(uint32_t(rom[offset+2])<<16);
            s.pc=uint16_t((old+1)&0x3fff);
            switch(op>>22) {
            case 3: Destination(ram,op&15,uint16_t(op>>6)); break;
            case 2:
                Branch(op);
                // The firmware frequently waits for host I/O in a one-word
                // JRQM/JNRQM loop. No state can change until the host accesses DR.
                if(s.pc==old && (((op>>13)&511)==0xbe || ((op>>13)&511)==0xbc)) return;
                break;
            default: Operate(ram,op); break;
            }
            if(s.fault) return;
        }
    }
private:
    uint8_t *rom;
    State s;
    static int32_t Signed(uint16_t v) { return int32_t(v)-(v&0x8000?65536:0); }
    static uint16_t Word(const uint8_t *p,unsigned a) { return uint16_t(p[a]|(unsigned(p[a+1])<<8)); }
    static void Put(uint8_t *p,unsigned a,uint16_t v) { p[a]=uint8_t(v); p[a+1]=uint8_t(v>>8); }
    uint16_t DataROM() const { return Word(rom,49152u+2u*s.rp); }
    void CompleteTransfer() {
        if((s.sr&0x0400)||(s.sr&0x1000)) s.sr&=uint16_t(~0x9000u);
        else s.sr|=0x1000;
    }
    uint16_t Source(const uint8_t *ram,unsigned n) {
        switch(n) {
        case 0:return s.trb; case 1:return s.a[0]; case 2:return s.a[1]; case 3:return s.tr;
        case 4:return s.dp; case 5:return s.rp; case 6:return DataROM();
        case 7:return uint16_t(0x8000-((s.flags[0]>>5)&1));
        case 8:s.sr|=0x8000; return s.dr;
        case 9:return s.dr; case 10:return s.sr; case 11:case 12:return s.si;
        case 13:return s.k; case 14:return s.l; default:return Word(ram,2u*s.dp);
        }
    }
    void Destination(uint8_t *ram,unsigned n,uint16_t v) {
        switch(n) {
        case 0:break; case 1:s.a[0]=v;break; case 2:s.a[1]=v;break; case 3:s.tr=v;break;
        case 4:s.dp=v&2047;break; case 5:s.rp=v&2047;break;
        case 6:s.dr=v;s.sr|=0x8000;break;
        case 7:s.sr=uint16_t((s.sr&0x9000)|(v&0x6f83));break;
        case 8:case 9:s.so=v;break;
        case 10:s.k=v;break;case 11:s.k=v;s.l=DataROM();break;
        case 12:s.l=v;s.k=Word(ram,2u*(s.dp|0x40));break;
        case 13:s.l=v;break;case 14:s.trb=v;break;case 15:Put(ram,2u*s.dp,v);break;
        }
    }
    void Branch(uint32_t op) {
        const unsigned br=(op>>13)&511, target=((op>>2)&2047)|((op&3)<<11);
        if(br==0) {s.pc=s.so&0x3fff;return;}
        if(br==0x100||br==0x101||br==0x140||br==0x141) {
            if(br&0x40) {s.stack[s.sp]=s.pc;s.sp=(s.sp+1)&7;}
            s.pc=uint16_t(target|((br&1)<<13)); return;
        }
        bool take=false;
        if(br>=0x80&&br<=0xae&&!(br&1))
            take=((s.flags[(br>>2)&1]>>((br-0x80)/8))&1)==((br>>1)&1);
        else if(br>=0xb0&&br<=0xb3)
            take=((s.dp&15)==((br&2)?15:0))!=bool(br&1);
        else if(br==0xb4||br==0xb6||br==0xb8||br==0xba) take=!(br&2);
        else if(br==0xbc||br==0xbe) take=bool(s.sr&0x8000)==bool(br&2);
        else {s.fault=1;return;}
        if(take) s.pc=uint16_t((s.pc&0x2000)|target);
    }
    void Operate(uint8_t *ram,uint32_t op) {
        const unsigned dst=op&15, alu=(op>>16)&15, ac=(op>>15)&1;
        const uint16_t v=Source(ram,(op>>4)&15);
        if(alu) {
            const uint32_t mul=uint32_t(Signed(s.k)*Signed(s.l))*2u;
            uint16_t p;
            switch((op>>20)&3) {
            case 0:p=Word(ram,2u*s.dp);break;case 1:p=v;break;
            case 2:p=uint16_t(mul>>16);break;default:p=uint16_t(mul);break;
            }
            const uint16_t q=s.a[ac]; const unsigned oc=s.flags[ac^1]&1;
            uint32_t r=0; bool c=false,ov=false;
            switch(alu) {
            case 1:r=q|p;break;case 2:r=q&p;break;case 3:r=q^p;break;
            case 4:case 5:case 6:case 7:case 8:case 9: {
                const unsigned carry=(alu==6||alu==7)?oc:0;
                const uint16_t operand=alu>=8?1:p;
                const uint32_t d=unsigned(operand)+carry;
                const bool sub=!(alu&1);
                r=sub?uint32_t(q)-d:uint32_t(q)+d;
                c=sub?uint32_t(q)<d:r>65535;
                const int32_t signedD=Signed(operand)+int32_t(carry);
                const int32_t sr=Signed(q)+(sub?-signedD:signedD);
                ov=sr<-32768||sr>32767;break;
            }
            case 10:r=q^65535;break;
            case 11:r=(q>>1)|(q&0x8000);c=q&1;break;
            case 12:r=(uint32_t(q)<<1)|oc;c=q&0x8000;break;
            case 13:r=(uint32_t(q)<<2)|3;break;case 14:r=(uint32_t(q)<<4)|15;break;
            default:r=(q<<8)|(q>>8);break;
            }
            const uint16_t out=uint16_t(r);
            const unsigned sign=out>>15;
            unsigned f=unsigned(c)|(unsigned(out==0)<<1)|(unsigned(ov)<<2)|(sign<<4);
            if(alu>=4&&alu<=9) {
                f|=(s.flags[ac]&8)^(unsigned(ov)<<3);
                f|=ov?(sign<<5):(s.flags[ac]&32);
            } else f|=sign<<5;
            s.flags[ac]=uint8_t(f);s.a[ac]=out;
        }
        Destination(ram,dst,v);
        if(dst!=4) {
            switch((op>>13)&3) {
            case 1:s.dp=uint16_t((s.dp&~15u)|((s.dp+1)&15));break;
            case 2:s.dp=uint16_t((s.dp&~15u)|((s.dp-1)&15));break;
            case 3:s.dp&=uint16_t(~15u);break;
            }
            s.dp^=uint16_t(((op>>9)&15)<<4);
        }
        if((op&256)&&dst!=5) s.rp=(s.rp-1)&2047;
        if(op&(1u<<22)) {s.sp=(s.sp-1)&7;s.pc=s.stack[s.sp];}
    }
};
#endif
