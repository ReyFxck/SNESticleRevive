#ifndef SNES_AUDSTRETCH_H
#define SNES_AUDSTRETCH_H

#include "audrate.h"

/* Bounded time-domain PCM expansion. Repeat a short region at its original
   sample spacing instead of resampling the entire sound at a lower pitch.
   A shared stereo overlap smooths the splice; search several positions for
   the smallest discontinuity. The packet ends on its original last sample,
   so changing rate cannot reset the waveform phase at a packet boundary.
   No lookahead FIFO, heap allocation or changes to the emulated DSP. */
#define AUD_STRETCH_OVERLAP 64u
typedef struct {
    int16_t l[AUD_STRETCH_OVERLAP], r[AUD_STRETCH_OVERLAP];
    uint32_t count, frac;
} AudStretchPCM;

static inline void AudStretchReset(AudStretchPCM *s)
{ memset(s, 0, sizeof(*s)); }

static inline void AudStretchRemember(AudStretchPCM *s, const int16_t *l,
    const int16_t *r, uint32_t n)
{
    if (n >= AUD_STRETCH_OVERLAP) {
        memcpy(s->l,l+n-AUD_STRETCH_OVERLAP,sizeof(s->l));
        memcpy(s->r,r+n-AUD_STRETCH_OVERLAP,sizeof(s->r));
        s->count=AUD_STRETCH_OVERLAP;
    } else if (n) {
        uint32_t keep=s->count;
        if (keep+n>AUD_STRETCH_OVERLAP) keep=AUD_STRETCH_OVERLAP-n;
        memmove(s->l,s->l+s->count-keep,keep*sizeof(*l));
        memmove(s->r,s->r+s->count-keep,keep*sizeof(*r));
        memcpy(s->l+keep,l,n*sizeof(*l));
        memcpy(s->r+keep,r,n*sizeof(*r));
        s->count=keep+n;
    }
}

static inline int32_t AudStretchSample(const int16_t *p, const int16_t *prev,
                                      uint32_t count, int32_t index)
{
    if (index>=0) return p[index];
    if (index>=-(int32_t)count) return prev[(int32_t)count+index];
    return count ? prev[0] : p[0];
}
static inline uint32_t AudStretchAbs(int32_t x)
{ return (uint32_t)(x<0?-x:x); }

/* Each output packet has n..2*n frames. A fractional count accumulator
   preserves the average duration even under changing Q15 rate commands. */
static inline uint32_t AudStretchExpand(AudStretchPCM *s, uint32_t step,
    const int16_t *l, const int16_t *r, uint32_t n, int16_t *ol, int16_t *orr)
{
    if (!n) return 0;
    if (step < AUD_RATE_MIN) step=AUD_RATE_MIN;
    if (step > AUD_RATE_ONE) step=AUD_RATE_ONE;
    const uint64_t exact=(uint64_t)n*(AUD_RATE_ONE-step)*65536u/step+s->frac;
    const uint32_t extra=(uint32_t)(exact>>16);
    s->frac=(uint32_t)exact&65535u;
    if (!extra) {
        memcpy(ol,l,n*sizeof(*l)); memcpy(orr,r,n*sizeof(*r));
        AudStretchRemember(s,l,r,n);
        return n;
    }

    /* The splice replays exactly 'extra' source samples. Keep the seam
       away from the packet boundary when possible. Eight sparse stereo
       comparison points per candidate bound the cost on the EE. */
    uint32_t lo=extra, hi=n;
    const uint32_t fade=n<AUD_STRETCH_OVERLAP?n:AUD_STRETCH_OVERLAP;
    if (lo<fade) lo=fade;
    if (hi>lo+fade) hi-=fade;
    uint32_t best=lo, best_score=UINT32_MAX;
    for (unsigned c=0;c<=8;++c) {
        uint32_t k=lo+(hi-lo)*c/8u;
        uint32_t score=0;
        for (uint32_t j=0;j<fade;j+=8) {
            int32_t a=(int32_t)k-(int32_t)fade+(int32_t)j;
            int32_t b=a-(int32_t)extra;
            score+=AudStretchAbs((int32_t)l[a]-AudStretchSample(l,s->l,s->count,b));
            score+=AudStretchAbs((int32_t)r[a]-AudStretchSample(r,s->r,s->count,b));
        }
        if (score<best_score) { best_score=score; best=k; }
    }
    memcpy(ol,l,best*sizeof(*l));
    memcpy(orr,r,best*sizeof(*r));
    /* Crossfade before the backward splice, not after it. At weight 1
       the final sample is exactly the sample before the repeated region. */
    for (uint32_t j=0;j<fade;++j) {
        int32_t a=(int32_t)best-(int32_t)fade+(int32_t)j;
        int32_t b=a-(int32_t)extra;
        int32_t w=(int32_t)((j+1u)*AUD_RATE_ONE/fade);
        int32_t dl=AudStretchSample(l,s->l,s->count,b)-l[a];
        int32_t dr=AudStretchSample(r,s->r,s->count,b)-r[a];
        ol[a]=(int16_t)(l[a]+dl*w/(int32_t)AUD_RATE_ONE);
        orr[a]=(int16_t)(r[a]+dr*w/(int32_t)AUD_RATE_ONE);
    }
    uint32_t first=best-extra, rest=n-first;
    memcpy(ol+best,l+first,rest*sizeof(*l));
    memcpy(orr+best,r+first,rest*sizeof(*r));
    AudStretchRemember(s,l,r,n);
    return n+extra;
}
#endif
