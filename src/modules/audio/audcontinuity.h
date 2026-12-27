#ifndef SNES_AUDCONTINUITY_H
#define SNES_AUDCONTINUITY_H
#include <stdint.h>
#include <string.h>

/* Diagnostic-only PCM step statistics. A large step is merely a candidate
   discontinuity, not an audible-click detector; real PCM can contain it.
   Carry the last sample across chunks and keep packet-edge counts separate. */
#define AUD_PCM_LARGE_STEP 16384u
typedef struct {
    uint32_t frames, peak, large, edge_peak, edge_large;
    int32_t left, right;
    int valid;
} AudPCMContinuity;
static inline void AudPCMContinuityReset(AudPCMContinuity *s)
{ memset(s, 0, sizeof(*s)); }
static inline uint32_t AudPCMStep(int32_t a, int32_t b)
{
    int32_t d = a - b;
    return (uint32_t)(d < 0 ? -d : d);
}
static inline void AudPCMContinuityObserve(AudPCMContinuity *s,
    const int16_t *left, const int16_t *right, uint32_t frames)
{
    for (uint32_t i = 0; i < frames; ++i) {
        int32_t l = left[i], r = right[i];
        if (s->valid) {
            uint32_t dl = AudPCMStep(l, s->left);
            uint32_t dr = AudPCMStep(r, s->right);
            uint32_t step = dl > dr ? dl : dr;
            if (step > s->peak) s->peak = step;
            if (step >= AUD_PCM_LARGE_STEP) ++s->large;
            if (!i) {
                if (step > s->edge_peak) s->edge_peak = step;
                if (step >= AUD_PCM_LARGE_STEP) ++s->edge_large;
            }
        }
        s->left = l; s->right = r; s->valid = 1;
    }
    s->frames += frames;
}
#endif
