// Original synthetic PCM fixtures. No commercial game/audio data.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <algorithm>
#include <climits>
#include "types.h"
#include "mixbuffer.h"
#include "snspcdsp.h"
#include "snspcmix.h"
#include "snspcdefs.h"

extern void _MixEcho(Int16 *, Int32 *, Int16 *, Int32, Int32, Int32);

struct Capture : CMixBuffer {
    int count = 0;
    std::vector<Int16> left, right;
    void GetFormat(Uint32 *r, Uint32 *b, Uint32 *c) override {
        *r=32000; *b=16; *c=2;
    }
    Int32 GetOutputSamples() override { return count; }
    void OutputSamplesStereo(Int16 *l, Int16 *r, Int32 n) override {
        left.insert(left.end(),l,l+n); right.insert(right.end(),r,r+n);
    }
};
struct Fixture {
    Uint8 ram[65536] = {};
    SNSpcDsp dsp;
    SNSpcDspMixFull mix;
    Capture capture;
    Fixture(bool loop) {
        dsp.SetMem(ram); dsp.SetMixer(0,&mix); mix.SetDsp(&dsp);
        dsp.Reset(); mix.Reset();
        ram[0x1001]=ram[0x1003]=0x20;
        ram[0x2000]=loop?0xC3:0xC1;
        memset(ram+0x2001,0x77,8);
        dsp.Write8(SNSPCDSP_REG_DIR,0x10);
        dsp.Write8(SNSPCDSP_REG_VOLL,127); dsp.Write8(SNSPCDSP_REG_VOLR,127);
        dsp.Write8(SNSPCDSP_REG_PITCHHI,0x10); dsp.Write8(SNSPCDSP_REG_GAIN,127);
        dsp.Write8(SNSPCDSP_REG_MVOLL,127); dsp.Write8(SNSPCDSP_REG_MVOLR,127);
        dsp.Write8(SNSPCDSP_REG_FLG,0x20);
        dsp.Write8(SNSPCDSP_REG_KON,1);
    }
    void run(int n) { capture.count=n; mix.Mix(&capture); }
};
static int failures=0;
static void check(bool yes,const char *what) {
    std::printf("%s: %s\n",what,yes?"PASS":"FAIL");
    if(!yes) ++failures;
}
int main() {
    {
        Fixture a(false), b(false);
        a.run(64); b.run(4); b.run(60);
        unsigned mismatches=0;
        for(unsigned i=0;i<a.capture.left.size();++i)
            mismatches += a.capture.left[i]!=b.capture.left[i] ||
                          a.capture.right[i]!=b.capture.right[i];
        std::printf("one-shot chunk-dependent stereo frames: %u / 64\n",mismatches);
        check(mismatches==0,"BRR one-shot independent of output chunk length");
        check(std::abs((int)b.capture.left[9])>100,"BRR final block still audible");
    }
    {
        Fixture a(true); a.run(64); a.capture.left.clear(); a.capture.right.clear();
        const Uint32 tick=20*32*SNSPC_CYCLE-1;
        a.dsp.EnqueueWrite(tick,SNSPCDSP_REG_MVOLL,0);
        a.dsp.EnqueueWrite(tick,SNSPCDSP_REG_MVOLR,0);
        a.run(68);
        auto p=std::find(a.capture.left.begin(),a.capture.left.end(),0);
        unsigned first=(unsigned)(p-a.capture.left.begin());
        std::printf("volume command expected sample 20, actual sample %u\n",first);
        check(first==20 && std::all_of(p,a.capture.left.end(),[](Int16 x){return x==0;}),"DSP command timestamp");
    }
    {
        Fixture a(true);
        a.dsp.Write8(SNSPCDSP_REG_MVOLL,0);
        a.dsp.Write8(SNSPCDSP_REG_MVOLR,0);
        a.dsp.Write8(SNSPCDSP_REG_EVOLL,127); a.dsp.Write8(SNSPCDSP_REG_EVOLR,127);
        a.dsp.Write8(SNSPCDSP_REG_EON,1); a.dsp.Write8(SNSPCDSP_REG_EDL,0);
        a.dsp.Write8(SNSPCDSP_REG_EFB,127); a.dsp.Write8(SNSPCDSP_REG_ECHOFIR0,127);
        a.dsp.Write8(SNSPCDSP_REG_FLG,0);
        a.run(512);
        unsigned negative=0;
        for(unsigned i=20;i<a.capture.left.size();++i) negative+=a.capture.left[i]<0;
        std::printf("positive echo fixture, negative output frames after warmup: %u / 492\n",negative);
        check(negative==0 && a.capture.left.back()>1000,"echo feedback does not wrap into opposite polarity");
    }
    {
        SNSpcDsp queued, sequential;
        queued.Reset(); sequential.Reset();
        unsigned rng=0x12345678, mismatches=0;
        bool admitted=true;
        for(unsigned i=0;i<7000;++i) {
            rng=rng*1664525u+1013904223u;
            Uint8 reg=(rng>>16)&127, value=(rng>>24);
            admitted &= queued.EnqueueWrite(i*63,reg,value)!=0;
            sequential.Write8(reg,value);
            if(i%97==0) for(unsigned j=0;j<128;++j)
                mismatches += queued.ReadQueued8(j)!=sequential.Read8(j);
        }
        for(unsigned j=0;j<128;++j)
            mismatches += queued.ReadQueued8(j)!=sequential.Read8(j);
        check(admitted,"DSP queue fits a worst-case PAL frame");
        check(!mismatches,"non-draining readback matches sequential register effects");
        queued.Sync();
        for(unsigned j=0;j<128;++j)
            mismatches += queued.Read8(j)!=sequential.Read8(j);
        check(!mismatches,"queued writes commit in order");
    }
    {
        Fixture a(true); a.run(128);
        // 0xC BRR range, filter 0, nibble 7 -> 28672 decoded units.
        // Three near-unity gains (127/128) cannot legitimately double it.
        const int peak=*std::max_element(a.capture.left.begin()+32,a.capture.left.end());
        std::printf("near-unity single voice peak: %d (expected 27000..29000)\n",peak);
        check(peak>=27000 && peak<=29000,"DAC master volume is not an extra 2x boost");
    }
    {
        Fixture a(true);
        for(unsigned v=1;v<8;++v) {
            a.dsp.Write8(v*16+SNSPCDSP_REG_VOLL,127);
            a.dsp.Write8(v*16+SNSPCDSP_REG_VOLR,127);
            a.dsp.Write8(v*16+SNSPCDSP_REG_PITCHHI,0x10);
            a.dsp.Write8(v*16+SNSPCDSP_REG_GAIN,127);
        }
        a.dsp.Write8(SNSPCDSP_REG_KON,255);
        a.run(128);
        check(std::all_of(a.capture.left.begin()+32,a.capture.left.end(),
            [](Int16 x){return x>30000;}),"loud positive multivoice DAC cannot overflow negative");
    }
    {
        // Independent wide-integer scalar oracle, including odd lengths
        // and exact output bounds. The compiled PS2 leaf has a separate
        // 2000-case instruction/guard checker in check_ps2_echo.py.
        unsigned rng=0x9e3779b9, mismatches=0;
        for(unsigned n=0;n<=68;++n) for(unsigned trial=0;trial<32;++trial) {
            Int32 main[68]; Int16 echo[68], out[70];
            for(unsigned i=0;i<68;++i) {
                rng=rng*1664525u+1013904223u;
                main[i]=i%3==0?INT_MIN:i%3==1?INT_MAX:(Int32)rng;
                echo[i]=(Int16)(rng>>16);
            }
            std::fill(out,out+70,Int16(1234));
            int mv=(int)(rng&255)-128, ev=(int)((rng>>8)&255)-128;
            _MixEcho(out+1,main,echo,n,mv,ev);
            for(unsigned i=0;i<n;++i) {
                const long long m=std::max(-32768LL,std::min(32767LL,(long long)main[i]>>7));
                const long long mixed=(m*mv+(long long)echo[i]*ev)>>7;
                const Int16 expected=(Int16)std::max(-32768LL,std::min(32767LL,mixed));
                mismatches+=out[i+1]!=expected;
            }
            mismatches+=out[0]!=1234 || out[n+1]!=1234;
        }
        check(!mismatches,"DAC scalar signed extrema and odd-length output guards");
    }
    return failures ? 1 : 0;
}
