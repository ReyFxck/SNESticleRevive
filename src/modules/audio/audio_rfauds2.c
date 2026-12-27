/* RFAuds2 output adapter. Emulation, mixing and 32 -> 48 kHz conversion
   remain in AudMixBuffer; this file only owns and transports stereo PCM. */
#include <kernel.h>
#include <string.h>
#include <rfauds2/rfauds2.h>
#include "audio.h"
#include "audrate.h"
#include "audstretch.h"
#if SNDBG_LOG
#include "audcontinuity.h"
static AudPCMContinuity s_pcm_in, s_pcm_out;
#endif
#include "sntargetprofile.h"

extern void DLog(const char *fmt, ...);

#define AUD_EE_FRAMES 8192u
#define AUD_EE_MASK (AUD_EE_FRAMES - 1u)
/* More headroom for transient late frames, not sustained slowdown. */
#define AUD_LATENCY_MS 85u
#define AUD_PREBUFFER_FRAMES 3584u
#define AUD_REBUFFER_LOW_FRAMES 1024u
/* One missing sample is not a reason to pause for ~75 ms. Re-prime
   only when at least one full block was lost in a short refill window. */
#define AUD_REBUFFER_TRIGGER_FRAMES 512u
#define AUD_REBUFFER_WINDOW_REFILLS 4u
/* Recover with the same reserve as startup; 512 extra frames only after
   starvation, not an increase in steady-state latency. */
#define AUD_REBUFFER_TARGET_FRAMES 3584u

static short s_pcm[AUD_EE_FRAMES * 2u] __attribute__((aligned(64)));
static unsigned int s_read, s_write, s_count, s_flight_frames;
static unsigned int s_backpressure_waits;
static unsigned int s_submitted, s_accepted, s_zero_accepts, s_partial_accepts;
static unsigned int s_stats_launches, s_pending_services;
static int s_ready, s_play_requested, s_running;
/* Gameplay async PCM only: re-prime after an observed starvation, not
   every low occupancy. Keep menu and legacy blocking playback unchanged. */
static int s_rebuffer_enabled, s_rebuffering;
static unsigned int s_seen_underruns, s_seen_silent_frames, s_rebuffers;
static unsigned int s_recent_silent, s_last_starve_refill;
enum { AUD_IDLE, AUD_SUBMIT, AUD_STATS };
static int s_pending;
#define AUD_RATE_CHUNK 1024u
static AudStretchPCM s_rate_pcm;
static unsigned int s_game_rate = AUD_RATE_ONE, s_game_input, s_game_output;
static short s_rate_l[AUD_RATE_CHUNK*2u] __attribute__((aligned(16)));
static short s_rate_r[AUD_RATE_CHUNK*2u] __attribute__((aligned(16)));

static void Aud_ResetGameRate(void)
{
    s_game_rate = AUD_RATE_ONE;
    s_game_input = s_game_output = 0;
    AudStretchReset(&s_rate_pcm);
#if SNDBG_LOG
    AudPCMContinuityReset(&s_pcm_in);
    AudPCMContinuityReset(&s_pcm_out);
#endif
}


static void Locked_Aud_Service(void);
static int Locked_Aud_Init(int sync, int buffersize, int maxenqueuesamples);
static void Locked_Aud_Enqueue(short *left, short *right, int size, int wait);
static void Locked_Aud_EnqueueAsync(short *left, short *right, int size);
static void Locked_Aud_BufferedAsyncStart(void);
static int Locked_Aud_Buffered(void);
static int Locked_Aud_BufferedAsyncGet(void);
static int Locked_Aud_Available(void);
static void Locked_Aud_Wait(void);
static void Locked_Aud_Setvol(unsigned int volume);
static void Locked_Aud_Clearbuff(void);
static void Locked_Aud_Pause(void);
static void Locked_Aud_Play(void);
static void Locked_Aud_Quit(void);
static int Locked_Aud_IsInitialized(void);
static int Locked_Aud_GetOutputStats(AudOutputStatsT *output);

