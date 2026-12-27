/* Exercise the production adapter against a delayed, prefix-admitting RPC
   peer. The separate RFAuds2 suite tests its actual client and IOP server. */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <stdatomic.h>
#include <kernel.h>
#include <rfauds2/rfauds2.h>
#include "audio.h"
#include "audrate.h"

#define CAPACITY 4096u
#define STREAM 262144u
static short ring[CAPACITY * 2], request[RFAUDS2_ASYNC_MAX_FRAMES * 2];
static short expected[STREAM * 2], played[STREAM * 2];
static unsigned int read_pos, write_pos, queued, played_frames, expected_frames;
static unsigned int request_frames, accepted, delay, consume_rate = 173;
static unsigned int limit_once = ~0u;
static unsigned int sync_controls, sync_queries, async_submits, async_queries;
static unsigned int zero_accepts, partial_accepts, yield_count, underruns;
static unsigned int silent_frames, refill_count;
static int pending, completed, running, paused, cached_valid;
static int fail_poll, errors;
static rfauds2_stats cache;
static pthread_mutex_t audio_lock = PTHREAD_MUTEX_INITIALIZER;
static _Thread_local int locked;
static atomic_int threaded;
int CreateSema(ee_sema_t *semaphore)
{
    assert(semaphore->init_count == 1 && semaphore->max_count == 1);
    return 1;
}
int WaitSema(int id)
{
    assert(id == 1 && !locked);
    assert(pthread_mutex_lock(&audio_lock) == 0);
    locked = 1;
    return 0;
}
int PollSema(int id)
{
    assert(id == 1);
    if (locked || pthread_mutex_trylock(&audio_lock) != 0) return -1;
    locked = 1;
    return 1;
}
int SignalSema(int id)
{
    assert(id == 1 && locked);
    locked = 0;
    assert(pthread_mutex_unlock(&audio_lock) == 0);
    return 0;
}

static void snapshot(void)
{
    memset(&cache, 0, sizeof(cache));
    cache.capacity_frames = CAPACITY;
    cache.queued_frames = queued;
    cache.started = running;
    cache.paused = paused;
    cache.underruns = underruns;
    cache.silent_frames = silent_frames;
    cache.refill_count = refill_count;
    cached_valid = 1;
}
static void consume(unsigned int frames)
{
    unsigned int i;
    if (frames > queued) frames = queued;
    assert(played_frames + frames <= STREAM);
    for (i = 0; i < frames; ++i) {
        played[(played_frames + i)*2] = ring[read_pos*2];
        played[(played_frames + i)*2+1] = ring[read_pos*2+1];
        read_pos = (read_pos+1) % CAPACITY;
    }
    queued -= frames;
    played_frames += frames;
}
static void advance(void)
{
    unsigned int i;
    if (running && !paused) consume(consume_rate);
    if (!pending || completed) return;
    if (delay && --delay) return;
    if (pending == 1) {
        accepted = request_frames;
        if (accepted > CAPACITY-queued) accepted = CAPACITY-queued;
        if (accepted > limit_once) accepted = limit_once;
        limit_once = ~0u;
        if (!accepted) ++zero_accepts;
        else if (accepted < request_frames) ++partial_accepts;
        for (i = 0; i < accepted; ++i) {
            ring[write_pos*2] = request[i*2];
            ring[write_pos*2+1] = request[i*2+1];
            write_pos = (write_pos+1) % CAPACITY;
        }
        queued += accepted;
    }
    completed = 1;
    /* DMA reply becomes visible to the client only when poll collects it. */
}
int RotateThreadReadyQueue(int priority)
{
    assert(priority == 0);
    assert(++yield_count < 2000000);
    advance();
    return 0;
}
void DLog(const char *fmt, ...) { (void)fmt; ++errors; }
static int control(void)
{
    assert(locked);
    assert(pending == 0);
    ++sync_controls;
    snapshot();
    return 0;
}
int rfauds2_bind(void) { return control(); }
int rfauds2_shutdown(void) { return control(); }
int rfauds2_set_latency_ms(u32 latency) { assert(latency == 85); return control(); }
int rfauds2_set_volume(u32 volume) { assert(volume <= RFAUDS2_VOLUME_MAX); return control(); }
int rfauds2_start(void)
{
    control();
    running = 1;
    paused = 0;
    consume(1024); /* two primed SPU2 halves, in the same channel order */
    snapshot();
    return 0;
}
int rfauds2_stop(void) { control(); running = paused = 0; snapshot(); return 0; }
int rfauds2_pause(void) { assert(running && !paused); control(); paused = 1; snapshot(); return 0; }
int rfauds2_resume(void) { assert(running && paused); control(); paused = 0; snapshot(); return 0; }
int rfauds2_reset_stats(void) { control(); underruns = silent_frames = refill_count = 0; snapshot(); return 0; }
int rfauds2_flush(void)
{
    control(); queued = read_pos = write_pos = 0; snapshot(); return 0;
}
int rfauds2_submit_s16_async(const s16 *pcm, u32 frames)
{
    assert(locked);
    assert(!pending && frames > 0 && frames <= RFAUDS2_ASYNC_MAX_FRAMES);
    memcpy(request, pcm, frames * 4);
    request_frames = frames;
    delay = 2;
    pending = 1; completed = 0;
    ++async_submits;
    return 0;
}
int rfauds2_submit_poll(u32 *result)
{
    assert(locked);
    if (atomic_load(&threaded)) advance();
    assert(pending == 1);
    if (!completed) return 0;
    if (fail_poll) { fail_poll = 0; pending = completed = 0; return -9; }
    *result = accepted;
    pending = completed = 0;
    snapshot();
    return 1;
}
int rfauds2_get_stats_async(void)
{
    assert(locked);
    assert(!pending);
    pending = 2; completed = 0; delay = 2;
    ++async_queries;
    return 0;
}
int rfauds2_get_stats_poll(rfauds2_stats *stats)
{
    assert(locked);
    if (atomic_load(&threaded)) advance();
    assert(pending == 2);
    if (!completed) return 0;
    pending = completed = 0;
    snapshot(); *stats = cache;
    return 1;
}
int rfauds2_get_cached_stats(rfauds2_stats *stats)
{
    assert(locked);
    if (!cached_valid) return -1;
    *stats = cache;
    return 0;
}
/* The steady producer is forbidden to enter the synchronous query API. */
int rfauds2_get_stats(rfauds2_stats *stats)
{
    ++sync_queries; (void)stats; assert(!"synchronous occupancy query"); return -1;
}

