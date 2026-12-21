#ifndef SNES_AUDRATE_H
#define SNES_AUDRATE_H

#include <stdint.h>
#include <string.h>

/* Host-only playback-rate control. The guest DSP always generates its
   original frame budget. A lower step requests PCM expansion when the
   frontend cannot sustain nominal speed; the output adapter selects the
   expansion method. AudRatePCM below remains the legacy reference. */
#define AUD_RATE_ONE 32768u
#define AUD_RATE_MIN 16384u
#define AUD_RATE_WINDOW 6u

typedef struct {
    uint32_t frame, blank, source_hz, host_hz;
    uint32_t frames[AUD_RATE_WINDOW], blanks[AUD_RATE_WINDOW];
    uint32_t total_frames, total_blanks, pos, count, rate;
    uint32_t slow_streak, attack_budget;
    int valid;
} AudRateClock;

static inline void AudRateClockReset(AudRateClock *c)
{
    memset(c, 0, sizeof(*c));
    c->rate = AUD_RATE_ONE;
    c->attack_budget = 3;
}

/* Sample prior source-frame progress against actual host VBlank intervals.
   The rolling window handles mixed 1/2-blank intervals and 50/60 Hz region
   conversion. Menu, load-state, pause and discontinuity start a new epoch. */
static inline uint32_t AudRateClockObserve(AudRateClock *c, uint32_t frame,
    uint32_t blank, uint32_t source_hz, uint32_t host_hz)
{
    uint32_t df = frame - c->frame, db = blank - c->blank;
    if (!c->valid || c->source_hz != source_hz || c->host_hz != host_hz ||
        !source_hz || !host_hz || source_hz > 120 || host_hz > 120 ||
        df > 8 || db > 16) {
        AudRateClockReset(c);
        c->valid = 1; c->frame = frame; c->blank = blank;
        c->source_hz = source_hz; c->host_hz = host_hz;
        return c->rate;
    }
    if (!db) return c->rate;
    /* A same-region guest that advances once per two (or more) host
       blanks for consecutive observations has genuinely slowed down.
       A six-interval average alone reacts too late and drains the PCM
       reserve just as the heavy scene begins. Do not classify the
       normal 50/60-Hz conversion holds or isolated missed blanks this
       way. Saturate the streak; only the second observation matters. */
    if (source_hz == host_hz && df == 1 && db >= 2) {
        if (c->slow_streak < 2) ++c->slow_streak;
    } else {
        // Once used, do not rearm on the next pair of late intervals.
        // Mixed 1/2-blank pacing must follow its average, not repeatedly
        // target half speed (which would fill the EE queue and stall EE).
        if (source_hz != host_hz || c->slow_streak >= 2)
            c->attack_budget = 0;
        if (source_hz == host_hz && df == 1 && db == 1 &&
            c->rate == AUD_RATE_ONE)
            c->attack_budget = 3;
        c->slow_streak = 0;
    }
    c->frame = frame; c->blank = blank;
    c->total_frames -= c->frames[c->pos];
    c->total_blanks -= c->blanks[c->pos];
    c->frames[c->pos] = df;
    c->blanks[c->pos] = db;
    c->total_frames += df; c->total_blanks += db;
    if (++c->pos == AUD_RATE_WINDOW) c->pos = 0;
    if (c->count < AUD_RATE_WINDOW) ++c->count;
    if (c->count < (source_hz == host_hz ? 2u : AUD_RATE_WINDOW))
        return c->rate;
    uint32_t target = (c->total_frames * host_hz * AUD_RATE_ONE) /
                      (c->total_blanks * source_hz);
    if (target >= AUD_RATE_ONE - 256u) target = AUD_RATE_ONE;
    if (target < AUD_RATE_MIN) target = AUD_RATE_MIN;
    /* A half-step low-pass smooths pitch changes; snap the final 0.8%
       back to exact unity instead of leaving a permanent resample phase. */
    if (c->slow_streak >= 2 && c->attack_budget) {
        // Bounded onset burst only: this covers up to three observations
        // while the rolling clock catches up with a newly slow scene.
        // Do not bias a sustained mixed cadence toward 30 FPS.
        --c->attack_budget;
        target = AUD_RATE_MIN;
        c->rate = (c->rate + 3u * target + 2u) >> 2;
    } else {
        c->rate = (c->rate + target + 1u) >> 1;
    }
    if (target == AUD_RATE_ONE && c->rate >= AUD_RATE_ONE - 256u)
        c->rate = AUD_RATE_ONE;
    return c->rate;
}

/* A delayed VBlank estimate can manufacture a surplus during changes of
   cadence. Preserve the DSP's input frames, but reduce the synthetic
   expansion when the EE FIFO already carries over 2048 frames of reserve.
   A bounded proportional correction cannot reduce output below unity. */
static inline uint32_t AudRateWithReserve(uint32_t step, uint32_t queued)
{
    if (step < AUD_RATE_MIN) step = AUD_RATE_MIN;
    if (step > AUD_RATE_ONE) step = AUD_RATE_ONE;
    if (queued > 2048u && step < AUD_RATE_ONE) {
        uint32_t correction = queued - 2048u;
        if (correction > 4096u) correction = 4096u;
        if (correction > AUD_RATE_ONE - step) correction = AUD_RATE_ONE - step;
        step += correction;
    }
    return step;
}

typedef struct {
    int16_t left, right;
    uint32_t until;
    int valid;
} AudRatePCM;

static inline void AudRatePCMReset(AudRatePCM *s)
{
    memset(s, 0, sizeof(*s));
    s->until = AUD_RATE_ONE;
}

static inline void AudRatePCMRemember(AudRatePCM *s, int16_t l, int16_t r)
{
    s->left = l; s->right = r;
    s->until = AUD_RATE_ONE; s->valid = 1;
}

/* Bounds: one or two output frames per source frame, even with a previous
   fractional phase. Interpolate in Q15 (the full signed-16 difference
   multiplied by 32768 fits signed 32 bits). Keep stereo phase shared.
   For rate==unity callers use a direct copy and remember the last pair. */
static inline uint32_t AudRatePCMExpand(AudRatePCM *s, uint32_t step,
    const int16_t *left, const int16_t *right, uint32_t n,
    int16_t *out_l, int16_t *out_r)
{
    uint32_t out = 0;
    if (step < AUD_RATE_MIN) step = AUD_RATE_MIN;
    if (step > AUD_RATE_ONE) step = AUD_RATE_ONE;
    if (step == AUD_RATE_ONE) {
        memcpy(out_l, left, n * sizeof(*left));
        memcpy(out_r, right, n * sizeof(*right));
        if (n) AudRatePCMRemember(s, left[n-1], right[n-1]);
        return n;
    }
    for (uint32_t i = 0; i < n; ++i) {
        int32_t l = left[i], r = right[i];
        if (!s->valid) {
            out_l[out] = (int16_t)l; out_r[out++] = (int16_t)r;
            s->until = step;
            s->valid = 1;
        } else {
            while (s->until <= AUD_RATE_ONE) {
                int32_t phase = (int32_t)s->until;
                out_l[out] = (int16_t)(s->left + ((l - s->left) * phase) / (int32_t)AUD_RATE_ONE);
                out_r[out++] = (int16_t)(s->right + ((r - s->right) * phase) / (int32_t)AUD_RATE_ONE);
                s->until += step;
            }
            s->until -= AUD_RATE_ONE;
        }
        s->left = (int16_t)l; s->right = (int16_t)r;
    }
    return out;
}
#endif
