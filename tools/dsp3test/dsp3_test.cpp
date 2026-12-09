#include "sndsp3.h"
#include <cassert>
#include <cstdio>
#include <vector>
int main(){
    SNDSP3 c;
    auto w=[&](unsigned v){c.WriteData(0,uint8_t(v));};
    auto ww=[&](unsigned v){w(v);assert((c.ReadStatus(0)&0x10)!=0);w(v>>8);};
    auto r=[&](){return unsigned(c.ReadData(0));};
    auto rr=[&](){unsigned a=r();assert(c.ReadStatus(0)&0x10);return a|(r()<<8);};
    auto idle=[&](){assert(c.ReadStatus(0)==0x84);};
    idle();w(0x2f);ww(0);assert(rr()==0x0300);idle();
    w(0x0f);ww(0);assert(rr()==0);idle();
    w(6);ww(0x0808);idle();
    w(3);ww(0x0305);assert(rr()==29);idle();
    w(0x3e);ww(0x0202);assert(rr()==18);idle();
    w(7);w(0);ww(0);assert(rr()==0x0700&&rr()==56);idle();
    w(0x18);ww(2);
    for(unsigned i=0;i<8;++i)w(1u<<i);
    for(unsigned i=0;i<8;++i)assert(r()==(0x80u>>i));
    for(unsigned i=0;i<8;++i)w(255);
    for(unsigned i=0;i<8;++i)assert(r()==255);
    idle();
    // Two literal symbols from measured firmware vectors.
    w(0x38);ww(2);ww(2);assert(c.ReadStatus(0)==0xc0);
    ww(0x0828);assert(c.ReadStatus(0)==0xc0);
    w(1);assert(c.ReadStatus(0)==0xd0);
    std::vector<uint8_t> snapshot(SNDSP3::StateBytes);
    assert(c.SaveState(snapshot.data(),snapshot.size()));
    w(0);assert(c.ReadStatus(0)==0x80&&rr()==0x41&&rr()==0x42);idle();
    assert(c.RestoreState(snapshot.data(),snapshot.size()));w(0);
    assert(rr()==0x41&&rr()==0x42);idle();
    // LZ symbol and both displacement sizes. Interleave I/O as requested.
    w(0x38);ww(2);ww(2);ww(0x2008);ww(0);
    assert(rr()==0x8002&&c.ReadStatus(0)==0xc0);
    ww(0xe4c4);assert(rr()==0x39&&rr()==0x8003);
    ww(0x8c00);assert(rr()==0x123);idle();
    w(0x1f);ww(0);
    uint32_t hash=2166136261u;
    for(unsigned i=0;i<1024;++i){unsigned v=rr();hash=(hash^(v&255))*16777619u;hash=(hash^(v>>8))*16777619u;}
    assert(hash==0xc460f315u);idle();
    // Coordinate-list protocol: accepted coordinates followed by metadata,
    // rejected coordinates report USF1 and a wrapped horizontal coordinate.
    w(0x10);ww(0);ww(0);ww(0);ww(0x8000);idle();
    w(2);ww(0);ww(0);ww(0);ww(0x10);ww(0x20);
    assert(c.ReadStatus(0)==0x80&&rr()==1&&rr()==0x10&&rr()==0x20);
    ww(0);ww(0x8000);idle();
    w(2);ww(0);ww(0);ww(0);ww(0x300);
    assert(c.ReadStatus(0)==0xc0);ww(0);
    assert(c.ReadStatus(0)==0xc0&&rr()==0x8001);
    assert(c.SaveState(snapshot.data(),snapshot.size()));
    assert(rr()==0xff00&&rr()==0x8000);idle();
    assert(c.RestoreState(snapshot.data(),snapshot.size()));
    assert(rr()==0xff00&&rr()==0x8000);idle();
    // Original firmware trace, 16x16 board, odd-column origin, radius 3.
    // Verify both complete streams and a restore in the middle of a cell.
    c.Reset();w(6);ww(0x1010);w(0x3e);ww(0x0505);assert(rr()==0x55);idle();
    w(0x1e);ww(0x0300);
    uint32_t inputHash=2166136261u,outputHash=2166136261u;
    auto add=[](uint32_t &h,unsigned b){h=(h^b)*16777619u;};
    for(unsigned i=0;i<36;++i){
        unsigned idx=rr();assert(c.ReadStatus(0)==0x84);
        add(inputHash,idx&255);add(inputHash,idx>>8);
        w(0);if(i==17){assert(c.SaveState(snapshot.data(),snapshot.size()));c.Reset();assert(c.RestoreState(snapshot.data(),snapshot.size()));}
        w(1);
    }
    assert(rr()==0xffff&&c.ReadStatus(0)==0xc0&&inputHash==0xd7136bc1u);
    ww(0x0300);
    for(unsigned i=0;i<36;++i){
        unsigned idx=rr();assert(c.ReadStatus(0)==0x84);
        add(outputHash,idx&255);add(outputHash,idx>>8);
        unsigned weight=r();add(outputHash,weight);assert(weight>=1&&weight<=3);
    }
    assert(rr()==0xffff&&outputHash==0x3fc872e5u);idle();
    // Invalid inputs and unknown commands fail boundedly instead of
    // pretending to have calculated a map or indexing beyond chip RAM.
    w(0x38);ww(513);idle();uint8_t op;
    assert(c.ConsumeUnsupported(op)&&op==0x38);
    w(0x1e);ww(0xff00);idle();assert(c.ConsumeUnsupported(op)&&op==0x1e);
    assert(c.SaveState(snapshot.data(),snapshot.size()));snapshot[0]^=1;
    assert(!c.RestoreState(snapshot.data(),snapshot.size()));
    puts("DSP-3 HLE: geometry, bitmap, streaming literal/LZ, pathfinding, status, data table and savestate PASS");
}
