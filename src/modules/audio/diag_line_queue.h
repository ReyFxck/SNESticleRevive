#ifndef DIAG_LINE_QUEUE_H
#define DIAG_LINE_QUEUE_H
#include <string.h>
/* FIFO of complete lines. Single owner; no allocation, filesystem or SIO.
   Full queues are drained by the caller before insertion, never overwritten. */
#define DIAG_LINE_SLOTS 256u
#define DIAG_LINE_BYTES 512u
typedef struct {
    unsigned int read, count, highwater, forced;
    char lines[DIAG_LINE_SLOTS][DIAG_LINE_BYTES];
} DiagLineQueue;
static inline const char *DiagLineFront(const DiagLineQueue *q)
{
    return q->count ? q->lines[q->read] : 0;
}
static inline void DiagLinePop(DiagLineQueue *q)
{
    if (q->count) {
        q->read = (q->read + 1u) % DIAG_LINE_SLOTS;
        --q->count;
    }
}
static inline int DiagLinePush(DiagLineQueue *q, const char *line, unsigned len)
{
    if (q->count == DIAG_LINE_SLOTS || len >= DIAG_LINE_BYTES) return 0;
    char *dst = q->lines[(q->read + q->count) % DIAG_LINE_SLOTS];
    memcpy(dst, line, len);
    dst[len] = 0;
    if (++q->count > q->highwater) q->highwater = q->count;
    return 1;
}
#endif
