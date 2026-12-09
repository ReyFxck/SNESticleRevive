/* SPDX-License-Identifier: GPL-3.0-or-later
 * ST010 command-level implementation from public hardware documentation.
 * No firmware or other emulator code is included.
 */
#ifndef SNST010_H
#define SNST010_H
#include <stdint.h>
#include <string.h>

namespace SNST010 {
constexpr unsigned RamBytes = 4096;
constexpr unsigned Command = 0x20, Status = 0x21;

// Bytewise little-endian access: valid on R5900 and unaligned host buffers.
inline uint16_t Read16(const uint8_t *r, unsigned a) {
    return uint16_t(r[a] | (unsigned(r[a+1]) << 8));
}
inline int32_t Signed16(uint16_t w) {
    return int32_t(w) - (w & 0x8000 ? 65536 : 0);
}
inline void Write16(uint8_t *r, unsigned a, uint16_t w) {
    r[a] = uint8_t(w); r[a+1] = uint8_t(w >> 8);
}
inline void Write32(uint8_t *r, unsigned a, uint32_t w) {
    Write16(r,a,uint16_t(w)); Write16(r,a+2,uint16_t(w >> 16));
}
inline uint32_t Multiply(int32_t x, int32_t y) {
    // The doubled signed product wraps modulo 2^32, including -32768 squared.
    return uint32_t(x*y) * 2u;
}
inline int32_t Q15(int32_t x, int32_t y) {
    const int32_t p = x*y;
    return p >= 0 ? p / 32768 : -int32_t((uint32_t(-p) + 32767u) / 32768u);
}
inline int32_t Sin(uint16_t angle) {
    // Published hardware observations (quarter-wave magnitude). The
    // asymmetric one-LSB samples are retained below.
    static const uint16_t quarter[65] = {
        0x0000,0x0324,0x0648,0x096a,0x0c8c,0x0fab,0x12c8,0x15e2,
        0x18f9,0x1c0b,0x1f1a,0x2223,0x2528,0x2826,0x2b1f,0x2e11,
        0x30fb,0x33df,0x36ba,0x398c,0x3c56,0x3f17,0x41ce,0x447a,
        0x471c,0x49b4,0x4c3f,0x4ebf,0x5133,0x539b,0x55f5,0x5842,
        0x5a82,0x5cb3,0x5ed7,0x60eb,0x62f1,0x64e8,0x66cf,0x68a6,
        0x6a6d,0x6c23,0x6dc9,0x6f5e,0x70e2,0x7254,0x73b5,0x7504,
        0x7641,0x776b,0x7884,0x7989,0x7a7c,0x7b5c,0x7c29,0x7ce3,
        0x7d89,0x7e1d,0x7e9c,0x7f09,0x7f61,0x7fa6,0x7fd8,0x7ff5,0x7fff
    };
    const unsigned i=angle >> 8, h=i & 127;
    int32_t v=quarter[h <= 64 ? h : 128-h];
    switch(i) {
        case 120: case 206: case 227: case 231: case 234: case 238:
        case 239: case 241: case 244: case 246: case 248: case 252:
        case 254: --v; break;
        case 131: case 147: case 163: ++v; break;
        default: break;
    }
    return i >= 128 ? -v : v;
}
inline int32_t Cos(uint16_t angle) { return Sin(uint16_t(angle+0x4000)); }
// Host-only derived cache. Restoring a savestate cannot stale the result:
 // the coefficients are a pure function of the high byte of the angle.
struct RasterCache {
    unsigned angle=256;
    uint8_t coefficients[3][352];
};
inline void Raster(uint8_t *r, uint16_t a, RasterCache *cache=nullptr) {
    // Measured per-line coefficients, not a floating point approximation.
    static const uint16_t scale[176] = {
        0x380,0x325,0x2da,0x29c,0x268,0x23b,0x215,0x1f3,
        0x1d5,0x1bb,0x1a3,0x18e,0x17b,0x16a,0x15a,0x14b,
        0x13e,0x132,0x126,0x11c,0x112,0x109,0x100,0xf8,
        0xf0,0xe9,0xe3,0xdc,0xd6,0xd1,0xcb,0xc6,
        0xc1,0xbd,0xb8,0xb4,0xb0,0xac,0xa8,0xa5,
        0xa2,0x9e,0x9b,0x98,0x95,0x93,0x90,0x8d,
        0x8b,0x88,0x86,0x84,0x82,0x80,0x7e,0x7c,
        0x7a,0x78,0x76,0x74,0x73,0x71,0x6f,0x6e,
        0x6c,0x6b,0x69,0x68,0x67,0x65,0x64,0x63,
        0x62,0x60,0x5f,0x5e,0x5d,0x5c,0x5b,0x5a,
        0x59,0x58,0x57,0x56,0x55,0x54,0x53,0x52,
        0x51,0x51,0x50,0x4f,0x4e,0x4d,0x4d,0x4c,
        0x4b,0x4b,0x4a,0x49,0x48,0x48,0x47,0x47,
        0x46,0x45,0x45,0x44,0x44,0x43,0x42,0x42,
        0x41,0x41,0x40,0x40,0x3f,0x3f,0x3e,0x3e,
        0x3d,0x3d,0x3c,0x3c,0x3b,0x3b,0x3a,0x3a,
        0x3a,0x39,0x39,0x38,0x38,0x38,0x37,0x37,
        0x36,0x36,0x36,0x35,0x35,0x35,0x34,0x34,
        0x34,0x33,0x33,0x33,0x32,0x32,0x32,0x31,
        0x31,0x31,0x30,0x30,0x30,0x30,0x2f,0x2f,
        0x2f,0x2e,0x2e,0x2e,0x2e,0x2d,0x2d,0x2d,
        0x2d,0x2c,0x2c,0x2c,0x2c,0x2b,0x2b,0x2b
    };
    const int32_t s=Sin(a), c=Cos(a);
    Write16(r,0,a>>8); Write16(r,2,uint16_t(s)); Write16(r,4,uint16_t(c));
    if(cache) {
        if(cache->angle!=(a>>8)) {
            for(unsigned i=0;i<176;++i) {
                Write16(cache->coefficients[0],2*i,uint16_t(Q15(scale[i],c)));
                Write16(cache->coefficients[1],2*i,uint16_t(Q15(scale[i],s)));
                Write16(cache->coefficients[2],2*i,uint16_t(Q15(scale[i],-s)));
            }
            cache->angle=a>>8;
        }
        // Always rewrite every output byte, even if the guest modified RAM.
        memcpy(r+0xf0,cache->coefficients[0],352);
        memcpy(r+0x250,cache->coefficients[1],352);
        memcpy(r+0x3b0,cache->coefficients[2],352);
        memcpy(r+0x510,cache->coefficients[0],352);
        return;
    }
    for(unsigned i=0;i<176;++i) {
        const int32_t u=Q15(scale[i],c), v=Q15(scale[i],s);
        Write16(r,0xf0+2*i,uint16_t(u)); Write16(r,0x510+2*i,uint16_t(u));
        Write16(r,0x250+2*i,uint16_t(v)); Write16(r,0x3b0+2*i,uint16_t(Q15(scale[i],-s)));
    }
}
inline void Heading(uint8_t *r, int32_t x, int32_t y) {
    // Quantized 32x32 first-quadrant heading lookup. Generated from
    // round(atan2(x,y)*128/pi), with two documented measured exceptions
    // (31,8)=0x35 and (10,9)=0x20; row zero is all zero.
    static const uint8_t angles[1024] = {
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,32,45,51,54,56,57,58,59,59,60,60,61,61,61,61,61,62,62,62,62,62,62,62,62,62,62,62,63,63,63,63,
        0,19,32,40,45,48,51,53,54,55,56,57,57,58,58,59,59,59,59,60,60,60,60,60,61,61,61,61,61,61,61,61,
        0,13,24,32,38,42,45,48,49,51,52,53,54,55,55,56,56,57,57,58,58,58,58,59,59,59,59,59,60,60,60,60,
        0,10,19,26,32,37,40,43,45,47,48,50,51,52,53,53,54,55,55,56,56,56,57,57,57,58,58,58,58,58,59,59,
        0,8,16,22,27,32,36,39,41,43,45,47,48,49,50,51,52,52,53,54,54,54,55,55,56,56,56,57,57,57,57,57,
        0,7,13,19,24,28,32,35,38,40,42,44,45,46,48,48,49,50,51,52,52,53,53,54,54,54,55,55,55,56,56,56,
        0,6,11,16,21,25,29,32,35,37,39,41,42,44,45,46,47,48,49,50,50,51,51,52,52,53,53,54,54,54,55,55,
        0,5,10,15,19,23,26,29,32,34,37,38,40,42,43,44,45,46,47,48,48,49,50,50,51,51,52,52,53,53,53,53,
        0,5,9,13,17,21,24,27,30,32,32,36,38,39,41,42,43,44,45,46,47,48,48,49,49,50,50,51,51,52,52,52,
        0,4,8,12,16,19,22,25,27,30,32,34,36,37,39,40,41,42,43,44,45,46,47,47,48,48,49,50,50,50,51,51,
        0,4,7,11,14,17,20,23,26,28,30,32,34,35,37,38,39,41,42,43,44,44,45,46,46,47,48,48,49,49,50,50,
        0,3,7,10,13,16,19,22,24,26,28,30,32,34,35,37,38,39,40,41,42,43,44,44,45,46,46,47,48,48,48,49,
        0,3,6,9,12,15,18,20,22,25,27,29,30,32,34,35,36,37,39,40,41,41,42,43,44,44,45,46,46,47,47,48,
        0,3,6,9,11,14,16,19,21,23,25,27,29,30,32,33,35,36,37,38,39,40,41,42,42,43,44,45,45,46,46,47,
        0,3,5,8,11,13,16,18,20,22,24,26,27,29,31,32,33,35,36,37,38,39,40,40,41,42,43,43,44,45,45,46,
        0,3,5,8,10,12,15,17,19,21,23,25,26,28,29,31,32,33,34,35,37,37,38,39,40,41,42,42,43,43,44,45,
        0,2,5,7,9,12,14,16,18,20,22,23,25,27,28,29,31,32,33,34,35,36,37,38,39,40,40,41,42,42,43,44,
        0,2,5,7,9,11,13,15,17,19,21,22,24,25,27,28,30,31,32,33,34,35,36,37,38,39,39,40,41,41,42,43,
        0,2,4,6,8,10,12,14,16,18,20,21,23,24,26,27,29,30,31,32,33,34,35,36,37,38,38,39,40,40,41,42,
        0,2,4,6,8,10,12,14,16,17,19,20,22,23,25,26,27,29,30,31,32,33,34,35,36,37,37,38,39,39,40,41,
        0,2,4,6,8,10,11,13,15,16,18,20,21,23,24,25,27,28,29,30,31,32,33,34,35,36,36,37,38,38,39,40,
        0,2,4,6,7,9,11,13,14,16,17,19,20,22,23,24,26,27,28,29,30,31,32,33,34,35,35,36,37,38,38,39,
        0,2,4,5,7,9,10,12,14,15,17,18,20,21,22,24,25,26,27,28,29,30,31,32,33,34,34,35,36,37,37,38,
        0,2,3,5,7,8,10,12,13,15,16,18,19,20,22,23,24,25,26,27,28,29,30,31,32,33,34,34,35,36,37,37,
        0,2,3,5,6,8,10,11,13,14,16,17,18,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,34,35,36,36,
        0,2,3,5,6,8,9,11,12,14,15,16,18,19,20,21,22,24,25,26,27,28,29,30,30,31,32,33,34,34,35,36,
        0,2,3,5,6,7,9,10,12,13,14,16,17,18,19,21,22,23,24,25,26,27,28,29,30,30,31,32,33,33,34,35,
        0,1,3,4,6,7,9,10,11,13,14,15,16,18,19,20,21,22,23,24,25,26,27,28,29,30,30,31,32,33,33,34,
        0,1,3,4,6,7,8,10,11,12,14,15,16,17,18,19,21,22,23,24,25,26,26,27,28,29,30,31,31,32,33,33,
        0,1,3,4,5,7,8,9,11,12,13,14,16,17,18,19,20,21,22,23,24,25,26,27,27,28,29,30,31,31,32,33,
        0,1,3,4,5,7,8,9,10,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,28,29,30,31,31,32,
    };
    // The chip stores the signs separately, reduces both magnitudes,
    // and only then exchanges the axes for odd quadrants.
    const uint16_t q=uint16_t((x<0 ? 0x8000 : 0) |
                            ((x<0)!=(y<0) ? 0x4000 : 0));
    unsigned a=unsigned(x<0 ? -x:x), b=unsigned(y<0 ? -y:y);
    while(a>31 || b>31) {
        if(a>1) a/=2;
        if(b>1) b/=2;
    }
    uint16_t theta;
    if(!a && (q&0x4000)) {
        theta=y<0 ? 0 : 0x8000;
    } else {
        if(q&0x4000) { const unsigned tmp=a; a=b; b=tmp; }
        const unsigned angle=(!b && a) ? 64 : angles[32*b+a];
        theta=uint16_t(((0x80u+angle)<<8)^q);
    }
    Write16(r,6,uint16_t(y));
    Write16(r,0,uint16_t(a)); Write16(r,2,uint16_t(b));
    Write16(r,4,q); Write16(r,0x10,theta);
}
inline uint16_t AbsWord(int32_t x) { return uint16_t(x<0 ? -x : x); }
inline uint32_t Read32(const uint8_t *r,unsigned a) {
    return uint32_t(Read16(r,a)) | (uint32_t(Read16(r,a+2))<<16);
}
inline int32_t FloorShift(int32_t x, unsigned bits) {
    const int32_t div=1<<bits;
    return x>=0 ? x/div : -int32_t((uint32_t(-x)+unsigned(div-1))/unsigned(div));
}
inline void Distance(uint8_t *r,int32_t x,int32_t y) {
    // The actual firmware sorts the absolute 16-bit components and
    // approximates the norm as (15736*max + 6518*min)/16384, rounded.
    // Preserve 16-bit abs wrap and the signed multiplier's -32768 edge.
    uint16_t a=AbsWord(x),b=AbsWord(y);
    if(b>a) { const uint16_t t=a; a=b; b=t; }
    Write16(r,0,a); Write16(r,2,b);
    const uint32_t sum=uint32_t(Signed16(a)*0x3d78) +
                       uint32_t(Signed16(b)*0x1976);
    Write16(r,0x10,uint16_t((sum*4u+0x8000u)>>16));
}
inline void Driver(uint8_t *r) {
    // Command 05 from the measured NEC instruction-level trace.
    // Positions are 16.16 and wrap to the chip's 13-bit world.
    const uint16_t dx=uint16_t(Read16(r,0xc0)-Read16(r,0xc6));
    const uint16_t dy=uint16_t(Read16(r,0xc2)-Read16(r,0xca));
    Write16(r,0xd0,dx); Write16(r,0xd2,dy);
    Heading(r,Signed16(dx),Signed16(dy));
    uint16_t angle=Read16(r,0xcc);
    const uint16_t err=uint16_t(Read16(r,0x10)-angle);
    Write16(r,0xce,err);
    if(err & 0xff00)
        angle=uint16_t(angle+((err&0x8000) ? -640 : 640));
    Write16(r,0xcc,angle);

    // Turning sharply decelerates; otherwise accelerate up to max speed.
    const uint16_t loss=uint16_t(FloorShift(Signed16(AbsWord(Signed16(err))),4));
    unsigned speed=Read16(r,0xd4);
    if(loss>=256) speed=speed>=loss ? speed-loss : 0;
    else {
        speed+=Read16(r,0xd6);
        if(speed>65535) speed=65535;
        const unsigned cap=Read16(r,0xd8);
        if(speed>cap) speed=cap;
    }
    Write16(r,0xd4,uint16_t(speed));
    const uint32_t mx=Multiply(FloorShift(Sin(angle),5),int32_t(speed>>8));
    const uint32_t my=Multiply(FloorShift(Cos(angle),5),int32_t(speed>>8));
    Write32(r,0,mx); Write32(r,4,my);
    Write32(r,0xc4,(Read32(r,0xc4)-mx)&0x1fffffffu);
    Write32(r,0xc8,(Read32(r,0xc8)-my)&0x1fffffffu);

    // Waypoint transition. Orientation in DA chooses the narrow axis;
    // the next Y word's top bit chooses orientation for the new waypoint.
    const bool vertical=(Read16(r,0xda)&0x8000)!=0;
    if(AbsWord(Signed16(dx)) < (vertical ? 8 : 128) &&
       AbsWord(Signed16(dy)) < (vertical ? 128 : 8)) {
        const uint16_t nextY=Read16(r,0xe0);
        Write16(r,0xc0,Read16(r,0xde));
        Write16(r,0xc2,nextY&0x0fff);
        Write16(r,0xda,(nextY&0x8000)?0xffff:0);
        Write16(r,0xdc,Read16(r,0xdc)|8);
    }
}

inline bool Execute(uint8_t *r, RasterCache *cache=nullptr) {
    const int32_t x=Signed16(Read16(r,0)), y=Signed16(Read16(r,2));
    switch(r[Command]) {
    case 0x01: Heading(r,x,y); break;
    case 0x02: {
        // Firmware accepts 2..15 unsigned ranking keys, and writes
        // the pass counter to scratch word zero even for invalid counts.
        const unsigned n=Read16(r,0x24);
        Write16(r,0,uint16_t(n));
        if(n<2 || n>=16) break;
        for(unsigned i=1;i<n;++i) {
            const uint16_t p=Read16(r,0x40+2*i), d=Read16(r,0x80+2*i);
            unsigned j=i;
            while(j && Read16(r,0x40+2*(j-1)) < p) {
                Write16(r,0x40+2*j,Read16(r,0x40+2*(j-1)));
                Write16(r,0x80+2*j,Read16(r,0x80+2*(j-1)));
                --j;
            }
            Write16(r,0x40+2*j,p); Write16(r,0x80+2*j,d);
        }
        Write16(r,0,0);
        break;
    }
    case 0x03: {
        const int32_t m=Signed16(Read16(r,4));
        Write32(r,0x10,Multiply(x,m)); Write32(r,0x14,Multiply(y,m)); break;
    }
    case 0x04: Distance(r,x,y); break;
    case 0x05: Driver(r); break;
    case 0x06: Write32(r,0x10,Multiply(x,y)); break;
    case 0x07: Raster(r,Read16(r,0),cache); break;
    case 0x08: {
        const uint16_t a=Read16(r,4);
        const int32_t s=Sin(a), c=Cos(a);
        Write16(r,0x10,uint16_t(Q15(y,s)+Q15(x,c)));
        Write16(r,0x12,uint16_t(Q15(y,c)-Q15(x,s))); break;
    }
    default: return false; // No invented output for unidentified commands.
    }
    return true;
}
// All guest-visible state lives in the battery-backed chip RAM. The HLE
// completes synchronously, so no host timing state enters savestates.
inline bool Write(uint8_t *r, unsigned address, uint8_t value, RasterCache *cache=nullptr) {
    const unsigned a=address & (RamBytes-1);
    r[a]=value;
    if(a!=Status || !(value & 0x80)) return true;
    const bool supported=Execute(r,cache);
    if(supported) { r[Command]=0; r[Status]=0; }
    else r[Status] &= 0x7f;
    return supported;
}
}
#endif
