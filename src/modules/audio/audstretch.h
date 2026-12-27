#ifndef SNES_AUDSTRETCH_H
#define SNES_AUDSTRETCH_H

#include "audrate.h"

/* Bounded time-domain PCM expansion. Small duration corrections use
   endpoint-preserving interpolation; larger ones repeat a short region
   at its original sample spacing. A shared stereo overlap smooths the
   splice; search several positions for the smallest discontinuity.
   The packet ends on its original last sample,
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

    /* Near unity, the required repeat may be much shorter than the
       overlap. Mixing two nearly opposite phases can then punch an
       audible hole into otherwise continuous PCM, even without a queue
       underrun. Distribute a small duration correction over the packet
       instead. Keep both endpoints exact and the pitch change bounded
       to 1/13 (typically much less); unity remains a bit-exact copy.
       Larger slowdowns still use the pitch-preserving overlap below. */
    if (extra <= n/12u) {
        const uint32_t out=n+extra;
        const uint32_t inc=((n-1u)<<16)/(out-1u);
        uint32_t pos=0;
        for (uint32_t j=0;j<out-1u;++j,pos+=inc) {
            uint32_t x=pos>>16, f=(pos&65535u)>>1;
            int32_t dl=(int32_t)l[x+1]-l[x];
            int32_t dr=(int32_t)r[x+1]-r[x];
            ol[j]=(int16_t)(l[x]+dl*(int32_t)f/32768);
            orr[j]=(int16_t)(r[x]+dr*(int32_t)f/32768);
        }
        ol[out-1u]=l[n-1u]; orr[out-1u]=r[n-1u];
        AudStretchRemember(s,l,r,n);
        return out;
    }

    /* The splice replays exactly 'extra' source samples. Keep the seam
       away from the packet boundary when possible. Eight sparse stereo
       comparison points per candidate bound the cost on the EE. */
    uint32_t lo=extra, hi=n;
    const uint32_t fade=n<AUD_STRETCH_OVERLAP?n:AUD_STRETCH_OVERLAP;
    if (lo<fade) lo=fade;
    if (hi>lo+fade) hi-=fade;
    uint32_t best=lo, delay=extra, best_score=UINT32_MAX;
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
    /* A fixed repeat distance can be almost exactly out of phase with
       the music. Search nearby distances, retaining the exact packet
       duration by correcting only the repeated region. The bounded
       correction is at most 1/8 of the repeated region, normally much
       smaller, instead of retuning the entire packet. */
    if (extra >= 96 && n >= 128 && best_score) {
        uint32_t radius=extra/8u;
        if (radius>64u) radius=64u;
        const uint32_t anchor=best;
        // Coarse search followed by a short sample-resolution refinement.
        // The latter avoids aliasing of high tones with the coarse spacing.
        uint32_t centre=extra;
        for (unsigned pass=0;pass<2;++pass) {
            const unsigned candidates=pass ? 7u : 17u;
            for (unsigned c=0;c<candidates;++c) {
                int32_t d=pass ? (int32_t)centre+(int32_t)c-3 :
                    (int32_t)extra-(int32_t)radius+(int32_t)(2u*radius*c/16u);
                if (d==(int32_t)extra || d>(int32_t)n ||
                    AudStretchAbs(d-(int32_t)extra)>radius) continue;
                uint32_t first=(uint32_t)d;
                if (first<fade) first=fade;
                uint32_t last=n;
                if (last>first+fade) last-=fade;
                uint32_t k=anchor;
                if (k<first) k=first;
                if (k>last) k=last;
                // Check the opposite edge once too, unless this span has
                // only one valid seam. The second pass refines that delay.
                uint32_t alt=(k-first > last-k) ? first : last;
                for (unsigned a=0;a<(pass || alt==k ? 1u:2u);++a) {
                    if (a) k=alt;
                    uint32_t score=0;
                    for (uint32_t j=0;j<fade;j+=8) {
                        int32_t x=(int32_t)k-(int32_t)fade+(int32_t)j, b=x-d;
                        score+=AudStretchAbs((int32_t)l[x]-AudStretchSample(l,s->l,s->count,b));
                        score+=AudStretchAbs((int32_t)r[x]-AudStretchSample(r,s->r,s->count,b));
                    }
                    // Prefer the unchanged delay when the improvement is small.
                    score+=AudStretchAbs(d-(int32_t)extra)*32u;
                    if (score<best_score) { best_score=score; best=k; delay=(uint32_t)d; }
                }
            }
            centre=delay;
        }
    }
    memcpy(ol,l,best*sizeof(*l));
    memcpy(orr,r,best*sizeof(*r));
    /* Crossfade before the backward splice, not after it. At weight 1
       the final sample is exactly the sample before the repeated region. */
    // A very short packet can be entirely covered by the overlap.
    // Leave its first original sample unchanged (including n == 1).
    // Otherwise the previous packet could leak directly into the new
    // packet boundary even though the source PCM has not been lost.
    const uint32_t blend = fade < best ? fade : best - 1u;
    for (uint32_t j=0;j<blend;++j) {
        int32_t a=(int32_t)best-(int32_t)blend+(int32_t)j;
        int32_t b=a-(int32_t)delay;
        int32_t w=(int32_t)((j+1u)*AUD_RATE_ONE/blend);
        int32_t dl=AudStretchSample(l,s->l,s->count,b)-l[a];
        int32_t dr=AudStretchSample(r,s->r,s->count,b)-r[a];
        ol[a]=(int16_t)(l[a]+dl*w/(int32_t)AUD_RATE_ONE);
        orr[a]=(int16_t)(r[a]+dr*w/(int32_t)AUD_RATE_ONE);
    }
    uint32_t first=best-delay;
    if (delay==extra) {
        uint32_t rest=n-first;
        memcpy(ol+best,l+first,rest*sizeof(*l));
        memcpy(orr+best,r+first,rest*sizeof(*r));
    } else {
        // Interpolate from the first to the last original repeated sample.
        // Both endpoints are exact, so the splice and the packet boundary
        // remain continuous. Fractional phase does not leak to the next
        // emulated audio block.
        uint32_t pos=0, inc=((delay-1u)<<16)/(extra-1u);
        for (uint32_t j=0;j<extra-1u;++j,pos+=inc) {
            uint32_t x=first+(pos>>16), f=pos&65535u;
            // Difference can be 65535; halve the fraction to keep signed
            // multiplication inside 32 bits on the EE.
            int32_t dl=(int32_t)l[x+1]-l[x], dr=(int32_t)r[x+1]-r[x];
            ol[best+j]=(int16_t)(l[x]+dl*(int32_t)(f>>1)/32768);
            orr[best+j]=(int16_t)(r[x]+dr*(int32_t)(f>>1)/32768);
        }
        ol[best+extra-1u]=l[best-1u];
        orr[best+extra-1u]=r[best-1u];
        memcpy(ol+best+extra,l+best,(n-best)*sizeof(*l));
        memcpy(orr+best+extra,r+best,(n-best)*sizeof(*r));
    }
    AudStretchRemember(s,l,r,n);
    return n+extra;
}
#endif