static void enqueue_impl(unsigned int frames, int wait, int async)
{
    short left[4000], right[4000];
    unsigned int i, origin = expected_frames;
    assert(frames <= 4000 && origin+frames <= STREAM);
    for (i = 0; i < frames; ++i) {
        left[i] = (short)((origin+i)*109u ^ 0x399u);
        right[i] = (short)((origin+i)*731u ^ 0x9825u);
        expected[(origin+i)*2] = left[i];
        expected[(origin+i)*2+1] = right[i];
    }
    expected_frames += frames;
    if (async) Aud_EnqueueAsync(left, right, frames);
    else Aud_Enqueue(left, right, frames, wait);
    /* AudMixBuffer immediately reuses its output: the adapter must own it. */
    memset(left, 0x55, sizeof(left));
    memset(right, 0xaa, sizeof(right));
}
static void enqueue(unsigned int frames, int wait) { enqueue_impl(frames, wait, 0); }
static void drain(void)
{
    AudOutputStatsT stats;
    unsigned int tries = 0;
    for (;;) {
        advance(); Aud_Service();
        assert(Aud_GetOutputStats(&stats));
        if (!stats.queued_ee_frames && !queued) break;
        assert(++tries < 100000);
    }
    assert(played_frames == expected_frames);
    assert(!memcmp(played, expected, played_frames * 4));
}
static void reset_oracle(void)
{
    played_frames = expected_frames = 0;
}
static void *service_thread(void *unused)
{
    (void)unused;
    while (atomic_load(&threaded)) {
        Aud_ServicePending();
        Aud_Service();
        (void)Aud_Available();
        (void)Aud_Buffered();
    }
    return NULL;
}
int main(void)
{
    unsigned int i, controls;
    AudOutputStatsT stats;
    assert(!Aud_IsInitialized());
    assert(Aud_Init(0, 960*25, 4000) == 0);
    assert(Aud_IsInitialized());
    assert(Aud_Available() == CAPACITY);
    Aud_Clearbuff();
    unsigned int queries = async_queries;
    Aud_ServicePending();
    assert(async_queries == queries && !pending);
    enqueue(798, 0);
    assert(pending == 1 && async_queries == queries);
    advance(); advance();
    Aud_ServicePending();
    assert(Aud_GetOutputStats(&stats) && stats.accepted_frames == 798 &&
        stats.submitted_frames == 798 && stats.queued_ee_frames == 0 &&
        stats.pending_services == 1 && !stats.rpc_pending);
    WaitSema(1); Aud_ServicePending(); SignalSema(1);
    assert(async_queries == queries);
    Aud_Clearbuff(); reset_oracle();
    consume_rate = 0;
    enqueue(4000, 0);
    enqueue(2048, 0); /* Fill the larger ring after the two primed halves. */
    for (i = 0; i < 40; ++i) { advance(); Aud_Service(); }
    assert(queued == CAPACITY && !zero_accepts);
    unsigned int at_full = async_submits, stats_at_full = async_queries;
    for (i = 0; i < 40; ++i) {
        advance(); Aud_ServicePending(); Aud_Service();
    }
    assert(async_submits == at_full && async_queries > stats_at_full);
    // A full queue can recover through a stats refresh, even if an
    // admission races or returns a shorter prefix than advertised.
    consume_rate = 173;
    limit_once = 0;
    for (i = 0; i < 16 && !zero_accepts; ++i) { advance(); Aud_Service(); }
    assert(zero_accepts);
    limit_once = 37;
    for (i = 0; i < 16 && !partial_accepts; ++i) { advance(); Aud_Service(); }
    assert(partial_accepts);
    /* Many wraps must preserve every stereo frame exactly once. */
    for (i = 0; i < 80; ++i) {
        enqueue(3071, 0);
        advance(); Aud_BufferedAsyncStart();
    }
    drain();
    assert(zero_accepts && partial_accepts);
    assert(Aud_GetOutputStats(&stats) && stats.backpressure_waits);
    assert(async_submits && async_queries && !sync_queries);
    /* Small legacy blocking packets must start without a second producer. */
    Aud_Clearbuff(); Aud_Play(); reset_oracle();
    enqueue(37, 1); drain();
    assert(played_frames == 37);
    /* Change volume with a pending stats or submit: collect first. */
    Aud_Clearbuff(); reset_oracle(); controls = sync_controls;
    enqueue(4000, 0);
    Aud_Setvol(0x1234);
    assert(sync_controls == controls+1);
    drain();
    /* Explicit pause/clear discard old PCM, then new enqueue restarts. */
    enqueue(4000, 0);
    Aud_Pause();
    assert(!queued && !running && Aud_Buffered() == 0);
    reset_oracle(); enqueue(4000, 0); drain();
    controls = sync_controls;
    for (i = 0; i < 20; ++i) {
        advance(); Aud_Service(); (void)Aud_Available(); (void)Aud_Buffered();
    }
    assert(sync_controls == controls && !sync_queries);
    assert(!errors);
    /* Menu-to-game transition: the old SPU2 stream is running and has
       starved during ROM loading. Reset the stream and ensure that new
       gameplay PCM does not start until the prebuffer threshold. */
    underruns = 17;
    Aud_Clearbuff(); Aud_Play(); reset_oracle();
    assert(!running && !queued && Aud_GetOutputStats(&stats) && !stats.underruns);
    enqueue(798, 0);
    for (i = 0; i < 8; ++i) { advance(); Aud_Service(); }
    assert(queued == 798 && !running);
    enqueue(3200, 0);
    for (i = 0; i < 12; ++i) { advance(); Aud_Service(); }
    assert(running);
    drain();
    // Real starvation followed by new asynchronous gameplay PCM.
    // Do not flush or duplicate anything: pause consumption until enough
    // PCM is queued, then play in exact FIFO order. Mock underrun is injected
    // explicitly (it represents the IOP's actual hardware counter).
    Aud_Clearbuff(); reset_oracle();
    enqueue_impl(4000, 0, 1);
    for (i = 0; i < 40; ++i) { advance(); Aud_Service(); }
    assert(running && !queued);
    // A one-sample underrun (seen in the Trials gameplay capture) must
    // not trigger a 3584-frame prebuffer pause.
    ++underruns; ++silent_frames;
    for (i = 0; i < 8; ++i) { advance(); Aud_Service(); }
    assert(!paused && Aud_GetOutputStats(&stats) && !stats.rebuffer_count);
    // Old small losses outside the short refill window cannot add up
    // to a false rebuffer. The next 511 missing samples are still below
    // the threshold, but one more recent missing sample triggers recovery.
    refill_count += 5; ++underruns; silent_frames += 511;
    for (i = 0; i < 8; ++i) { advance(); Aud_Service(); }
    assert(!paused && Aud_GetOutputStats(&stats) && !stats.rebuffer_count);
    ++underruns; ++silent_frames;
    for (i = 0; i < 8; ++i) { advance(); Aud_Service(); }
    assert(paused && Aud_GetOutputStats(&stats) && stats.rebuffer_count == 1 && stats.rebuffering);
    enqueue_impl(798, 0, 1);
    for (i = 0; i < 8; ++i) { advance(); Aud_Service(); }
    assert(paused && queued == 798);
    enqueue_impl(2394, 0, 1);
    for (i = 0; i < 12; ++i) { advance(); Aud_Service(); }
    assert(paused && queued == 3192);
    enqueue_impl(512, 0, 1);
    for (i = 0; i < 12; ++i) { advance(); Aud_Service(); }
    assert(!paused && Aud_GetOutputStats(&stats) && stats.rebuffer_count == 1 && !stats.rebuffering);
    drain();
    // A blocking caller must be able to drain even a short recovery packet.
    ++underruns; silent_frames += 512;
    for (i = 0; i < 8; ++i) { advance(); Aud_Service(); }
    assert(paused);
    enqueue(37, 1);
    assert(!paused);
    drain();
    Aud_Clearbuff();
    assert(Aud_GetOutputStats(&stats) && !stats.rebuffer_count && !stats.rebuffering);
    /* Half-speed playback expands only asynchronous gameplay PCM.
       Constant opposite stereo channels make the transport oracle exact. */
    Aud_Clearbuff(); reset_oracle();
    short left[2048], right[2048];
    for (i=0;i<2048;i++) { left[i]=123; right[i]=-456; }
    Aud_SetGameRate(AUD_RATE_MIN);
    for (i=0;i<4096;i++) { expected[i*2]=123; expected[i*2+1]=-456; }
    expected_frames=4096;
    Aud_EnqueueAsync(left,right,2048);
    drain();
    assert(Aud_GetOutputStats(&stats) && stats.game_rate_q15==AUD_RATE_MIN &&
           stats.game_input_frames==2048 && stats.game_output_frames==4096);
    Aud_Clearbuff();
    assert(Aud_GetOutputStats(&stats) && stats.game_rate_q15==AUD_RATE_ONE &&
           !stats.game_input_frames && !stats.game_output_frames);
#if SNDBG_LOG
    /* Exercise actual telemetry across a packet edge, then clear the epoch. */
    short before[2] = {-32768, -32768}, after[2] = {32767, 32767};
    Aud_EnqueueAsync(before,before,2);
    Aud_EnqueueAsync(after,after,2);
    assert(Aud_GetOutputStats(&stats) && stats.pcm_in_peak == 65535 &&
        stats.pcm_out_peak == 65535 && stats.pcm_in_large == 1 &&
        stats.pcm_out_large == 1 && stats.pcm_in_edge_large == 1 &&
        stats.pcm_out_edge_large == 1);
    Aud_Clearbuff();
    assert(Aud_GetOutputStats(&stats) && !stats.pcm_in_peak &&
        !stats.pcm_out_large && !stats.pcm_out_edge_large);
#endif
    /* Main producer and I/O helper race at the public boundary. All mock
       protocol progress is inside that boundary during this stress phase. */
    Aud_Clearbuff(); reset_oracle();
    pthread_t helper;
    atomic_store(&threaded, 1);
    assert(pthread_create(&helper, NULL, service_thread, NULL) == 0);
    for (i = 0; i < 50; i++) enqueue(3071, 0);
    Aud_Wait();
    atomic_store(&threaded, 0);
    assert(pthread_join(helper, NULL) == 0);
    drain();
    Aud_Quit(); assert(!Aud_IsInitialized());
    assert(Aud_Available() == 0 && Aud_Buffered() == 0);
    /* A fatal completion is surfaced once and disables the adapter; do
       not overwrite/retry an unknown admission and duplicate audio. */
    assert(Aud_Init(0, 0, 0) == 0);
    enqueue(37, 0);
    while (pending != 1) { advance(); Aud_Service(); }
    fail_poll = 1;
    advance(); advance(); Aud_Service();
    assert(errors == 1 && !Aud_IsInitialized());
    Aud_Service(); assert(errors == 1);
    printf("adapter_test: PASS (prefix retries, source reuse, wrap, controls, concurrent helper/producer, async occupancy, transport failure)\n");
    return 0;
}