static int Aud_Result(int result, const char *operation)
{
    if (result < 0) {
        DLog("[snes-aud] RFAuds2 %s failed %d", operation, result);
        s_ready = 0;
        return 0;
    }
    return 1;
}

/* Retain the unaccepted suffix, even when the server accepts zero frames.
   The ring prefix is not reusable until its reply has been collected. */
static int Aud_Poll(void)
{
    int result;
    unsigned int accepted;
    rfauds2_stats stats;
    if (s_pending == AUD_IDLE) return 1;
    if (s_pending == AUD_SUBMIT) {
        accepted = 0;
        result = rfauds2_submit_poll(&accepted);
        if (result == 0) return 0;
        if (!Aud_Result(result, "submit completion")) return 0;
        if (accepted > s_flight_frames || accepted > s_count) {
            Aud_Result(RFAUDS2_ERROR_PROTOCOL, "accepted prefix");
            return 0;
        }
        s_accepted += accepted;
        if (!accepted) ++s_zero_accepts;
        else if (accepted < s_flight_frames) ++s_partial_accepts;
        s_read = (s_read + accepted) & AUD_EE_MASK;
        s_count -= accepted;
        s_flight_frames = 0;
    } else {
        result = rfauds2_get_stats_poll(&stats);
        if (result == 0) return 0;
        if (!Aud_Result(result, "stats completion")) return 0;
    }
    s_pending = AUD_IDLE;
    return 1;
}

/* Controls collect the bounded outstanding TRY_SUBMIT/STATS result first.
   They do not wait for queued PCM to be played or for ring space. */
static void Aud_Collect(void)
{
    while (s_ready && !Aud_Poll()) RotateThreadReadyQueue(0);
}

static void Aud_TryStart(int force)
{
    rfauds2_stats stats;
    unsigned int target;
    if (!s_ready || !s_play_requested || s_pending != AUD_IDLE ||
        (s_running && !s_rebuffer_enabled))
        return;
    if (rfauds2_get_cached_stats(&stats) < 0) return;

    const int new_underrun = stats.underruns > s_seen_underruns;
    const unsigned int lost = stats.silent_frames >= s_seen_silent_frames
        ? stats.silent_frames - s_seen_silent_frames : 0;
    s_seen_underruns = stats.underruns;
    s_seen_silent_frames = stats.silent_frames;
    if (s_running) {
        if (stats.queued_frames > AUD_REBUFFER_LOW_FRAMES ||
            stats.refill_count - s_last_starve_refill > AUD_REBUFFER_WINDOW_REFILLS)
            s_recent_silent = 0;
        if (new_underrun && lost && stats.queued_frames <= AUD_REBUFFER_LOW_FRAMES) {
            // Saturate at the trigger: no wrap on long interruptions.
            const unsigned int need = AUD_REBUFFER_TRIGGER_FRAMES - s_recent_silent;
            s_recent_silent += lost < need ? lost : need;
            s_last_starve_refill = stats.refill_count;
        }
        if (!s_rebuffering && !force && s_rebuffer_enabled && new_underrun &&
            s_recent_silent >= AUD_REBUFFER_TRIGGER_FRAMES &&
            stats.queued_frames <= AUD_REBUFFER_LOW_FRAMES &&
            s_count < AUD_REBUFFER_TARGET_FRAMES) {
            /* Pause consumption without flushing queued PCM. The IOP
               keeps servicing its SPU2 DMA blocks while paused. */
            if (!Aud_Result(rfauds2_pause(), "rebuffer pause")) return;
            s_rebuffering = 1;
            s_recent_silent = 0;
            ++s_rebuffers;
        }
        if (!s_rebuffering) return;
        target = AUD_REBUFFER_TARGET_FRAMES;
        if (stats.capacity_frames && stats.capacity_frames < target)
            target = stats.capacity_frames;
        if (!force && stats.queued_frames < target) return;
        if (Aud_Result(rfauds2_resume(), "rebuffer resume"))
            s_rebuffering = 0;
        return;
    }

    target = AUD_PREBUFFER_FRAMES;
    if (stats.capacity_frames && stats.capacity_frames < target)
        target = stats.capacity_frames;
    if (stats.queued_frames < target && !force) return;
    if (!stats.queued_frames) return;
    if (Aud_Result(rfauds2_start(), "start")) s_running = 1;
}

