#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "audrate.h"

static void check_clock(void)
{
    AudRateClock c;
    AudRateClockReset(&c);
    uint32_t f=0, v=0, rate;
    for (int i=0;i<120;++i) {
        rate=AudRateClockObserve(&c,f++,v++,60,60);
        assert(rate==AUD_RATE_ONE);
    }
    for (int i=0;i<120;++i) {
        rate=AudRateClockObserve(&c,f++,v,60,60); v+=2;
        assert(rate>=AUD_RATE_MIN&&rate<=AUD_RATE_ONE);
    }
    assert(rate>=AUD_RATE_MIN && rate<=AUD_RATE_MIN+1);
    for (int i=0;i<120;++i) {
        rate=AudRateClockObserve(&c,f++,v++,60,60);
    }
    assert(rate==AUD_RATE_ONE);
    /* NTSC 60 Hz host with a 50 Hz guest: one display hold per six. */
    AudRateClockReset(&c); f=v=0;
    for (int i=0;i<600;++i) {
        rate=AudRateClockObserve(&c,f,v++,50,60);
        if (i%6!=5) ++f;
        assert(rate==AUD_RATE_ONE);
    }
    /* A load/menu gap and counter wrap cannot become a slow-motion request. */
    assert(AudRateClockObserve(&c,0,3,60,60)==AUD_RATE_ONE);
    AudRateClockReset(&c);
    assert(AudRateClockObserve(&c,UINT32_MAX,UINT32_MAX,60,60)==AUD_RATE_ONE);
    assert(AudRateClockObserve(&c,0,0,60,60)==AUD_RATE_ONE);
    assert(AudRateClockObserve(&c,1,1,60,60)==AUD_RATE_ONE);
    assert(AudRateClockObserve(&c,2,99,60,60)==AUD_RATE_ONE);
}

static void check_attack(void)
{
    AudRateClock c;
    AudRateClockReset(&c);
    uint32_t f=0, v=0;
    for (unsigned i=0;i<12;++i)
        assert(AudRateClockObserve(&c,f++,v++,60,60)==AUD_RATE_ONE);
    // One missed blank still uses the ordinary smoothed estimate.
    v++;
    uint32_t rate=AudRateClockObserve(&c,f++,v++,60,60);
    assert(c.slow_streak==1 && rate>AUD_RATE_MIN+4096);
    rate=AudRateClockObserve(&c,f++,v++,60,60);
    assert(c.slow_streak==0 && rate>AUD_RATE_MIN+4096);
    // A sustained 30 FPS transition now replenishes PCM quickly, not
    // only after the six-entry estimator has forgotten the old scene.
    AudRateClockReset(&c); f=v=0;
    for (unsigned i=0;i<12;++i)
        assert(AudRateClockObserve(&c,f++,v++,60,60)==AUD_RATE_ONE);
    v++;
    rate=AudRateClockObserve(&c,f++,v,60,60);
    assert(c.slow_streak==1 && rate>AUD_RATE_MIN+4096);
    v+=2;
    rate=AudRateClockObserve(&c,f++,v,60,60);
    assert(c.slow_streak==2 && rate<=AUD_RATE_MIN+4096);
    v+=2;
    rate=AudRateClockObserve(&c,f++,v,60,60);
    assert(rate<=AUD_RATE_MIN+1024);
    for (unsigned i=0;i<120;++i) {
        v++;
        rate=AudRateClockObserve(&c,f++,v,60,60);
    }
    assert(rate==AUD_RATE_ONE && !c.slow_streak);
    // Mixed 1/2/2 pacing must follow 36 FPS, not lock to 30 FPS and
    // manufacture a surplus that fills the asynchronous EE queue.
    AudRateClockReset(&c); f=v=0;
    rate=AudRateClockObserve(&c,f,v,60,60);
    for (unsigned i=0;i<120;++i) {
        f++; v+=(i%3==2)?1u:2u;
        rate=AudRateClockObserve(&c,f,v,60,60);
        if (i>12) {
            assert(c.attack_budget==0);
            assert(rate>=19658 && rate<=19662);
        }
    }
    // Region conversion cannot activate the same-region attack.
    AudRateClockReset(&c);
    for (unsigned i=0;i<25;++i) {
        (void)AudRateClockObserve(&c,i,2*i,50,60);
        assert(!c.slow_streak);
    }
}
static void check_reserve(void)
{
    for (uint32_t rate=AUD_RATE_MIN; rate<=AUD_RATE_ONE; rate+=256) {
        assert(AudRateWithReserve(rate,2048)==rate);
        uint32_t last = rate;
        for (uint32_t queued=2048; queued<=8192; queued+=32) {
            uint32_t step=AudRateWithReserve(rate,queued);
            assert(step>=last && step<=AUD_RATE_ONE && step<=rate+4096);
            last=step;
        }
    }
    // A sustained 30 FPS workload initially has 6000 EE frames queued.
    // Host consumes 1600 per guest frame; no source PCM is dropped.
    uint32_t queued=6000;
    for (unsigned i=0;i<120;++i) {
        uint32_t rate=AudRateWithReserve(AUD_RATE_MIN,queued);
        uint32_t expanded=800u*AUD_RATE_ONE/rate;
        assert(expanded>=800 && expanded<=1600);
        queued=queued+expanded-1600;
        assert(queued>=2000);
    }
    assert(queued<2100);
    assert(AudRateWithReserve(AUD_RATE_ONE,8192)==AUD_RATE_ONE);
}

