#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "diag_line_queue.h"
int main(void)
{
    DiagLineQueue *q = calloc(1, sizeof(*q));
    assert(q);
    unsigned read = 0, written = 0;
    char line[DIAG_LINE_BYTES], expected[DIAG_LINE_BYTES];
    for (unsigned i=0; i<8192; ++i) {
        snprintf(line, sizeof(line), "[test] record=%u\n", written);
        if (!DiagLinePush(q, line, strlen(line))) {
            assert(q->count == DIAG_LINE_SLOTS);
            snprintf(expected, sizeof(expected), "[test] record=%u\n", read++);
            assert(!strcmp(DiagLineFront(q), expected));
            DiagLinePop(q);
            assert(DiagLinePush(q, line, strlen(line)));
        }
        ++written;
        if (i % 7 == 0) {
            snprintf(expected, sizeof(expected), "[test] record=%u\n", read++);
            assert(!strcmp(DiagLineFront(q), expected));
            DiagLinePop(q);
        }
    }
    while (q->count) {
        snprintf(expected, sizeof(expected), "[test] record=%u\n", read++);
        assert(!strcmp(DiagLineFront(q), expected));
        DiagLinePop(q);
    }
    assert(read == written && q->highwater == DIAG_LINE_SLOTS && !DiagLineFront(q));
    memset(line, 'x', sizeof(line));
    assert(DiagLinePush(q, line, sizeof(line)-1));
    assert(strlen(DiagLineFront(q)) == sizeof(line)-1);
    assert(!DiagLinePush(q, line, sizeof(line)));
    free(q);
    puts("diagnostic line queue: 8192 ordered records, wrap, full, length PASS");
}
