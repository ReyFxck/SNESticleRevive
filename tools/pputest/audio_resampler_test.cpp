// Verify the actual stereo PCM stream, independent of caller chunking.
// No target hardware or audio samples are needed.
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <cstdint>
#include "types.h"
#include "audmixbuffer.h"

static std::vector<Int16> outL, outR;
extern "C" int Aud_IsInitialized() { return 1; }
extern "C" void Aud_ServicePending() {}
extern "C" void Aud_Enqueue(short *l, short *r, int n, int)
{
    if (n<0 || n>AUDMIXBUFFER_MAXENQUEUE) std::abort();
    outL.insert(outL.end(),l,l+n); outR.insert(outR.end(),r,r+n);
}
extern "C" void Aud_EnqueueAsync(short *l, short *r, int n)
{
    Aud_Enqueue(l,r,n,0);
}
static uint32_t rng=0x859c3f82u;
static uint32_t Next() { rng^=rng<<13; rng^=rng>>17; rng^=rng<<5; return rng; }
static Int16 Rounded(int32_t v)
{
    int32_t a=(v>=0 ? v+40 : v-40)/81;
    return a>32767 ? 32767 : a< -32768 ? -32768 : Int16(a);
}
static std::vector<Int16> Reference(const std::vector<Int16>& in)
{
    std::vector<Int16> out;
    Int32 hist=0;
    for (size_t i=0; i+3<in.size(); i+=2)
    {
        const Int32 a=in[i], b=in[i+1], c=in[i+2], d=in[i+3];
        out.push_back(Int16(a));
        out.push_back(Rounded(-4*hist+30*a+60*b-5*c));
        out.push_back(Rounded(-5*a+60*b+30*c-4*d));
        hist=b;
    }
    return out;
}
static void Run(unsigned trial, unsigned n, bool mono, bool async, unsigned rate)
{
    std::vector<Int16> a(n), b(n);
    for (unsigned i=0;i<n;++i)
    {
        a[i]=(i&3)==0 ? -32768 : (i&3)==1 ? 32767 : Int16(Next());
        b[i]=mono ? a[i] : Int16(Next());
    }
    outL.clear(); outR.clear();
    AudMixBuffer m(rate,async);
    for (unsigned i=0;i<n;)
    {
        unsigned chunk=trial%7==0 ? 1 : trial%7==1 ? n : Next()%137+1;
        if (chunk>n-i) chunk=n-i;
        if (mono) m.OutputSamplesMono(a.data()+i,chunk);
        else m.OutputSamplesStereo(a.data()+i,b.data()+i,chunk);
        i+=chunk;
        if ((Next()&7)==0) m.Flush();
    }
    m.Flush();
    auto expectedL=rate==32000 ? Reference(a) : a;
    auto expectedR=rate==32000 ? Reference(b) : b;
    if (outL!=expectedL || outR!=expectedR)
    {
        std::fprintf(stderr,"resampler mismatch: trial=%u rate=%u input=%u actual=%zu expected=%zu\n",
                     trial,rate,n,outL.size(),expectedL.size());
        std::abort();
    }
}
int main()
{
    AudMixGameSetVolume(100);
    for (unsigned i=0;i<1024;++i)
        Run(i,i<12 ? i : (i%29==0 ? 16384 : Next()%2048),i&1,i&2,
            i%4==0 ? 48000 : 32000);
    for (unsigned hz : {50u,60u})
    {
        AudMixBuffer m(32000,FALSE); m.SetFrameRate(hz);
        unsigned sum=0;
        for (unsigned i=0;i<hz;++i) sum+=m.GetOutputSamples();
        if (sum!=32000) std::abort();
    }
    std::puts("Stereo resampler: 1024 streams, odd chunks, mono, flush boundaries, frame cadence, PASS");
}
