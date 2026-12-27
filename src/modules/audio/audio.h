/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the audio interface for the PlayStation 2 audio backend.
 */

/* EE-side Aud_* API. Both backends accept the existing planar 48 kHz,
 * stereo S16 output from AudMixBuffer. Select AUDIO_BACKEND at build time.
 * RFAuds2 owns PCM until admission is acknowledged; audsrv is retained for
 * comparable baseline builds. Emulated audio policy remains in the core.
 */

#ifndef _AUDIO_H
#define _AUDIO_H

void Aud_Puts(char *format, ...);
int  Aud_Init(int sync, int buffersize, int maxenqueuesamples);

void Aud_Enqueue(short *left, short *right, int size, int wait);
void Aud_Play();
void Aud_Pause();
void Aud_Setvol(unsigned int volume);
void Aud_Clearbuff();
int  Aud_Available();
int  Aud_Buffered();
void Aud_Quit();

void Aud_BufferedAsyncStart();
int  Aud_BufferedAsyncGet();
void Aud_EnqueueAsync(short *left, short *right, int size);
void Aud_Wait();

int  Aud_IsInitialized();
/* Service pending PCM; startup/rebuffer control may issue a synchronous RPC. */
void Aud_Service(void);
/* Opportunistic service: no idle query or synchronous start. */
void Aud_ServicePending(void);
/* Host-only playback step in Q15 (32768 = original PCM). */
void Aud_SetGameRate(unsigned int rate);

typedef struct AudOutputStatsT {
    unsigned int queued_ee_frames, queued_iop_frames;
    unsigned int iop_capacity_frames, iop_min_frames, iop_max_frames;
    unsigned int underruns, silent_frames, backpressure_waits;
    unsigned int missed_refills, iop_refills, iop_started, iop_paused;
    unsigned int submitted_frames, accepted_frames, zero_accepts, partial_accepts;
    unsigned int stats_launches, pending_services, inflight_frames, rpc_pending;
    unsigned int rebuffer_count, rebuffering;
    unsigned int game_rate_q15, game_input_frames, game_output_frames;
    /* Diag-only cumulative 48 kHz input/output step and packet-edge counts. */
    unsigned int pcm_in_peak, pcm_out_peak, pcm_in_large, pcm_out_large;
    unsigned int pcm_in_edge_peak, pcm_out_edge_peak, pcm_in_edge_large, pcm_out_edge_large;
} AudOutputStatsT;
/* Last completed telemetry, no RPC. Returns 0 when unsupported/unavailable. */
int Aud_GetOutputStats(AudOutputStatsT *stats);

#endif /* _AUDIO_H */
