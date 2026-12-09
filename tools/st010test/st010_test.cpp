#include "snst010.h"
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace SNST010;
static void Cmd(uint8_t *r,uint8_t op) {
    assert(Write(r,0x20,op));
    assert(Write(r,0x21,0x80));
    assert(r[0x20]==0 && r[0x21]==0);
}
struct Word { unsigned address; uint16_t value; };
struct Vector { uint8_t op; Word words[33]; uint64_t hash; };
static const Vector vectors[] = {
#include "firmware_vectors.inc"
};
static void CheckFirmwareVectors() {
    unsigned i=0;
    for(const auto &v : vectors) {
        uint8_t r[RamBytes]={};
        // Padded entries have address/value zero; apply in reverse so
        // padding never overwrites an explicit input at address zero.
        for(unsigned j=33;j>0;--j)
            Write16(r,v.words[j-1].address,v.words[j-1].value);
        Cmd(r,v.op);
        uint64_t h=0xcbf29ce484222325ULL;
        for(uint8_t b : r) h=(h^b)*0x100000001b3ULL;
        if(h!=v.hash) fprintf(stderr,"ST010 firmware vector %u op %02x mismatch\n",i,v.op);
        assert(h==v.hash);
        ++i;
    }
    printf("ST010 firmware oracle: %u full-RAM vectors passed\n",i);
}
int main() {
    CheckFirmwareVectors();
    RasterCache cache;
    uint8_t plain[RamBytes]={}, cached[RamBytes]={};
    for(unsigned a=0;a<256;++a) {
        for(unsigned repeat=0;repeat<3;++repeat) {
            // Low bits vary and guest writes clobber tables before each command.
            memset(plain,0x5a,sizeof plain);memset(cached,0x5a,sizeof cached);
            Write16(plain,0,uint16_t((a<<8)|repeat));Write16(cached,0,uint16_t((a<<8)|repeat));
            plain[Command]=cached[Command]=7;
            assert(Write(plain,Status,0x80));
            assert(Write(cached,Status,0x80,&cache));
            assert(memcmp(plain,cached,sizeof plain)==0);
        }
    }
    puts("ST010 raster cache: all 256 angles, cache hits and guest overwrite PASS");
    uint8_t r[RamBytes]={};
    Write16(r,0,0x8000); Write16(r,2,0x8000);
    Cmd(r,6); assert(Read32(r,0x10)==0x80000000u);
    Write16(r,0,0xfffd); Write16(r,2,7);
    Cmd(r,6); assert(Read32(r,0x10)==uint32_t(-42));
    Write16(r,4,4); Cmd(r,3);
    assert(Read32(r,0x10)==uint32_t(-24) && Read32(r,0x14)==56);
    Write16(r,0x24,4);
    const uint16_t positions[]={3,5,5,1};
    for(unsigned i=0;i<4;++i) {
        Write16(r,0x40+i*2,positions[i]); Write16(r,0x80+i*2,i);
    }
    Cmd(r,2);
    assert(Read16(r,0x40)==5 && Read16(r,0x80)==1 && Read16(r,0x82)==2 && Read16(r,0x84)==0);
    // Out-of-bounds count cannot overwrite unrelated chip RAM.
    Write16(r,0x24,0xffff); r[0xc0]=0x77; Cmd(r,2); assert(r[0xc0]==0x77);
    Write16(r,0,10); Write16(r,2,9); Cmd(r,1);
    assert(Read16(r,0x10)==0xa000 && Read16(r,6)==9);
    Write16(r,0,-32768); Write16(r,2,-32768); Cmd(r,1);
    assert(Read16(r,0)==16 && Read16(r,2)==16 && Read16(r,4)==0x8000);
    Write16(r,0,0); Cmd(r,7);
    assert(Read16(r,0xf0)==895 && Read16(r,0x510)==895 && Read16(r,0x250)==0);
    assert(Read16(r,0xf0+350)==42 && Read16(r,0x510+350)==42);
    Write16(r,0,0x4000); Cmd(r,7);
    assert(Read16(r,0xf0)==0 && Read16(r,0x250)==895 && Read16(r,0x3b0)==uint16_t(~895));
    Write16(r,0,100); Write16(r,2,0); Write16(r,4,0x4000); Cmd(r,8);
    assert(Read16(r,0x10)==0 && Read16(r,0x12)==uint16_t(-99));
    assert(Sin(0xe300)==-0x539a && Sin(0xee00)==-0x36b9 && Sin(0x8300)==-0x096b);
    // Unsupported op leaves output intact, reports failure and clears busy.
    assert(Write(r,0x20,9)); assert(!Write(r,0x21,0x83));
    assert(r[0x21]==3 && Read16(r,0x12)==uint16_t(-99));
    assert(Write(r,0x7fff,0x42) && r[0xfff]==0x42);
    puts("ST010 HLE command, bounds, fixed point and handshake tests passed");
}