static void Aud_Pump(int allow_stats, int allow_start)
{
    unsigned int count, contiguous;
    if (!s_ready) return;
    if (Aud_Poll()) {
        if (allow_start) Aud_TryStart(0);
        if (s_ready && s_count) {
            rfauds2_stats stats;
            unsigned int free_frames = RFAUDS2_ASYNC_MAX_FRAMES;
            // TRY_SUBMIT returns an occupancy snapshot with its reply.
            // A full ring needs a fresh small stats RPC, not another DMA
            // of PCM that cannot fit. In-frame opportunistic callers may
            // only use known space; regular service refreshes the snapshot.
            if (rfauds2_get_cached_stats(&stats) >= 0 && stats.capacity_frames) {
                free_frames = stats.capacity_frames > stats.queued_frames
                    ? stats.capacity_frames - stats.queued_frames : 0;
            }
            if (free_frames) {
                count = s_count;
                contiguous = AUD_EE_FRAMES - s_read;
                if (count > contiguous) count = contiguous;
                if (count > RFAUDS2_ASYNC_MAX_FRAMES)
                    count = RFAUDS2_ASYNC_MAX_FRAMES;
                if (count > free_frames) count = free_frames;
                if (Aud_Result(rfauds2_submit_s16_async(s_pcm + s_read * 2u,
                                                       count), "submit launch")) {
                    s_submitted += count;
                    s_flight_frames = count;
                    s_pending = AUD_SUBMIT;
                }
                return;
            }
        }
        if (s_ready && allow_stats) {
            /* Refresh the small occupancy reply both when idle and when
               the last reply reported no room. No PCM is discarded. */
            if (Aud_Result(rfauds2_get_stats_async(), "stats launch")) {
                ++s_stats_launches;
                s_pending = AUD_STATS;
            }
        }
    }
}

static void Locked_Aud_Service(void)
{
    SNTARGET_BEGIN(_targetAudioService);
    Aud_Pump(1, 1);
    SNTARGET_END(Audio, _targetAudioService);
}

static int Locked_Aud_Init(int sync, int buffersize, int maxenqueuesamples)
{
    int result;
    (void)sync; (void)buffersize; (void)maxenqueuesamples;
    if (s_ready) return 0;
    s_read = s_write = s_count = s_flight_frames = 0;
    s_backpressure_waits = 0;
    s_submitted = s_accepted = s_zero_accepts = s_partial_accepts = 0;
    s_stats_launches = s_pending_services = 0;
    s_pending = AUD_IDLE;
    s_running = 0;
    s_rebuffer_enabled = s_rebuffering = 0;
    s_seen_underruns = s_seen_silent_frames = s_rebuffers = 0;
    s_recent_silent = s_last_starve_refill = 0;
    Aud_ResetGameRate();
    s_play_requested = 1;
    result = rfauds2_bind();
    if (!Aud_Result(result, "bind")) return result;
    /* 85 ms rounds to the 4096-frame ring; prebuffer seven 512-frame blocks. */
    result = rfauds2_set_latency_ms(AUD_LATENCY_MS);
    if (!Aud_Result(result, "latency")) return result;
    result = rfauds2_set_volume(RFAUDS2_VOLUME_MAX);
    if (!Aud_Result(result, "initial volume")) return result;
    s_ready = 1;
    return 0;
}

