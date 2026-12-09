/* SPDX-License-Identifier: GPL-3.0-or-later
 * SPC7110 arithmetic/bitplane decoder, from the hardware algorithm and
 * numerical probability tables documented in Fullsnes (no emulator code).
 */
#ifndef SNSPC7110_H
#define SNSPC7110_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace SNSPC7110 {
class Decoder {
public:
    struct State {
        uint32_t source, pixels, produced;
        uint16_t input;
        uint8_t mode, range, bits, previous, valid;
        uint8_t probability[32], invert[32], order[16], plane[4], highPlanes[16];
    };
private:
    State s{};
    static uint8_t Byte(const uint8_t *rom,size_t size,uint32_t offset) {
        return rom&&size?rom[(size&(size-1))?offset%size:offset&(size-1)]:0;
    }
    uint8_t Next(const uint8_t *rom,size_t size) {
        const uint8_t b=Byte(rom,size,s.source);
        s.source=(s.source+1)&0xffffff;return b;
    }
    unsigned Decode(const uint8_t *rom,size_t size,unsigned context,unsigned decoded) {
        static constexpr uint8_t prob[53]={
            90,37,17,8,3,1,90,63,44,32,23,17,12,9,7,5,4,3,2,
            90,72,58,46,38,31,25,21,17,14,11,9,8,7,5,4,4,3,2,
            2,88,77,67,59,52,46,41,37,86,79,71,65,60,55};
        static constexpr uint8_t lps[53]={
            1,6,8,10,12,15,7,19,21,22,23,25,26,28,29,31,32,34,35,
            20,39,40,42,44,45,46,25,26,26,27,28,29,30,31,33,33,34,35,
            36,39,47,48,49,50,51,44,45,47,47,48,49,50,51};
        static constexpr uint8_t mps[53]={
            1,2,3,4,5,5,7,8,9,10,11,12,13,14,15,16,17,18,5,
            20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,
            5,40,41,42,43,44,45,46,24,48,49,50,51,52,43};
        const unsigned i=s.probability[context],p=prob[i];
        unsigned result=(decoded<<1)^s.invert[context];
        unsigned range=unsigned(s.range)-p;
        if((s.input>>8)>range){
            s.input=uint16_t(s.input-((range+1)<<8));
            range=p-1;
            if(range>79)s.invert[context]^=1;
            result^=1;s.probability[context]=lps[i];
        }else if(range<=126)s.probability[context]=mps[i];
        while(range<=126){
            if(!s.bits){s.input=uint16_t((s.input&0xff00)|Next(rom,size));s.bits=8;}
            range=(range<<1)|1;s.input=uint16_t(s.input<<1);--s.bits;
        }
        s.range=uint8_t(range);return result;
    }
    static unsigned Context(unsigned a,unsigned b,unsigned c) {
        if(a==b)return b==c?0:1;
        if(b==c)return 2;
        return a==c?3:4;
    }
    static void Front(uint8_t *order,unsigned count,unsigned pixel) {
        unsigned i=0;
        while(i<count&&order[i]!=pixel)++i;
        if(i==count)return;
        for(;i;i--)order[i]=order[i-1];
        order[0]=uint8_t(pixel);
    }
    void Pixel(unsigned a,unsigned b,unsigned step,unsigned decoded) {
        const unsigned count=1u<<step;
        uint8_t order[16];
        Front(s.order,count,a);
        memcpy(order,s.order,count);
        Front(order,count,s.previous);Front(order,count,b);Front(order,count,a);
        s.pixels=(s.pixels<<step)|order[decoded];
        s.previous=uint8_t(b);
    }
    void Planes(unsigned bpp) {
        for(unsigned p=0;p<bpp;++p){
            unsigned value=0;
            for(unsigned x=0;x<8;++x)value=(value<<1)|((s.pixels>>((7-x)*bpp+(bpp-1-p)))&1);
            s.plane[p]=uint8_t(value);
        }
    }
public:
    Decoder(){Reset();}
    void Reset(){memset(&s,0,sizeof s);for(unsigned i=0;i<16;++i)s.order[i]=uint8_t(i);}
    bool Begin(const uint8_t *rom,size_t size,unsigned mode,uint32_t offset) {
        Reset();
        if(!rom||!size||mode>2)return false;
        s.mode=uint8_t(mode);s.source=offset&0xffffff;s.range=255;s.valid=1;
        s.input=uint16_t(unsigned(Next(rom,size))<<8);
        return true;
    }
    uint8_t Read(const uint8_t *rom,size_t size) {
        if(!s.valid||!rom||!size)return 0;
        const unsigned index=s.produced++;
        if(!s.mode){
            for(unsigned half=0;half<2;++half){
                const unsigned base=half*15;
                unsigned d=0;
                for(unsigned bit=0;bit<4;++bit)d=Decode(rom,size,base+(1u<<bit)-1+d,d);
                s.pixels=(s.pixels<<4)^(((s.pixels>>12)^d)&15);
            }
            return uint8_t(s.pixels);
        }
        if(s.mode==1){
            if(!(index&1)){
                for(unsigned i=0;i<8;++i){
                    const unsigned a=(s.pixels>>2)&3,b=(s.pixels>>14)&3;
                    const unsigned c=Context(a,b,s.previous);
                    unsigned d=Decode(rom,size,c,0);
                    d=Decode(rom,size,c*2+5+d,d);
                    Pixel(a,b,2,d);
                }
                Planes(2);
            }
            return s.plane[index&1];
        }
        if(index&16)return s.highPlanes[index&15];
        if(!(index&1)){
            static constexpr uint8_t next[15]={0,0,0,15,17,19,21,23,25,25,25,25,25,27,29};
            for(unsigned i=0;i<8;++i){
                const unsigned a=s.pixels&15,b=s.pixels>>28;
                unsigned d=Decode(rom,size,0,0),c=d+1;
                d=Decode(rom,size,c,d);
                c=c==2?d+11:Context(a,b,s.previous)+3+d*5;
                d=Decode(rom,size,c,d);
                d=Decode(rom,size,next[c]+(d&1),d);
                Pixel(a,b,4,d);
            }
            Planes(4);
            s.highPlanes[index&15]=s.plane[2];
            s.highPlanes[(index&15)+1]=s.plane[3];
        }
        return s.plane[index&1];
    }
    const State &GetState() const{return s;}
    bool Restore(const State &v){
        if(v.mode>2||v.valid>1||v.bits>8||v.previous>=(v.mode==1?4:16)||v.source>0xffffff||(v.valid&&v.range<127))return false;
        for(unsigned i=0;i<32;++i)if(v.probability[i]>=53||v.invert[i]>1)return false;
        unsigned seen=0;
        for(unsigned i=0;i<16;++i){if(v.order[i]>=16||(v.mode==1&&i<4&&v.order[i]>=4)||(seen&(1u<<v.order[i])))return false;seen|=1u<<v.order[i];}
        s=v;return true;
    }
};
// Register-facing unit. The bus mapper will provide the DATA ROM only
// (after the cartridge's first 1 MiB of program ROM).
class Chip {
public:
    struct State {
        uint32_t magic;
        uint8_t regs[0x35],pointerWrites,offsetWrites,activeMode;
        Decoder::State decoder;
    };
private:
    static constexpr uint32_t Magic=0x30313753u;
    uint8_t regs[0x35]={},pointerWrites=0,offsetWrites=0,activeMode=0;
    Decoder decoder;
    unsigned Get16(unsigned a) const {return regs[a]|(unsigned(regs[a+1])<<8);}
    uint32_t Get24(unsigned a) const {return Get16(a)|(uint32_t(regs[a+2])<<16);}
    uint32_t Get32(unsigned a) const {return Get16(a)|(uint32_t(Get16(a+2))<<16);}
    void Put16(unsigned a,unsigned v){regs[a]=uint8_t(v);regs[a+1]=uint8_t(v>>8);}
    void Put24(unsigned a,uint32_t v){Put16(a,v);regs[a+2]=uint8_t(v>>16);}
    void Put32(unsigned a,uint32_t v){Put16(a,v);Put16(a+2,v>>16);}
    static int32_t Signed16(unsigned v){return int32_t(v)-(v&0x8000?65536:0);}
    static int64_t Signed32(uint32_t v){return int64_t(v)-(v&0x80000000u?0x100000000ll:0);}
    int32_t Offset(bool byte=false) const {
        if(byte)return int32_t(regs[0x14])-((activeMode&8)&&(regs[0x14]&128)?256:0);
        const unsigned v=Get16(0x14);return activeMode&8?Signed16(v):int32_t(v);
    }
    int32_t Step() const {
        if(!(activeMode&1))return 1;
        const unsigned v=Get16(0x16);return activeMode&4?Signed16(v):int32_t(v);
    }
    static uint8_t Data(const uint8_t*rom,size_t size,uint32_t addr){
        return rom&&size?rom[(size&(size-1))?(addr&0xffffff)%size:addr&(size-1)]:0;
    }
    void Multiply(){
        const unsigned a=Get16(0x20),b=Get16(0x24);
        Put32(0x28,regs[0x2e]&1?uint32_t(Signed16(a)*Signed16(b)):uint32_t(a)*b);
    }
    void Divide(){
        const uint32_t a=Get32(0x20);const unsigned b=Get16(0x26);
        if(!b){Put32(0x28,0);Put16(0x2c,a);return;}
        if(regs[0x2e]&1){
            const int64_t n=Signed32(a),d=Signed16(b);
            Put32(0x28,uint32_t(n/d));Put16(0x2c,unsigned(n%d));
        }else{Put32(0x28,a/b);Put16(0x2c,a%b);}
    }
    void Begin(const uint8_t*rom,size_t size){
        const uint32_t entry=Get24(1)+unsigned(regs[4])*4;
        const unsigned mode=Data(rom,size,entry);
        const uint32_t source=(uint32_t(Data(rom,size,entry+1))<<16)|
                              (uint32_t(Data(rom,size,entry+2))<<8)|Data(rom,size,entry+3);
        regs[0x0c]=0;
        if(!decoder.Begin(rom,size,mode,source))return;
        // Offset is measured in decoded units when scaled seeking is enabled.
        const unsigned skip=Get16(5)<<((regs[0x0b]&2)?mode:0);
        for(unsigned i=0;i<skip;++i)decoder.Read(rom,size);
        regs[0x0c]=0x80;
    }
public:
    Chip(){Reset();}
    void Reset(){
        memset(regs,0,sizeof regs);pointerWrites=offsetWrites=activeMode=0;
        regs[0x32]=1;regs[0x33]=2;decoder.Reset();
    }
    bool SramEnabled() const{return (regs[0x30]&0x80)!=0;}
    unsigned Bank(unsigned group) const{return group<3?regs[0x31+group]&3:0;}
    uint8_t ReadMapped(const uint8_t*rom,size_t size,unsigned group,uint32_t addr) const {
        return Data(rom,size,(Bank(group)<<20)|(addr&0xfffff));
    }
    uint8_t Read(unsigned address,const uint8_t*rom,size_t size){
        const unsigned a=address&0xff;
        switch(a){
        case 0:Put16(9,Get16(9)-1);return decoder.Read(rom,size);
        case 0x0c:{const uint8_t v=regs[a];regs[a]&=0x7f;return v;}
        case 0x10: {
            if(pointerWrites!=7)return 0;
            const uint32_t p=Get24(0x11);
            const uint8_t v=Data(rom,size,p+((activeMode&2)?uint32_t(Offset()):0));
            // The offset-read form advances the offset; otherwise the
            // selected increment goes to the pointer or offset.
            if(activeMode&2)Put16(0x14,Get16(0x14)+1);
            else if(activeMode&16)Put16(0x14,Get16(0x14)+Step());
            else Put24(0x11,p+Step());
            return v;
        }
        case 0x1a:{
            if(pointerWrites!=7)return 0;
            const uint32_t p=Get24(0x11)+Offset();
            const uint8_t v=Data(rom,size,p);
            if((activeMode&0x60)==0x60)Put24(0x11,p);
            return v;
        }
        default:return a<sizeof regs?regs[a]:0;
        }
    }
    void Write(unsigned address,uint8_t data,const uint8_t*rom,size_t size){
        const unsigned a=address&0xff;
        if(a>=sizeof regs||a==0||a==0x0c||a==0x10||a==0x1a||(a>=0x28&&a<=0x2d)||a==0x2f)return;
        regs[a]=data;
        if(a==6)Begin(rom,size);
        else if(a>=0x11&&a<=0x13){
            pointerWrites|=uint8_t(1u<<(a-0x11));
            // Hardware research reports a nonzero high-byte write alone
            // enables direct reads, even if the low/middle bytes remain zero.
            if(a==0x13&&data)pointerWrites=7;
        }
        else if(a==0x18){activeMode=0;offsetWrites=0;}
        else if(a==0x14||a==0x15){
            offsetWrites|=uint8_t(1u<<(a-0x14));
            if(offsetWrites==3){
                activeMode=regs[0x18]&0x7f;
                const unsigned action=(activeMode>>5)&3;
                if(action==1||action==2)Put24(0x11,Get24(0x11)+Offset(action==1));
            }
        }else if(a==0x25)Multiply();
        else if(a==0x27)Divide();
        else if(a==0x2e)memset(regs+0x20,0,14);
        else if(a>=0x31&&a<=0x33)regs[a]&=3;
    }
    State GetState() const {
        State s{};s.magic=Magic;memcpy(s.regs,regs,sizeof regs);s.pointerWrites=pointerWrites;
        s.offsetWrites=offsetWrites;s.activeMode=activeMode;s.decoder=decoder.GetState();return s;
    }
    bool Restore(const State &s){
        if(s.magic!=Magic||s.pointerWrites>7||s.offsetWrites>3||s.activeMode>127||
            s.regs[0x31]>3||s.regs[0x32]>3||s.regs[0x33]>3||!decoder.Restore(s.decoder))return false;
        memcpy(regs,s.regs,sizeof regs);pointerWrites=s.pointerWrites;offsetWrites=s.offsetWrites;
        activeMode=s.activeMode;return true;
    }
};

}
#endif
