#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "audstretch.h"

static double tone(uint32_t rate, int legacy, double hz)
{
    AudStretchPCM s;
    AudRatePCM old;
    AudStretchReset(&s); AudRatePCMReset(&old);
    int16_t l[800], r[800], ol[1601], orr[1601];
    unsigned count=0, crossings=0, frame=0;
    int16_t prev=0;
    double maxdiff=0;
    for (unsigned k=0;k<180;++k) {
        for (unsigned i=0;i<800;++i,++frame) {
            l[i]=(int16_t)(12000*sin(2*3.141592653589793*hz*frame/48000.0));
            r[i]=-l[i];
        }
        uint32_t n=legacy ? AudRatePCMExpand(&old,rate,l,r,800,ol,orr)
                          : AudStretchExpand(&s,rate,l,r,800,ol,orr);
        assert(n>=800 && n<=1600);
        if (!legacy) assert(ol[n-1]==l[799] && orr[n-1]==r[799]);
        for (unsigned i=0;i<n;++i) {
            assert(ol[i]==-orr[i]);
            if (prev<=0 && ol[i]>0) ++crossings;
            double diff=abs(ol[i]-prev);
            if (diff>maxdiff) maxdiff=diff;
            prev=ol[i];
        }
        count+=n;
    }
    double measured=crossings*48000.0/count;
    printf("rate=%u method=%s source=%.1fHz output=%.1fHz samples=%u max-step=%.0f\n",
           rate,legacy?"linear":"overlap",hz,measured,count,maxdiff);
    if (!legacy) {
        assert(fabs(count-144000.0*32768/rate)<2.0);
        assert(maxdiff<4000);
    }
    return measured;
}
/* At half speed a fixed 800-sample repeat can be exactly opposite in
   phase. Check the shortest-period RMS window, not just zero crossings:
   the old 990/1650/2310/2970 Hz cases retained only 45/27/18/14% amplitude. */
static void CheckEnvelope(unsigned hz)
{
    AudStretchPCM s;
    AudStretchReset(&s);
    int16_t l[800],r[800],ol[1600],orr[1600];
    double minimum=1;
    const unsigned period=48000/hz;
    for (unsigned k=0;k<40;++k) {
        for(unsigned i=0;i<800;++i) {
            l[i]=(int16_t)(12000*sin(6.283185307179586*hz*(k*800+i)/48000.0));
            r[i]=-l[i];
        }
        unsigned n=AudStretchExpand(&s,AUD_RATE_MIN,l,r,800,ol,orr);
        assert(n==1600);
        if (k<2) continue;
        for(unsigned i=0;i+period<=n;i+=period/4) {
            double power=0;
            for(unsigned j=0;j<period;++j) power+=(double)ol[i+j]*ol[i+j];
            const double ratio=sqrt(2*power/period)/12000;
            if (ratio<minimum) minimum=ratio;
        }
    }
    printf("phase envelope %uHz: minimum %.3f\n",hz,minimum);
    assert(minimum>0.88);
}

int main(void)
{
    /* DC, actual output length, reset, unity, variable chunk sizes and
       signed sample extrema. Canaries cover the advertised 2*n bound. */
    AudStretchPCM s;
    AudStretchReset(&s);
    int16_t l[1024],r[1024],ol[2049],orr[2049];
    double target=0;
    unsigned sum=0;
    for (unsigned c=0;c<4096;++c) {
        unsigned n=c%1024+1, rate=16384+(c*137u)%16385;
        for (unsigned i=0;i<n;++i) l[i]=32767,r[i]=-32768;
        ol[2*n]=111;orr[2*n]=-222;
        unsigned out=AudStretchExpand(&s,rate,l,r,n,ol,orr);
        assert(out>=n && out<=2*n);
        assert(ol[2*n]==111 && orr[2*n]==-222);
        for (unsigned i=0;i<out;++i) assert(ol[i]==32767 && orr[i]==-32768);
        target+=n*32768.0/rate;sum+=out;
    }
    assert(fabs(sum-target)<1.1);
    for (unsigned i=0;i<1024;++i) l[i]=(int16_t)(i*61u),r[i]=-l[i];
    assert(AudStretchExpand(&s,AUD_RATE_ONE,l,r,1024,ol,orr)==1024);
    assert(memcmp(ol,l,sizeof(l))==0 && memcmp(orr,r,sizeof(r))==0);
    AudStretchReset(&s);
    double old=tone(AUD_RATE_MIN,1,440), good=tone(AUD_RATE_MIN,0,440);
    assert(fabs(good-440)<fabs(old-440)*0.25);
    old=tone(30000,1,440);good=tone(30000,0,440);
    assert(fabs(good-440)<fabs(old-440));
    (void)tone(32000,0,440);
    CheckEnvelope(990); CheckEnvelope(1650); CheckEnvelope(2310); CheckEnvelope(2860); CheckEnvelope(2970);
    puts("audstretch: PASS (4096 count/guard cases, exact DC/normal speed, stereo, tone preservation)");
    return 0;
}
