/* Original one-voice PCM fixture for the optional libgme comparison.
   No sound data or ROM from an existing game is used. */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "types.h"
#include "mixbuffer.h"
#include "snspcdsp.h"
#include "snspcmix.h"

class EnvelopePCM : public CMixBuffer {
public:
    void GetFormat(Uint32 *r,Uint32 *b,Uint32 *c) override { *r=32000; *b=16; *c=2; }
    Int32 GetOutputSamples() override { return 4096; }
    void OutputSamplesStereo(Int16 *l,Int16 *r,Int32 n) override {
        for (Int32 i=0;i<n;++i) {
            // Explicit little-endian output for the Python reference tool.
            const Uint16 a=(Uint16)l[i], b=(Uint16)r[i];
            const Uint8 bytes[]={Uint8(a),Uint8(a>>8),Uint8(b),Uint8(b>>8)};
            fwrite(bytes,1,sizeof(bytes),stdout);
        }
    }
};
int main(int argc,char **argv)
{
    if (argc!=2) return 1;
    const unsigned attack=(unsigned)atoi(argv[1]);
    if (attack>15) return 1;
    Uint8 ram[65536]={};
    SNSpcDsp dsp{};
    SNSpcDspMixFull mix{};
    dsp.SetMem(ram); dsp.SetMixer(0,&mix); mix.SetDsp(&dsp);
    dsp.Reset(); mix.Reset();
    // One looping, filter-zero BRR square wave.
    const Uint8 brr[]={0xa3,0x77,0x77,0x77,0x77,0x99,0x99,0x99,0x99};
    memcpy(ram+0x210,brr,sizeof(brr));
    ram[0x200]=ram[0x202]=0x10;
    ram[0x201]=ram[0x203]=2;
    const unsigned regs[][2]={
        {0x6c,0x20},{0x0c,127},{0x1c,127},{0x5d,2},
        {0,127},{1,127},{2,0},{3,0x10},{4,0},
        {5,0x80|attack},{6,0xe0},{0x4c,1}
    };
    for (const auto &p:regs) dsp.Write8(p[0],p[1]);
    EnvelopePCM capture;
    mix.Mix(&capture);
}