static void Locked_Aud_Enqueue(short *left, short *right, int size, int wait)
{
    unsigned int i, count, space, contiguous;
    if (!s_ready || !left || !right || size <= 0) return;
    SNTARGET_BEGIN(_targetAudioEnqueue);
    /* Like audsrv_play_audio, new PCM restarts playback after stop/clear. */
    s_play_requested = 1;
    while (size > 0 && s_ready) {
        /* No idle stats RPC immediately before copying fresh PCM. */
        Aud_Pump(0, 1);
        space = AUD_EE_FRAMES - s_count;
        if (!space) {
            /* Exceptional bounded back-pressure. No overwrite or silent
               drop: yield and collect nonblocking admissions until room. */
            ++s_backpressure_waits;
            Aud_Pump(1, 1);
            RotateThreadReadyQueue(0);
            continue;
        }
        count = (unsigned int)size;
        if (count > space) count = space;
        contiguous = AUD_EE_FRAMES - s_write;
        if (count > contiguous) count = contiguous;
        for (i = 0; i < count; ++i) {
            s_pcm[(s_write + i) * 2u] = left[i];
            s_pcm[(s_write + i) * 2u + 1u] = right[i];
        }
        s_write = (s_write + count) & AUD_EE_MASK;
        s_count += count;
        left += count; right += count; size -= (int)count;
        Aud_Pump(0, 1);
    }
    SNTARGET_END(Audio, _targetAudioEnqueue);
    if (wait) Locked_Aud_Wait();
}

static void Locked_Aud_EnqueueAsync(short *left, short *right, int size)
{
    if (!s_ready || !left || !right || size <= 0) return;
    s_rebuffer_enabled = 1;
    s_game_input += (unsigned int)size;
#if SNDBG_LOG
    AudPCMContinuityObserve(&s_pcm_in, left, right, (unsigned int)size);
#endif
    if (s_game_rate == AUD_RATE_ONE) {
        AudStretchRemember(&s_rate_pcm, left, right, (unsigned int)size);
        s_game_output += (unsigned int)size;
#if SNDBG_LOG
        AudPCMContinuityObserve(&s_pcm_out, left, right, (unsigned int)size);
#endif
        Locked_Aud_Enqueue(left, right, size, 0);
        return;
    }
    while (size > 0 && s_ready) {
        unsigned int n = (unsigned int)size;
        if (n > AUD_RATE_CHUNK) n = AUD_RATE_CHUNK;
        unsigned int out = AudStretchExpand(&s_rate_pcm, s_game_rate,
            left, right, n, s_rate_l, s_rate_r);
        s_game_output += out;
#if SNDBG_LOG
        AudPCMContinuityObserve(&s_pcm_out, s_rate_l, s_rate_r, out);
#endif
        Locked_Aud_Enqueue(s_rate_l, s_rate_r, (int)out, 0);
        left += n; right += n; size -= (int)n;
    }
}

static void Locked_Aud_BufferedAsyncStart(void) { Locked_Aud_Service(); }

static int Locked_Aud_Buffered(void)
{
    rfauds2_stats stats;
    if (!s_ready) return 0;
    Locked_Aud_Service();
    if (rfauds2_get_cached_stats(&stats) < 0) return (int)s_count;
    return (int)(s_count + stats.queued_frames);
}

static int Locked_Aud_BufferedAsyncGet(void) { return Locked_Aud_Buffered(); }

static int Locked_Aud_Available(void)
{
    rfauds2_stats stats;
    unsigned int space, ee_space;
    if (!s_ready) return 0;
    Locked_Aud_Service();
    if (rfauds2_get_cached_stats(&stats) < 0) return 0;
    /* Keep BGM's demand tied to IOP occupancy, not the 8192-frame EE FIFO.
       An in-flight prefix is still included in s_count until acknowledged. */
    space = stats.capacity_frames > stats.queued_frames
        ? stats.capacity_frames - stats.queued_frames : 0;
    space = space > s_count ? space - s_count : 0;
    ee_space = AUD_EE_FRAMES - s_count;
    return (int)(space < ee_space ? space : ee_space);
}

static void Locked_Aud_Wait(void)
{
    while (s_ready && (s_count || s_pending == AUD_SUBMIT)) {
        Aud_Collect();
        /* A legacy small blocking block need not wait for more producers. */
        Aud_TryStart(1);
        if (s_count) {
            Locked_Aud_Service();
            RotateThreadReadyQueue(0);
        }
    }
    Aud_Collect();
    Aud_TryStart(1);
}

