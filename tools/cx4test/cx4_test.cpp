// Original synthetic HLE vectors. No cartridge ROM or firmware is needed.
#include "sncx4.h"
#include <cmath>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"CX4 failure at line %d: %s\n",__LINE__,#x); std::exit(1); } } while(0)
static Uint32 rng = 0x123bc5ad;
static Uint32 Rand() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static void W(SNCX4 &c, unsigned a, unsigned v, int n=2) {
    for(int i=0;i<n;++i) c.Write(a+i,Uint8(v>>(8*i)));
}
static unsigned R(SNCX4 &c, unsigned a, int n=2) {
    unsigned v=0; for(int i=0;i<n;++i) v|=unsigned(c.Read(a+i))<<(8*i); return v;
}
static void Cmd(SNCX4 &c, unsigned cmd, unsigned mode=2) {
    c.Write(0x7f4d,Uint8(mode)); c.Write(0x7f4f,Uint8(cmd));
    CHECK(c.Read(0x7f5e)==0);
}
struct Reader {
    unsigned calls=0;
    unsigned mask=0xff;
    std::vector<Uint8> data=std::vector<Uint8>(65536,0xff);
    static Uint8 Read(void *ptr, Uint32 a) {
        Reader &self=*static_cast<Reader*>(ptr);
        CHECK(++self.calls<1000000); // malformed continuation must not hang
        if(a==0xffffff) return 0xa5;
        return self.data[a&0xffff]&self.mask;
    }
};
static void Arithmetic() {
    SNCX4 c;
    constexpr long double pi=3.1415926535897932384626433832795L;
    const int points[][3]={{3,4,2},{3,4,5},{100,100,10},{-5,12,7},
        {-32768,-32768,32767},{0,0,10},{1,0,-32768},
        {1,1,1},{1,-1,1},{-1,1,1},{-1,-1,1},{1,100,10},{-100,-1,10}};
    for(unsigned i=0;i<12000;++i) {
        const int x=i<sizeof(points)/sizeof(points[0])?points[i][0]:Int16(Rand());
        const int y=i<sizeof(points)/sizeof(points[0])?points[i][1]:Int16(Rand());
        const int len=i<sizeof(points)/sizeof(points[0])?points[i][2]:Int16(Rand());
        const long double norm=std::sqrt((long double)x*x+(long double)y*y);
        W(c,0x7f80,x); W(c,0x7f83,y); Cmd(c,0x15);
        CHECK(R(c,0x7f80)==unsigned(norm));
        W(c,0x7f80,x); W(c,0x7f83,y); Cmd(c,0x1f);
        const int expected=x==0?(y>0?128:384):
            ((int(std::atan((long double)y/x)*256/pi)+(x<0?256:0))&511);
        CHECK(R(c,0x7f86)==unsigned(expected));
        W(c,0x7f80,x); W(c,0x7f83,y); W(c,0x7f86,len); Cmd(c,0x0d);
        const long double scale=norm?len/norm:0;
        const int ex=int(x*scale*98/100), ey=int(y*scale*99/100);
        // The approximate HLE's floating conversion may straddle an integer
        // boundary by one LSB. Explicit vectors below pin exact common cases.
        CHECK(std::abs(int(Int16(R(c,0x7f89)))-ex)<=1);
        CHECK(std::abs(int(Int16(R(c,0x7f8c)))-ey)<=1);
        const Uint32 a=Rand()&0xffffff,b=Rand()&0xffffff;
        W(c,0x7f80,a,3); W(c,0x7f83,b,3); Cmd(c,0x25);
        CHECK(R(c,0x7f80,3)==((Uint64(a)*b)&0xffffff));
        W(c,0x7f80,a,3); Cmd(c,0x54);
        const Int64 sa=(a&0x800000)?Int64(a)-0x1000000:a;
        const Uint64 result=R(c,0x7f83,3)|(Uint64(R(c,0x7f86,3))<<24);
        CHECK(result==Uint64(sa*sa));
    }
    W(c,0x7f80,100); W(c,0x7f83,100); W(c,0x7f86,10); Cmd(c,0x0d);
    CHECK(R(c,0x7f89)==6 && R(c,0x7f8c)==7);
    W(c,0x7f80,0); W(c,0x7f83,0xffff); Cmd(c,0x10);
    CHECK(R(c,0x7f86,3)==0xffffff && R(c,0x7f89,3)==0);
    for(int angle=0;angle<512;angle+=128) {
        W(c,0x7f80,angle); W(c,0x7f83,0xffff); Cmd(c,0x13);
        const int32_t mag=(65535*32767)>>7;
        // Low 24 bits are retained even when the mathematical product exceeds signed 32-bit.
        const int x=angle==0?mag:angle==256?-mag-1:0;
        const int y=angle==128?mag:angle==384?-mag-1:0;
        CHECK(R(c,0x7f86,3)==(unsigned(x)&0xffffff));
        CHECK(R(c,0x7f89,3)==(unsigned(y)&0xffffff));
    }
    W(c,0x7f81,0xffff); W(c,0x7f83,1); Cmd(c,0x05);
    CHECK(R(c,0x7f80)==0xff00);
    Cmd(c,0x24,0x0e); CHECK(R(c,0x7f80,1)==9);
    Cmd(c,0x89,0x0e); CHECK(R(c,0x7f80,3)==0x054336);
    Cmd(c,0x5c,0x0e); CHECK(R(c,0x6000,3)==0 && R(c,0x6003,1)==255);
    unsigned sum=0;for(unsigned i=0;i<0x800;++i) sum+=c.Read(0x6000+i);
    Cmd(c,0x40,0x0e); CHECK(R(c,0x7f80)==(sum&0xffff));
    // Cardinal rotations at scale 1 must not attenuate the coordinates.
    for(int angle=0;angle<128;angle+=32) {
        W(c,0x7f81,20);W(c,0x7f84,-10);W(c,0x7f87,5);
        W(c,0x7f89,0,1);W(c,0x7f8a,0,1);W(c,0x7f8b,angle,1);W(c,0x7f90,256);
        Cmd(c,0x2d);
        const int xs[]={20,-10,-20,10},ys[]={-10,-20,10,20};
        CHECK(Int16(R(c,0x7f80))==xs[angle/32] && Int16(R(c,0x7f83))==ys[angle/32]);
    }
}
// Test the two integer numerators adjacent to every rational threshold
// for every possible 16-bit magnitude. Negative pairs include -32768.
static void AngleBoundaries()
{
    SNCX4 c;
    constexpr long double pi=3.1415926535897932384626433832795L;
    unsigned cases=0;
    for(int k=1;k<64;++k) {
        const long double t=std::tan(k*pi/256);
        for(int d=1;d<=32768;++d) {
            const int below=int(t*d);
            for(int n=below;n<=below+1;++n) {
                // both coordinates negative, so the reported angle is
                // the first octant + 256. Covers every denominator.
                W(c,0x7f80,-d);W(c,0x7f83,-n);Cmd(c,0x1f);
                const int expected=256+int(std::atan((long double)n/d)*256/pi);
                CHECK(R(c,0x7f86)==unsigned(expected));
                ++cases;
            }
        }
    }
    std::printf("CX4 angle thresholds: %u adjacent rational cases PASS\n",cases);
}
static void GraphicsAndState() {
    SNCX4 c; Reader reader;c.SetMemReader(Reader::Read,&reader);
    // DMA crosses the 24-bit address wrap and retains its callback on restore.
    reader.data[0]=0x17;reader.data[1]=0x39;
    W(c,0x7f40,0xffffff,3);W(c,0x7f43,3);W(c,0x7f45,0x6000);W(c,0x7f47,0,1);
    CHECK(R(c,0x6000,3)==0x3917a5 && reader.calls==3);
    std::vector<Uint8> state(SNCX4::StateBytes),after(SNCX4::StateBytes);
    c.SaveState(state.data()); c.Reset();CHECK(R(c,0x6000,3)==0);
    CHECK(c.RestoreState(state.data()));c.SaveState(after.data());CHECK(state==after);
    state[0]^=1;CHECK(!c.RestoreState(state.data()));c.SaveState(state.data());CHECK(state==after);
    // One 8x8 tile of color 1 -> planar output (scale 1:1, no rotation).
    for(unsigned a=0x6600;a<0x6620;++a)c.Write(a,0x11);
    W(c,0x7f80,0);W(c,0x7f83,0);W(c,0x7f86,0);W(c,0x7f89,8,1);W(c,0x7f8c,8,1);
    W(c,0x7f8f,4096);W(c,0x7f92,4096);Cmd(c,0,3);
    for(unsigned i=0;i<32;++i) CHECK(c.Read(0x6000+i)==(i<16&&!(i&1)?255:0));
    // Disintegrate at 1:1 scale should produce the same planar tile.
    c.Reset();for(unsigned a=0x6600;a<0x6620;++a)c.Write(a,0x11);
    W(c,0x7f89,8,1);W(c,0x7f8c,8,1);W(c,0x7f86,256);W(c,0x7f8f,256);
    Cmd(c,0,0x0b);
    for(unsigned i=0;i<32;++i) CHECK(c.Read(0x6000+i)==(i<16&&!(i&1)?255:0));
    // Wave setup: zero wave offset and pattern; first row below the wave
    // stays empty, last row is all second-plane pixels.
    c.Reset();Cmd(c,0,0x0c);
    CHECK(R(c,0x6000)==0 && R(c,0x680e)==0xff00);
    // Padded scale/rotate on an 8x8 sprite keeps the first tile planar.
    c.Reset();for(unsigned a=0x6600;a<0x6620;++a)c.Write(a,0x11);
    W(c,0x7f89,8,1);W(c,0x7f8c,8,1);W(c,0x7f8f,4096);W(c,0x7f92,4096);
    Cmd(c,0,7);
    for(unsigned i=0;i<32;++i) CHECK(c.Read(0x6000+i)==(i<16&&!(i&1)?255:0));
    // Single OAM entry: one read of the sprite count instead of two.
    c.Reset();reader.calls=0;reader.data[0x9000]=1;reader.data[0x9001]=0x20;
    reader.data[0x9002]=2;reader.data[0x9003]=3;reader.data[0x9004]=4;
    W(c,0x6620,1,1);W(c,0x6220,10);W(c,0x6222,20);
    W(c,0x6225,5,1);W(c,0x6227,0x009000,3); Cmd(c,0,0);
    CHECK(R(c,0x6000,3)==0x09170c && (c.Read(0x6200)&3)==2 && reader.calls==5);
    // Wireframe continuation sentinel without a preceding endpoint: terminate.
    c.Reset();reader.calls=0;std::fill(reader.data.begin(),reader.data.end(),255);
    W(c,0x6295,255,1);W(c,0x7f80,0x009000,3);Cmd(c,1,8);
    CHECK(reader.calls==255*5);
    // A valid segment followed by a continuation; exactly five header and
    // twelve vertex bytes per segment, with no backwards reads.
    reader.calls=0;const Uint8 list[]={0x91,0,0x91,6,1,255,255,0x91,12,2};
    std::memcpy(reader.data.data()+0x9000,list,sizeof(list));
    for(int i=0;i<18;++i)reader.data[0x9100+i]=0;
    reader.data[0x9107]=8;reader.data[0x910f]=8;
    W(c,0x6295,2,1); W(c,0x7f90,255,1);Cmd(c,1,8);
    CHECK(reader.calls==34);
    // Extreme count/dimension, and randomized legal-size graphics controls.
    // ASan/UBSan exercise backing-store bounds, arithmetic and termination.
    c.Reset();W(c,0x7f80,65535);W(c,0x6b00,65535);Cmd(c,0,5);
    for(int i=0;i<300;++i) {
        c.Reset();reader.calls=0;
        for(unsigned a=0x7f80;a<=0x7f94;++a)c.Write(a,Uint8(Rand()));
        W(c,0x7f80,Rand()&511);
        Cmd(c,0,(i&1)?3:7);
        c.Reset();for(unsigned a=0x7f80;a<=0x7f94;++a)c.Write(a,Uint8(Rand()));
        Cmd(c,0,0x0b);
        c.Reset();for(unsigned a=0x7f80;a<=0x7f94;++a)c.Write(a,Uint8(Rand()));
        Cmd(c,0x22);
    }
}
int main() {
    Arithmetic();AngleBoundaries();GraphicsAndState();
    std::puts("CX4 arithmetic (12000 vector/angle/multiply/square cases), command, DMA, OAM, wireframe, bounds and state: PASS");
}
