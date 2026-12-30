#ifndef SNES_SA1_BURST_EE_H
#define SNES_SA1_BURST_EE_H

/* Scheduler state used by the R5900 status-wait driver. */
#define SA1_EE_MASTER             512
#define SA1_EE_SCHEDULED          520
#define SA1_EE_EXECUTED           528
#define SA1_EE_LAST_TICKS         544
#define SA1_EE_SLICES             548
#define SA1_EE_HCOUNTER           564
#define SA1_EE_TIMER_MATCH        615
#define SA1_EE_NMI_PENDING        616
#define SA1_EE_CC1_ACTIVE         617
#define SA1_EE_DMA_RUNNING        618
#define SA1_EE_RUNNING            619

#define SA1_BURST_LOW_DELTA         0
#define SA1_BURST_HIGH_DELTA        4
#define SA1_BURST_LIMIT             8
#define SA1_BURST_GRANTED          12
#define SA1_BURST_STATUS           16
#define SA1_BURST_VALUE            20

#define SA1_BW_MOVE_SOURCE         24
#define SA1_BW_MOVE_DESTINATION    28
#define SA1_BW_MOVE_STEP           32
#define SA1_BW_MOVE_COPIED         36

#endif