static void Locked_Aud_Setvol(unsigned int volume)
{
    if (!s_ready) return;
    Aud_Collect();
    if (s_ready) Aud_Result(rfauds2_set_volume(volume & 0x3fffu), "volume");
}

static void Locked_Aud_Clearbuff(void)
{
    if (!s_ready) return;
    Aud_Collect();
    if (!s_ready) return;
    if (!Aud_Result(rfauds2_stop(), "stop")) return;
    if (!Aud_Result(rfauds2_flush(), "flush")) return;
    if (!Aud_Result(rfauds2_reset_stats(), "reset stats")) return;
    s_read = s_write = s_count = s_flight_frames = 0;
    s_submitted = s_accepted = s_zero_accepts = s_partial_accepts = 0;
    s_stats_launches = s_pending_services = 0;
    s_backpressure_waits = 0;
    s_running = 0;
    s_rebuffer_enabled = s_rebuffering = 0;
    s_seen_underruns = s_seen_silent_frames = s_rebuffers = 0;
    s_recent_silent = s_last_starve_refill = 0;
    Aud_ResetGameRate();
    s_play_requested = 0;
}

static void Locked_Aud_Pause(void) { Locked_Aud_Clearbuff(); }
static void Locked_Aud_Play(void) { if (s_ready) s_play_requested = 1; }
static void Locked_Aud_Quit(void)
{
    Locked_Aud_Clearbuff();
    if (s_ready) {
        rfauds2_shutdown();
        s_ready = 0;
    }
}
static int Locked_Aud_IsInitialized(void) { return s_ready; }

static int Locked_Aud_GetOutputStats(AudOutputStatsT *output)
{
    rfauds2_stats stats;
    if (!s_ready || !output || rfauds2_get_cached_stats(&stats) < 0) return 0;
    output->queued_ee_frames = s_count;
    output->queued_iop_frames = stats.queued_frames;
    output->iop_capacity_frames = stats.capacity_frames;
    output->iop_min_frames = stats.min_queued_frames;
    output->iop_max_frames = stats.max_queued_frames;
    output->underruns = stats.underruns;
    output->silent_frames = stats.silent_frames;
    output->backpressure_waits = s_backpressure_waits;
    output->missed_refills = stats.missed_refills;
    output->iop_refills = stats.refill_count;
    output->iop_started = stats.started;
    output->iop_paused = stats.paused;
    output->submitted_frames = s_submitted;
    output->accepted_frames = s_accepted;
    output->zero_accepts = s_zero_accepts;
    output->partial_accepts = s_partial_accepts;
    output->stats_launches = s_stats_launches;
    output->pending_services = s_pending_services;
    output->inflight_frames = s_flight_frames;
    output->rpc_pending = (unsigned int)s_pending;
    output->rebuffer_count = s_rebuffers;
    output->rebuffering = (unsigned int)s_rebuffering;
    output->game_rate_q15 = s_game_rate;
    output->game_input_frames = s_game_input;
    output->game_output_frames = s_game_output;
#if SNDBG_LOG
    output->pcm_in_peak = s_pcm_in.peak;
    output->pcm_out_peak = s_pcm_out.peak;
    output->pcm_in_large = s_pcm_in.large;
    output->pcm_out_large = s_pcm_out.large;
    output->pcm_in_edge_peak = s_pcm_in.edge_peak;
    output->pcm_out_edge_peak = s_pcm_out.edge_peak;
    output->pcm_in_edge_large = s_pcm_in.edge_large;
    output->pcm_out_edge_large = s_pcm_out.edge_large;
#else
    output->pcm_in_peak = output->pcm_out_peak = 0;
    output->pcm_in_large = output->pcm_out_large = 0;
    output->pcm_in_edge_peak = output->pcm_out_edge_peak = 0;
    output->pcm_in_edge_large = output->pcm_out_edge_large = 0;
#endif
    return 1;
}

