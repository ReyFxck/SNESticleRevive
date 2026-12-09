/* SPDX-License-Identifier: GPL-3.0-or-later
 * RTC-4513 serial register interface (SPC7110). Independent hardware model.
 */
#ifndef SNRTC4513_H
#define SNRTC4513_H
#include <stdint.h>
#include <string.h>
#include <time.h>

namespace SNSPC7110 {
class RTC4513 {
public:
    enum { BatteryBytes=24 };
    struct State { uint8_t selected,phase,command,index,ready; };
private:
    State s{};
    static unsigned ReadBCD(const uint8_t *r,unsigned n,unsigned mask=15) {
        return r[n]+10*(r[n+1]&mask);
    }
    static void BCD(uint8_t *r,unsigned n,unsigned value,unsigned mask=15) {
        r[n]=uint8_t(value%10);r[n+1]=uint8_t((r[n+1]&~mask)|((value/10)&mask));
    }
    static unsigned Days(unsigned y,unsigned m) {
        static constexpr unsigned n[]={31,28,31,30,31,30,31,31,30,31,30,31};
        return n[m-1]+(m==2&&y%4==0);
    }
    // 16 nibbles + little-endian epoch + magic. No host ABI in SRAM.
    static void StoreTime(uint8_t *b,uint32_t now) {
        for(unsigned i=0;i<4;++i)b[16+i]=uint8_t(now>>(8*i));
    }
    static uint32_t Stamp(const uint8_t *b) {
        return uint32_t(b[16])|(uint32_t(b[17])<<8)|(uint32_t(b[18])<<16)|(uint32_t(b[19])<<24);
    }
    static void Init(uint8_t *b,uint32_t now) {
        memset(b,0,BatteryBytes);memcpy(b+20,"RTC1",4);
        time_t t=time_t(now);const struct tm *g=gmtime(&t);
        BCD(b,0,g?unsigned(g->tm_sec)%60:0);
        BCD(b,2,g?unsigned(g->tm_min):0);
        BCD(b,4,g?unsigned(g->tm_hour):0);
        BCD(b,6,g?unsigned(g->tm_mday):1);
        BCD(b,8,g?unsigned(g->tm_mon+1):1);
        BCD(b,10,g?unsigned(g->tm_year+1900)%100:0);
        b[12]=g?uint8_t(g->tm_wday):0;
        b[13]=2;b[14]=1;b[15]=4;
        StoreTime(b,now);
    }
    static unsigned Bounded(unsigned v,unsigned max,unsigned fallback=0) {
        return v<=max?v:fallback;
    }
    static void Advance(uint8_t *b,uint32_t delta) {
        unsigned sec=Bounded(ReadBCD(b,0,7),59),min=Bounded(ReadBCD(b,2,7),59);
        unsigned hour=ReadBCD(b,4,3);
        if(!(b[15]&4))hour=(hour%12)+(b[5]&4?12:0);
        hour=Bounded(hour,23);
        const uint64_t total=uint64_t(hour)*3600+min*60+sec+delta;
        unsigned days=unsigned(total/86400),daytime=unsigned(total%86400);
        const unsigned h=daytime/3600;
        BCD(b,0,daytime%60,7);BCD(b,2,daytime/60%60,7);
        if(b[15]&4)BCD(b,4,h,3);
        else {BCD(b,4,h%12?h%12:12,3);b[5]=uint8_t((b[5]&~4)|(h>=12?4:0));}
        if(!(b[13]&2))return; // calendar disabled: six nibbles are user RAM
        unsigned y=Bounded(ReadBCD(b,10),99),m=Bounded(ReadBCD(b,8,1),12,1);
        if(!m)m=1;
        unsigned d=Bounded(ReadBCD(b,6,3),Days(y,m),1);
        if(!d)d=1;
        b[12]=uint8_t((b[12]%7+days)%7);
        // The 100-year calendar repeats; avoid huge loops after clock changes.
        days%=36525;
        while(days>=Days(y,m)-d+1) {
            days-=Days(y,m)-d+1;d=1;
            if(++m==13){m=1;y=(y+1)%100;}
        }
        BCD(b,6,d+days,3);BCD(b,8,m,1);BCD(b,10,y);
    }
    static void Sync(uint8_t *b,uint32_t now) {
        if(memcmp(b+20,"RTC1",4)){Init(b,now);return;}
        for(unsigned i=0;i<16;++i)b[i]&=15;
        const uint32_t old=Stamp(b);
        if(now>old && !(b[15]&3) && !(b[13]&1))Advance(b,now-old);
        StoreTime(b,now);
    }
public:
    RTC4513()=default;
    void Reset(){s=State{};}
    State GetState() const{return s;}
    bool Restore(State v) {
        if(v.selected>1||v.phase>3||v.index>15||v.ready>1||
           (v.command!=0&&v.command!=3&&v.command!=12)||
           (!v.selected&&(v.phase||v.ready||v.command))||
           (v.phase>=2&&!v.command))return false;
        s=v;return true;
    }
    uint8_t Read(unsigned a,uint8_t *battery,uint32_t now) {
        if(a==0x4840)return s.selected;
        if(a==0x4842)return s.ready?0x80:0;
        if(a!=0x4841||!s.selected||s.phase!=3||s.command!=12)return 0;
        (void)now;
        const uint8_t v=battery[s.index]&15;
        s.index=(s.index+1)&15;return v;
    }
    void Write(unsigned a,uint8_t value,uint8_t *battery,uint32_t now) {
        value&=15;
        if(a==0x4840) {
            if(value&1) {
                if(!s.selected){Sync(battery,now);s={1,1,0,0,1};}
            } else if(s.selected) {
                battery[15]&=6; // RESET and TEST auto-clear on deselect
                StoreTime(battery,now);Reset();
            }
            return;
        }
        if(a!=0x4841||!s.selected)return;
        if(s.phase==1) {
            if(value==3||value==12){s.command=value;s.phase=2;}
        }else if(s.phase==2) {
            s.index=value;s.phase=3;
        }else if(s.phase==3&&s.command==3) {
            battery[s.index]=value;
            if(s.index==13&&(value&8)) {
                const unsigned sec=ReadBCD(battery,0,7);
                BCD(battery,0,0,7);if(sec>=30)Advance(battery,60);
                battery[13]&=7;
            }
            if(s.index==15&&(value&1))BCD(battery,0,0,7);
            s.index=(s.index+1)&15;StoreTime(battery,now);
        }
    }
};
}
#endif
