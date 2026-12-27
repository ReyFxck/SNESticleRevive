#include <assert.h>
#include <stdio.h>
#include "audcontinuity.h"

int main(void)
{
    AudPCMContinuity all, split;
    int16_t left[] = { -32768, -32768, 32767, 0, 1 };
    int16_t right[] = { 0, 0, 0, -32768, -32768 };
    AudPCMContinuityReset(&all);
    AudPCMContinuityReset(&split);
    AudPCMContinuityObserve(&all, left, right, 5);
    AudPCMContinuityObserve(&split, left, right, 2);
    AudPCMContinuityObserve(&split, left+2, right+2, 0);
    AudPCMContinuityObserve(&split, left+2, right+2, 3);
    assert(all.frames == 5 && all.peak == 65535 && all.large == 2);
    assert(all.edge_peak == 0 && all.edge_large == 0);
    assert(split.frames == all.frames && split.peak == all.peak && split.large == all.large);
    assert(split.edge_peak == 65535 && split.edge_large == 1);
    AudPCMContinuityReset(&split);
    AudPCMContinuityObserve(&split, left+2, right+2, 1);
    assert(split.frames == 1 && split.large == 0 && split.edge_large == 0);
    puts("Audio PCM continuity diagnostic: OK");
    return 0;
}