/* The menu I/O helper and the main EE thread can both call this adapter.
   Serialize the FIFO and single RPC slot. Never hold interrupts disabled
   while waiting for a reply; the RPC completion itself needs the IOP/SIF.
   Aud_Init runs before the frontend starts its helper thread. */
static int s_audio_lock = -1;
static void Aud_Lock(void) { if (s_audio_lock >= 0) WaitSema(s_audio_lock); }
static void Aud_Unlock(void) { if (s_audio_lock >= 0) SignalSema(s_audio_lock); }

/* PollSema acquires the lock without waiting. No idle queries or
   synchronous start at these opportunistic in-frame service points. */
void Aud_ServicePending(void)
{
    if (s_audio_lock < 0 || PollSema(s_audio_lock) < 0) return;
    if (s_ready && (s_count || s_pending != AUD_IDLE)) {
        ++s_pending_services;
        Aud_Pump(0, 0);
    }
    Aud_Unlock();
}

void Aud_SetGameRate(unsigned int rate)
{
    Aud_Lock();
    s_game_rate = AudRateWithReserve(rate, s_count);
    Aud_Unlock();
}

void Aud_Service(void)
{
    Aud_Lock();
    Locked_Aud_Service();
    Aud_Unlock();
}

int Aud_Init(int sync, int buffersize, int maxenqueuesamples)
{
    if (s_audio_lock < 0) {
        ee_sema_t semaphore;
        memset(&semaphore, 0, sizeof(semaphore));
        semaphore.init_count = semaphore.max_count = 1;
        s_audio_lock = CreateSema(&semaphore);
        if (s_audio_lock < 0) return s_audio_lock;
    }
    Aud_Lock();
    int result = Locked_Aud_Init(sync, buffersize, maxenqueuesamples);
    Aud_Unlock();
    return result;
}

void Aud_Enqueue(short *left, short *right, int size, int wait)
{
    Aud_Lock();
    Locked_Aud_Enqueue(left, right, size, wait);
    Aud_Unlock();
}

void Aud_EnqueueAsync(short *left, short *right, int size)
{
    Aud_Lock();
    Locked_Aud_EnqueueAsync(left, right, size);
    Aud_Unlock();
}

void Aud_BufferedAsyncStart(void)
{
    Aud_Lock();
    Locked_Aud_BufferedAsyncStart();
    Aud_Unlock();
}

int Aud_Buffered(void)
{
    Aud_Lock();
    int result = Locked_Aud_Buffered();
    Aud_Unlock();
    return result;
}

int Aud_BufferedAsyncGet(void)
{
    Aud_Lock();
    int result = Locked_Aud_BufferedAsyncGet();
    Aud_Unlock();
    return result;
}

int Aud_Available(void)
{
    Aud_Lock();
    int result = Locked_Aud_Available();
    Aud_Unlock();
    return result;
}

void Aud_Wait(void)
{
    Aud_Lock();
    Locked_Aud_Wait();
    Aud_Unlock();
}

void Aud_Setvol(unsigned int volume)
{
    Aud_Lock();
    Locked_Aud_Setvol(volume);
    Aud_Unlock();
}

void Aud_Clearbuff(void)
{
    Aud_Lock();
    Locked_Aud_Clearbuff();
    Aud_Unlock();
}

void Aud_Pause(void)
{
    Aud_Lock();
    Locked_Aud_Pause();
    Aud_Unlock();
}

void Aud_Play(void)
{
    Aud_Lock();
    Locked_Aud_Play();
    Aud_Unlock();
}

void Aud_Quit(void)
{
    Aud_Lock();
    Locked_Aud_Quit();
    Aud_Unlock();
}

int Aud_IsInitialized(void)
{
    Aud_Lock();
    int result = Locked_Aud_IsInitialized();
    Aud_Unlock();
    return result;
}

int Aud_GetOutputStats(AudOutputStatsT *output)
{
    Aud_Lock();
    int result = Locked_Aud_GetOutputStats(output);
    Aud_Unlock();
    return result;
}
