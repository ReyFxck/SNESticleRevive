/* Synthetic firmware unit tests: no commercial ROM or chip dump required. */
#include "sndsp4.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void put(Uint8 *fw, unsigned pc, Uint32 op)
{
    for (unsigned i=0;i<3;++i) fw[pc*3+i] = Uint8(op>>(8*i));
}
static Uint32 ld(Uint16 value, unsigned dst) { return 0xc00000u | (Uint32(value)<<6) | dst; }
static Uint32 jp(unsigned branch, unsigned pc) { return 0x800000u | (branch<<13) | (pc<<2); }
static Uint16 word(SNDSP4 &d)
{
    Uint16 lo = d.ReadData(0);
    assert(d.ReadStatus(0)&0x10);
    Uint16 hi = d.ReadData(0);
    assert(!(d.ReadStatus(0)&0x90));
    return lo | (hi<<8);
}
static void echo()
{
    Uint8 fw[SNDSP4::FirmwareBytes] = {};
    SNDSP4 d;
    assert(!d.LoadFirmware(fw,sizeof(fw)));
    assert(!SNDSP4::IsKnownFirmware(fw,sizeof(fw)));
    put(fw,0,ld(0,6));
    put(fw,1,jp(0xbe,1));
    put(fw,2,0x81); // MOV DR,A
    put(fw,3,0x16); // MOV A,DR
    put(fw,4,jp(0xbe,4));
    put(fw,5,jp(0x100,0));
    assert(!d.LoadFirmware(fw,sizeof(fw)-1));
    assert(d.LoadFirmware(fw,sizeof(fw)));
    assert(!d.ReadStatus(0));
    d.RunMasterCycles(2);
    assert(!d.ReadStatus(0)); // no full instruction yet
    d.RunMasterCycles(1);
    assert(d.ReadStatus(0)==0x80);
    d.RunMasterCycles(1364);
    assert(d.IdleInstructions()>400);
    for (unsigned i=0;i<256;++i) {
        Uint16 v = Uint16(i*257u);
        d.WriteData(0,Uint8(v));
        assert(d.ReadStatus(0)==0x90);
        d.RunMasterCycles(100);
        assert(d.ReadStatus(0)==0x90);
        d.WriteData(0,Uint8(v>>8));
        assert(d.ReadStatus(0)==0);
        d.RunMasterCycles(100);
        assert(d.ReadStatus(0)==0x80);
        assert(word(d)==v);
        d.RunMasterCycles(100);
        assert(d.ReadStatus(0)==0x80);
    }
    d.UnloadFirmware();
    assert(!d.HasFirmware() && d.ReadData(0)==0xff);
}
static void alu()
{
    Uint8 fw[SNDSP4::FirmwareBytes] = {};
    SNDSP4 d;
    put(fw,0,ld(0xfff0,4)); // DP masks to f0
    put(fw,1,ld(0x1234,15)); // RAM[f0]
    put(fw,2,0x2f1); // RAM[f0] to A; DP high XOR 1
    put(fw,3,ld(0x7fff,5)); // RP masks to 3ff
    fw[SNDSP4::ProgramBytes+2046] = 0x78;
    fw[SNDSP4::ProgramBytes+2047] = 0x56;
    put(fw,4,0x65); // MOV ROM[RP], RP (wrap)
    put(fw,5,ld(0x8000,10)); // K -32768
    put(fw,6,ld(1,13)); // L 1 => M=-1, N=0
    put(fw,7,0x250000); // A += M
    put(fw,8,0x16); // output 1233
    put(fw,9,jp(0xbe,9));
    put(fw,10,jp(0x140,20)); // call
    put(fw,11,ld(0x0400,7)); // set 8 bit DR
    put(fw,12,0x16);
    put(fw,13,jp(0xbe,13));
    put(fw,14,jp(0x100,14));
    put(fw,20,ld(0x00ab,1));
    put(fw,21,0x400000); // RT
    assert(d.LoadFirmware(fw,sizeof(fw)));
    d.RunMasterCycles(200);
    assert(word(d)==0x1233);
    d.RunMasterCycles(200);
    assert(d.ReadStatus(0)==0x84);
    assert(d.ReadData(0)==0xab);
    assert(d.ReadStatus(0)==0x04);
}
static void clocks()
{
    Uint8 fw[SNDSP4::FirmwareBytes]={};
    put(fw,0,jp(0x100,0));
    for (int pal=0;pal<2;++pal) {
        SNDSP4 a,b;
        assert(a.LoadFirmware(fw,sizeof(fw))&&b.LoadFirmware(fw,sizeof(fw)));
        a.SetPAL(pal); b.SetPAL(pal);
        const unsigned clocks=357366;
        a.RunMasterCycles(clocks);
        unsigned left=clocks;
        while(left) { unsigned n=left>17?17:left; b.RunMasterCycles(n); left-=n; }
        const Uint32 expected=Uint32((Uint64(clocks)*7600000u)/(pal?21281370u:21477272u));
        assert(a.Instructions()+a.IdleInstructions()==expected);
        assert(b.Instructions()+b.IdleInstructions()==expected);
    }
}
static void waitReady(SNDSP4 &d)
{
    for (unsigned n=0;n<200000;++n) {
        if (d.ReadStatus(0)&0x80) return;
        d.RunMasterCycles(3);
    }
    fprintf(stderr,"DSP-4 RQM timed out, status=%02x\n",d.ReadStatus(0));
    assert(false);
}
static void sendWord(SNDSP4 &d, Uint16 v)
{
    waitReady(d);
    assert(!(d.ReadStatus(0)&0x04));
    d.WriteData(0,Uint8(v));
    d.RunMasterCycles(8);
    d.WriteData(0,Uint8(v>>8));
    d.RunMasterCycles(128);
}
static Uint16 recvWord(SNDSP4 &d)
{
    waitReady(d);
    Uint16 lo=d.ReadData(0);
    d.RunMasterCycles(8);
    Uint16 hi=d.ReadData(0);
    d.RunMasterCycles(128);
    return lo | (hi<<8);
}
static void firmwareSmoke(const char *path)
{
    Uint8 fw[SNDSP4::FirmwareBytes];
    FILE *f=fopen(path,"rb");
    assert(f && fread(fw,1,sizeof(fw),f)==sizeof(fw) && fgetc(f)==EOF);
    fclose(f);
    assert(SNDSP4::IsKnownFirmware(fw,sizeof(fw)));
    SNDSP4 d;
    assert(d.LoadFirmware(fw,sizeof(fw)));
    // Allow realistic CPU instruction spacing; RQM can be set while
    // firmware is executing the intermediate DR->ALU setup sequence.
    sendWord(d,0x0014);
    assert(recvWord(d)==0x0400);
    assert(recvWord(d)==0xffff);
    const Int32 pairs[][2]={{2,3},{300,-17},{-16384,-2},{32767,32767},{0,32767}};
    for (unsigned n=0;n<sizeof(pairs)/sizeof(pairs[0]);++n) {
        sendWord(d,0x0000);
        sendWord(d,Uint16(pairs[n][0]));
        sendWord(d,Uint16(pairs[n][1]));
        Uint32 lo=recvWord(d), hi=recvWord(d);
        Uint32 expected=Uint32(pairs[n][0]*pairs[n][1]);
        if ((lo|(hi<<16))!=expected) {
            fprintf(stderr,"DSP-4 multiply case %u got %08x expected %08x\n",n,lo|(hi<<16),expected);
            assert(false);
        }
    }
    puts("DSP-4 canonical firmware commands 0014 and 0000: PASS (version, terminator, 5 signed products)");
}
int main(int argc,char **argv)
{
    echo(); alu(); clocks();
    if (argc>1) firmwareSmoke(argv[1]);
    puts("DSP-4: synthetic handshake, ALU, multiplier, stack, timing PASS");
}