static void check_pcm(void)
{
    enum {N=4096};
    int16_t l[N],r[N], ol[N*2+2],orr[N*2+2],split_l[N*2+2],split_r[N*2+2];
    AudRatePCM a,b;
    for(unsigned i=0;i<N;++i) {
        l[i]=(int16_t)(i*31337u); r[i]=(int16_t)(~(uint16_t)l[i]);
    }
    for(uint32_t rate=AUD_RATE_MIN;rate<=AUD_RATE_ONE;rate+=512) {
        AudRatePCMReset(&a);AudRatePCMReset(&b);
        ol[N*2]=orr[N*2]=1234;
        uint32_t out=AudRatePCMExpand(&a,rate,l,r,N,ol,orr);
        assert(out>=N&&out<=N*2);
        assert(ol[N*2]==1234&&orr[N*2]==1234);
        uint32_t n=0;
        for(uint32_t i=0;i<N;) {
            uint32_t chunk=(i%37)+1;
            if(chunk>N-i)chunk=N-i;
            n+=AudRatePCMExpand(&b,rate,l+i,r+i,chunk,split_l+n,split_r+n);
            i+=chunk;
        }
        assert(n==out);
        assert(!memcmp(ol,split_l,n*sizeof(int16_t)));
        assert(!memcmp(orr,split_r,n*sizeof(int16_t)));
        if(rate==AUD_RATE_ONE) {
            assert(out==N);
            assert(!memcmp(ol,l,sizeof(l))&&!memcmp(orr,r,sizeof(r)));
        }
    }
    AudRatePCMReset(&a);
    int16_t minmax_l[]={-32768,32767},minmax_r[]={32767,-32768};
    uint32_t n=AudRatePCMExpand(&a,AUD_RATE_MIN,minmax_l,minmax_r,2,ol,orr);
    assert(n==3&&ol[0]==-32768&&ol[2]==32767&&orr[0]==32767&&orr[2]==-32768);
    assert(ol[1]==-1&&orr[1]==0);
    assert(AudRatePCMExpand(&a,AUD_RATE_ONE,l,r,N,ol,orr)==N);
    assert(!memcmp(ol,l,sizeof(l))&&!memcmp(orr,r,sizeof(r)));
}

int main(void)
{
    check_clock();check_attack();check_reserve();check_pcm();
    puts("audrate: PASS (60/30/recovery, PAL cadence, fast sustained-lag attack, wrap/reset, Q15 PCM bounds, chunk parity, unity identity)");
    return 0;
}
