#include <assert.h>
#include <stdio.h>
#include <stdint.h>

#include "refill_state.h"

static void test_ping_pong_and_silence_recovery(void)
{
    rfauds2_refill_state state;

    rfauds2_refill_state_init(&state);
    rfauds2_refill_state_start(&state);
    assert(state.active_source == 0u);

    assert(rfauds2_refill_state_complete(&state) == 1);
    assert(state.active_source == 1u);
    assert(rfauds2_refill_state_take_pending(&state) == 0);
    rfauds2_refill_state_mark_ready(&state, 0);

    assert(rfauds2_refill_state_complete(&state) == 1);
    assert(state.active_source == 0u);
    assert(rfauds2_refill_state_take_pending(&state) == 1);

    /* Block 1 misses its deadline: use dedicated silence, never stale PCM. */
    assert(rfauds2_refill_state_complete(&state) == 1);
    assert(state.active_source == RFAUDS2_REFILL_SILENCE_BLOCK);
    assert(rfauds2_refill_state_take_pending(&state) == 0);
    assert(rfauds2_refill_state_take_pending(&state) == -1);

    /* Silence completions do not invent additional real refill requests. */
    assert(rfauds2_refill_state_complete(&state) == 0);
    assert(state.active_source == RFAUDS2_REFILL_SILENCE_BLOCK);
    assert(rfauds2_refill_state_take_pending(&state) == -1);

    rfauds2_refill_state_mark_ready(&state, 1);
    assert(rfauds2_refill_state_complete(&state) == 0);
    assert(state.active_source == 1u);
    assert(rfauds2_refill_state_take_missed(&state) == 2u);
    assert(rfauds2_refill_state_take_missed(&state) == 0u);
}

static void test_stop_restart_and_saturation(void)
{
    rfauds2_refill_state state;

    rfauds2_refill_state_init(&state);
    rfauds2_refill_state_start(&state);
    assert(rfauds2_refill_state_complete(&state) == 1);
    rfauds2_refill_state_stop(&state);
    assert(!state.running);
    assert(state.pending_mask == 0u);
    assert(state.ready_mask == 0u);
    assert(rfauds2_refill_state_complete(&state) == 0);

    rfauds2_refill_state_mark_ready(&state, 0);
    assert(state.ready_mask == 0u);

    state.missed_refills = ~0u;
    rfauds2_refill_state_start(&state);
    assert(state.missed_refills == 0u);
    state.ready_mask = 0;
    state.missed_refills = ~0u;
    assert(rfauds2_refill_state_complete(&state) == 1);
    assert(state.missed_refills == ~0u);
}

/* At a missed deadline both halves can be pending. The pending bit
 * number is not necessarily the chronological order of the PCM stream.
 * The worker must fill the next scheduled half first. */
static void test_both_pending_order(void)
{
    rfauds2_refill_state state;
    rfauds2_refill_state_init(&state);
    rfauds2_refill_state_start(&state);
    assert(rfauds2_refill_state_complete(&state) == 1);
    assert(rfauds2_refill_state_take_pending(&state) == 0);
    rfauds2_refill_state_mark_ready(&state, 0);
    assert(rfauds2_refill_state_complete(&state) == 1);
    assert(state.active_source == 0u);
    /* Delay the worker over both completions. Half 1 is older than 0. */
    assert(rfauds2_refill_state_complete(&state) == 1);
    assert(state.active_source == RFAUDS2_REFILL_SILENCE_BLOCK);
    assert(state.next_real_block == 1u && state.pending_mask == 3u);
    assert(rfauds2_refill_state_take_pending(&state) == 1);
    rfauds2_refill_state_mark_ready(&state, 1);
    assert(rfauds2_refill_state_take_pending(&state) == 0);
    rfauds2_refill_state_mark_ready(&state, 0);
    assert(rfauds2_refill_state_take_pending(&state) == -1);
    assert(rfauds2_refill_state_complete(&state) == 0);
    assert(state.active_source == 1u);
    assert(rfauds2_refill_state_complete(&state) == 1);
    assert(state.active_source == 0u);
    assert(rfauds2_refill_state_take_missed(&state) == 1u);
}

static uint32_t random_state = 0x7358a621u;

static uint32_t next_random(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

/* Model one worker and the DMA interrupt independently. Assign ascending
 * IDs when the worker takes PCM from the ring, not when playback starts.
 * A completion may interrupt the worker before it publishes readiness. */
static void test_randomized_pcm_order(void)
{
    unsigned int trial, event;
    unsigned int played = 0, misses = 0;

    for (trial = 0; trial < 1000u; ++trial) {
        rfauds2_refill_state state;
        unsigned int payload[2] = { 0, 1 };
        unsigned int expected = 0, next_payload = 2;
        int selected = -1;

        rfauds2_refill_state_init(&state);
        rfauds2_refill_state_start(&state);
        for (event = 0; event < 1000u; ++event) {
            if ((next_random() & 3u) == 0u) {
                unsigned int source = state.active_source;
                if (source < RFAUDS2_REFILL_REAL_BLOCKS) {
                    assert(payload[source] == expected++);
                    ++played;
                }
                rfauds2_refill_state_complete(&state);
            } else if (selected < 0) {
                selected = rfauds2_refill_state_take_pending(&state);
                if (selected >= 0)
                    payload[selected] = next_payload++;
            } else {
                rfauds2_refill_state_mark_ready(&state, (unsigned int)selected);
                selected = -1;
            }
        }
        misses += state.missed_refills;
    }

    assert(played > 100000u && misses > 0u);
    printf("RFAuds2 chronological PCM: 1000000 events, %u real blocks, "
           "%u missed deadlines, no reorder\n", played, misses);
}

int main(void)
{
    test_ping_pong_and_silence_recovery();
    test_stop_restart_and_saturation();
    test_both_pending_order();
    test_randomized_pcm_order();
    puts("RFAuds2 refill state machine: OK");
    return 0;
}
