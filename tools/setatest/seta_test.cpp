#include "fixture.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>

static void TestNEC() {
    SNST011 c; uint8_t ram[SNST011::RamBytes]={};
    const auto firmware=SETATest::NEC();
    assert(!c.Load(firmware.data(),firmware.size()-1));
    assert(c.Load(firmware.data(),firmware.size()));
    assert(c.ReadPort(ram,1)==0x80);
    assert(c.ReadPort(ram,0)==0x34);
    const auto half=c.GetState();
    assert(c.ReadPort(ram,1)==0x90);
    assert(c.ReadPort(ram,0)==0x12);
    assert(c.ReadPort(ram,1)==0x84);
    assert(ram[0x7fe]==0x34&&ram[0x7ff]==0x12);
    assert(c.ReadPort(ram,0)==0xcd);
    assert(c.Restore(half));
    assert(c.ReadPort(ram,0)==0x12);
    auto bad=half;bad.dp=2048;assert(!c.Restore(bad));
    c.Reset();c.Run(ram,20);
    c.WritePort(ram,0,0x78);c.WritePort(ram,0,0x56);
    assert(ram[0x7fe]==0x78&&ram[0x7ff]==0x56);
    assert(!c.Fault());c.Unload();assert(!c.Ready());
}
static void TestARM() {
    SNST018 c;const auto firmware=SETATest::ARM();
    assert(!c.Load(firmware.data(),firmware.size()-1));
    assert(c.Load(firmware.data(),firmware.size()));
    assert(c.ReadPort(0x3804)==0x84);
    c.WritePort(0x3802,0x42);
    assert(c.ReadPort(0x3804)==0x85);
    auto saved=c.GetState();
    assert(c.ReadPort(0x3800)==0x43);
    assert(c.ReadPort(0x3804)==0x84);
    assert(c.Restore(saved)&&c.ReadPort(0x3800)==0x43);
    c.WritePort(0x3802,0xff);
    assert(c.ReadPort(0x3800)==0);
    auto bad=saved;bad.r[15]=1;assert(!c.Restore(bad));
    c.WritePort(0x3804,1);assert(c.ReadPort(0x3804)==0);
    c.WritePort(0x3804,0);assert(c.ReadPort(0x3804)==0x84);
    assert(!c.Fault());
}
static std::vector<uint8_t> ReadFile(const char *path,unsigned size) {
    std::vector<uint8_t> r(size);
    FILE *f=fopen(path,"rb");assert(f);
    assert(fread(r.data(),1,r.size(),f)==r.size()&&fgetc(f)==EOF);
    fclose(f);return r;
}
// Optional tests with user-provided reference firmware, never downloaded by CI.
static void ActualNEC(const char *path) {
    const auto firmware=ReadFile(path,SNST011::FirmwareBytes);
    SNST011 c;uint8_t ram[4096]={};
    assert(c.Load(firmware.data(),firmware.size()));
    c.Run(ram,10000);assert(c.ReadPort(ram,1)==0xc4);
    for(uint8_t cmd:{4,5,6,7,14}) {
        c.WritePort(ram,0,cmd);c.Run(ram,10000);
        assert(c.ReadPort(ram,1)==0xc4&&!c.Fault());
        assert(c.GetState().pc==2);
    }
    c.WritePort(ram,0,1);c.Run(ram,10000);
    assert(c.ReadPort(ram,1)==0xa4);
    for(unsigned i=0;i<128;++i) {
        c.WritePort(ram,0,0);c.Run(ram,10000);
        assert(c.ReadPort(ram,1)==(i==127?0xc4:0xa4));
    }
    assert(!c.Fault());
    puts("ST011 reference firmware: commands 01/04/05/06/07/0E and all 128 board bytes PASS");
}
static void ActualARM(const char *path) {
    const auto firmware=ReadFile(path,SNST018::FirmwareBytes);
    SNST018 c;assert(c.Load(firmware.data(),firmware.size()));
    auto wait=[&](){
        for(unsigned i=0;i<200000&&!c.GetState().outputReady&&!c.Fault();++i)c.Run(64);
        assert(c.GetState().outputReady&&!c.Fault());
    };
    c.Run(1000);
    // F2 verifies the pattern written by F1; do not reset between commands.
    for(uint8_t cmd:{0xf1,0xf2,0xf3,0xf4}) {
        c.WritePort(0x3802,cmd);
        const unsigned count=cmd==0xf3?131072:cmd==0xf4?32768:1;
        for(unsigned i=0;i<count;++i) {
            wait();
            const auto data=c.ReadPort(0x3800);
            assert(data==(count==1?0:firmware[(cmd==0xf4?131072:0)+i]));
        }
        c.Run(1000);
    }
    // Upload an empty synthetic board, following the real bidirectional
    // handshake. This validates transport, not the strength of the AI.
    c.WritePort(0x3802,0xaa);
    wait(); assert(c.ReadPort(0x3800)==0xe0);
    for(unsigned i=0;i<97;++i) {
        c.WritePort(0x3802,0);
        wait(); assert(c.ReadPort(0x3800)==96-i);
    }
    c.Run(1000);
    assert(c.ReadPort(0x3804)==0x84&&!c.Fault());
    puts("ST018 reference firmware: F1/F2 self-test, F3/F4 163840 bytes exact, AA 97-byte board upload PASS");
}
int main(int argc,char **argv) {
    TestNEC();TestARM();puts("ST011/ST018 synthetic host handshake, ports, state and reset PASS");
    if(argc==3){ActualNEC(argv[1]);ActualARM(argv[2]);}
    else assert(argc==1);
}
