/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Implements the sn65816 assembly path for SNES CPU emulation.
 */

#include "sncpudefs.h"
#include "ps2reg.h"

/* The ordinary-cartridge specialization keeps SA-1 bookkeeping out of its
   hot path. The dedicated SA-1 and recording S-CPU variants avoid
   runtime side selection and cache their line-clock base per entry. */
#ifndef SNCPU_ASM_EXECUTE
#define SNCPU_ASM_EXECUTE SNCPUExecute_ASM
#endif
#ifndef SNCPU_ASM_OPTABLE
#define SNCPU_ASM_OPTABLE _SNCPU_OpTable
#endif

		.file		1 "sn65816.S"
	.text
	.p2align	3
	.globl 		SNCPU_ASM_EXECUTE
        .globl		SNCPU_ASM_OPTABLE
#if !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_SA1) && !defined(SNCPU_ASM_VARIANT_HOST)
	.globl		SNCPUExecute_ASM_SA1
#endif
#if defined(SNCPU_ASM_VARIANT_SA1)
        .globl SNCPU_ASM_SA1_BURST
#endif

		.set noreorder
		.set noat

// cpu structure offsets

#define SNCPU_rA  			0(R_pCpu)
#define SNCPU_rX  			2(R_pCpu)
#define SNCPU_rY  			4(R_pCpu)
#define SNCPU_rS  			6(R_pCpu)
#define SNCPU_rP  			8(R_pCpu)
#define SNCPU_rE  			9(R_pCpu)
#define SNCPU_rDP  			10(R_pCpu)
#define SNCPU_rPC  			12(R_pCpu)
#define SNCPU_rDB  			16(R_pCpu)

#define SNCPU_Cycles 		20(R_pCpu)
#define SNCPU_Counter0 		24(R_pCpu)
#define SNCPU_Counter1 		28(R_pCpu)
#define SNCPU_Counter2 		32(R_pCpu)
#define SNCPU_Counter3 		36(R_pCpu)
#define SNCPU_pUserData		40(R_pCpu)

#define SNCPU_nAbortCycles	44(R_pCpu)
#define SNCPU_bRunning      48(R_pCpu)
#define SNCPU_uSignal       49(R_pCpu)
#define SNCPU_uNmiDmaDelay  50(R_pCpu)
#define SNCPU_uIrqPending   51(R_pCpu)
#define SNCPU_uOpenBus      52(R_pCpu)
#define SNCPU_uCpuCycleCount 56(R_pCpu)

#define SNCPU_MemIO			60

#define SNCPU_pMem			(SNCPU_MemIO+0)
#define SNCPU_ReadTrap		(SNCPU_MemIO+4)
#define SNCPU_WriteTrap		(SNCPU_MemIO+8)
#define SNCPU_uBankCycle	(SNCPU_MemIO+12)
#define SNCPU_bRAM			(SNCPU_MemIO+13)
#define SNCPU_uSA1Bus		(SNCPU_MemIO+14)

// temporary storage on stack

#define SP_RA0   	0x50(sp)
#define SP_RA1   	0x54(sp)
#define SP_PCBank  	0x58(sp)
#define SP_SaveTrap 0x5C(sp)

#define SP_Save0   	0x60(sp)
#define SP_Save1   	0x64(sp)
#define SP_Save2   	0x68(sp)
#define SP_Save3   	0x6C(sp)
#define SP_Save4   	0x70(sp)

#define SP_SA1Track 0x74(sp)
#define SP_SA1ClockBase 0x74(sp) /* dedicated variants only */
#define SP_SA1Exec  0x7C(sp)
#define SP_SA1RomEnd  0x80(sp)
#define SP_SA1IramEnd 0x84(sp)
#define SP_SA1PCType  0x88(sp)
#define SP_WrapAddr   0x8C(sp) /* survives nested read trap spills */
#if defined(SNCPU_ASM_VARIANT_SA1)
#include "../core/snsa1math_ee.h"
#include "../core/snsa1burst_ee.h"
#define SP_SA1Burst 0x98(sp)
#define SP_SA1BWEnd 0x9C(sp)
#define SNCPU_STACK_SIZE 0xC0
#define SP_HostGP 0x90(sp)
#define SP_SA1Math0 0xA0(sp)
#define SP_SA1Math1 0xA8(sp)
#define SP_SA1Math2 0xB0(sp)
#elif defined(SNCPU_ASM_VARIANT_HOST)
#define SNCPU_STACK_SIZE 0xA0
#define SP_HostGP 0x90(sp)
#else
#define SNCPU_STACK_SIZE 0x90
#endif

#define SP_Data0   	0x78(sp)
#define SP_Data1   	0x79(sp)
#define SP_Data2   	0x7A(sp)
#define SP_Data3   	0x7B(sp)

// register definitions

// these registers must S0-S7
// they are not saved during a trap function

// pointer to current cpu state
#define	R_pCpu			$16

// address/data for mem i/o
#define R_Addr			$17

// decomposed flags
#define R_fN			$18
#define R_fZ			$19
#define R_fC			$20

// temporary registers for instruction processing
#define R_t0			$21
#define R_t1			$22
#define R_t2			$23

// these registers are saved/restored when a trap function is called
// t0-t2 are reserved

#define R_Cycles		$2
#define R_PC			$3
#define R_A				$4
#define R_X				$5
#define R_Y				$6
#define R_S				$7

#define R_PCCount		$11
#define R_P				$12
#define R_DP			$13
#define R_DB			$14
#define R_pOpTable		$15
#define R_Data			$24
#define R_DPMASK		$25

#define R_PCCycles		$30
#define R_CpuCycle		$1

#define SNCPU_OP(_opcode)  	\
		op_##_opcode:

#define SNCPU_OPTABLE_BEGIN()  SNCPU_ASM_OPTABLE:
#define SNCPU_OPTABLE_OP(_opcode)  .word op_##_opcode
#define SNCPU_OPTABLE_END()

#define SNCPU_SUBCYCLES(_nCycles)		\
		addiu	R_CpuCycle,R_CpuCycle,_nCycles	;\
		addiu	R_Cycles,R_Cycles, -(_nCycles * SNCPU_CYCLE_FAST)
//#define SNCPU_SUBCYCLES(_nCycles)

/* Shared-bus event: end clock [15:0], fast [16], bytes [18:17], device [20:19]. */
#if defined(SNCPU_ASM_VARIANT_PLAIN) || defined(SNCPU_ASM_VARIANT_SA1)
#define SNCPU_SA1_TRACK(_addr,_cycles,_bytes)
#define SNCPU_SA1_TRACK_PC(_addr,_cycles,_bytes)
#else
#if defined(SNCPU_ASM_VARIANT_HOST)
#define SNCPU_HOST_EVENT_CLOCK() \
        lw t2,SP_SA1ClockBase ;\
        subu t2,t2,R_Cycles ;
#define SNCPU_HOST_RECORD_GUARD()
#else
#define SNCPU_HOST_EVENT_CLOCK() \
        lw t2,SNCPU_Counter2 ;\
        subu t2,t2,R_Cycles ;\
        lw t0,SNCPU_nAbortCycles ;\
        subu t2,t2,t0 ;
#define SNCPU_HOST_RECORD_GUARD() \
        lw t0,SP_SA1Track ;\
        beq t0,zr,99f ;
#endif

#if defined(SNCPU_ASM_VARIANT_HOST)
/* The recording S-CPU owns the count until a C call or interpreter exit.
   The caller's ABI global pointer must be restored before any C code runs. */
#define SNCPU_HOST_APPEND_PACKED() \
        sltiu t0,gp,256 ;\
        bne t0,zr,98f ;\
        sll t1,gp,2 ;\
        lui t0,%hi(g_SNCPU_SA1BusDroppedEvents) ;\
        lw t1,%lo(g_SNCPU_SA1BusDroppedEvents)(t0) ;\
        addiu t1,t1,1 ;\
        b 99f ;\
        sw t1,%lo(g_SNCPU_SA1BusDroppedEvents)(t0) ;\
98:     lui t0,%hi(g_SNCPU_SA1BusEventInfo) ;\
        addu t0,t0,t1 ;\
        sw t2,%lo(g_SNCPU_SA1BusEventInfo)(t0) ;\
        addiu gp,gp,1 ;
#define SNCPU_HOST_FLUSH_EVENTS() \
        lui t2,%hi(g_SNCPU_SA1BusEventCount) ;\
        sw gp,%lo(g_SNCPU_SA1BusEventCount)(t2) ;\
        ld gp,SP_HostGP ;
#define SNCPU_HOST_RELOAD_EVENTS() \
        lui t2,%hi(g_SNCPU_SA1BusEventCount) ;\
        lw gp,%lo(g_SNCPU_SA1BusEventCount)(t2) ;
#else
#define SNCPU_HOST_APPEND_PACKED() \
		lui t0,%hi(g_SNCPU_SA1BusEventCount) ;\
		lw t1,%lo(g_SNCPU_SA1BusEventCount)(t0) ;\
		sltiu t0,t1,256 ;\
		bne t0,zr,98f ;\
		nop ;\
		lui t0,%hi(g_SNCPU_SA1BusDroppedEvents) ;\
		lw t1,%lo(g_SNCPU_SA1BusDroppedEvents)(t0) ;\
		addiu t1,t1,1 ;\
		b 99f ;\
		sw t1,%lo(g_SNCPU_SA1BusDroppedEvents)(t0) ;\
98:     sll t1,t1,2 ;\
		lui t0,%hi(g_SNCPU_SA1BusEventInfo) ;\
		addiu t0,t0,%lo(g_SNCPU_SA1BusEventInfo) ;\
		addu t0,t0,t1 ;\
		sw t2,0(t0) ;\
		srl t1,t1,2 ;\
		addiu t1,t1,1 ;\
		lui t0,%hi(g_SNCPU_SA1BusEventCount) ;\
		sw t1,%lo(g_SNCPU_SA1BusEventCount)(t0) ;
#endif

#define SNCPU_SA1_APPEND_EVENT(_cycles,_bytes) \
		sltiu t1,_cycles,SNCPU_CYCLE_SLOW ;\
		ori t1,t1,(_bytes<<1) ;\
		sll t1,t1,16 ;\
		sll t0,t0,19 ;\
		or t1,t1,t0 ;\
        SNCPU_HOST_EVENT_CLOCK() \
		andi t2,t2,0xFFFF ;\
		or t2,t2,t1 ;\
        SNCPU_HOST_APPEND_PACKED()

#define SNCPU_SA1_TRACK(_addr,_cycles,_bytes) \
        SNCPU_HOST_RECORD_GUARD() \
		srl t0,_addr,SNCPU_BANK_SHIFT ;\
		andi t0,t0,0x7FF ;\
		lui t1,%hi(g_SNCPU_SA1HostBusPage) ;\
		addiu t1,t1,%lo(g_SNCPU_SA1HostBusPage) ;\
		addu t0,t0,t1 ;\
		lbu t0,0(t0) ;\
		beq t0,zr,99f ;\
		addiu t1,zr,SNCPU_SA1_BUS_MIX_HIGH ;\
		bne t0,t1,97f ;\
		andi t1,_addr,0xF800 ;\
		addiu t0,zr,0x3000 ;\
		bne t1,t0,99f ;\
		addiu t0,zr,SNCPU_SA1_BUS_IRAM ;\
97:     SNCPU_SA1_APPEND_EVENT(_cycles,_bytes) \
99:

/* Mapped instruction pages keep their bus device until Fetch8Update. */
#if defined(SNCPU_ASM_VARIANT_HOST)
#define SNCPU_SA1_TRACK_PC(_addr,_cycles,_bytes) \
        lw t0,SP_SA1PCType ;\
        beq t0,zr,99f ;\
        addiu t1,zr,SNCPU_SA1_BUS_MIX_HIGH ;\
        bne t0,t1,97f ;\
        nop ;\
        lwu t1,SP_PCBank ;\
        subu t1,R_PC,t1 ;\
        addiu t1,t1,-_bytes ;\
        andi t1,t1,0xF800 ;\
        addiu t0,zr,0x3000 ;\
        bne t1,t0,99f ;\
        addiu t0,zr,SNCPU_SA1_BUS_IRAM ;\
97:     SNCPU_SA1_APPEND_EVENT(_cycles,_bytes) \
99:
#else
#define SNCPU_SA1_TRACK_PC(_addr,_cycles,_bytes) \
		lw t0,SP_SA1PCType ;\
		beq t0,zr,99f ;\
		addiu t1,zr,SNCPU_SA1_BUS_MIX_HIGH ;\
		bne t0,t1,97f ;\
		andi t1,_addr,0xF800 ;\
		addiu t0,zr,0x3000 ;\
		bne t1,t0,99f ;\
		addiu t0,zr,SNCPU_SA1_BUS_IRAM ;\
97:     SNCPU_SA1_APPEND_EVENT(_cycles,_bytes) \
99:
#endif
#endif

#if defined(SNCPU_ASM_VARIANT_PLAIN) || defined(SNCPU_ASM_VARIANT_HOST)

#define SNCPU_SA1_PENALTY(_addr,_cycles)
#define SNCPU_SA1_ROM_PENALTY(_cycles)
#define SNCPU_SA1_IRAM_PENALTY()
#define SNCPU_SA1_JUMP_PENALTY()
#define SNCPU_SA1_BRANCH_PENALTY()

#else

#if defined(SNCPU_ASM_VARIANT_SA1)
#define SNCPU_SA1_EXEC_GUARD(_label)
#else
#define SNCPU_SA1_EXEC_GUARD(_label) \
		lw		t0,SP_SA1Exec				;\
		beq		t0,zr,_label				;\
		nop						;
#endif

/* Pre-expanded penalty bytes avoid C callbacks. Mixed-page tests must
   preserve t2, which can be the caller's access-cycle argument. */
#define SNCPU_SA1_PENALTY(_addr,_cycles) \
		SNCPU_SA1_EXEC_GUARD(90f)			\
		srl		t0,_addr,SNCPU_BANK_SHIFT		;\
		sll		t0,t0,4					;\
		addu		t0,t0,R_pCpu				;\
		lbu		t0,SNCPU_uSA1Bus(t0)			;\
		beq		t0,zr,90f				;\
		nop						;\
		sltiu		t1,t0,SNCPU_SA1_BUS_MIX_LOW		;\
		bne		t1,zr,94f				;\
		nop						;\
		addiu		t1,zr,SNCPU_SA1_BUS_MIX_LOW		;\
		bne		t0,t1,92f				;\
		andi		t1,_addr,SNCPU_BANK_MASK		;\
		sltiu		t0,t1,0x0800				;\
		beq		t0,zr,90f				;\
		addiu		t0,zr,SNCPU_SA1_BUS_IRAM		;\
		b		94f					;\
		nop						;\
92:		sltiu		t0,t1,0x1000				;\
		bne		t0,zr,90f				;\
		nop						;\
		sltiu		t0,t1,0x1800				;\
		beq		t0,zr,90f				;\
		addiu		t0,zr,SNCPU_SA1_BUS_IRAM		;\
94:		lw		t1,SNCPU_Counter2			;\
		subu		t1,t1,R_Cycles				;\
		subu		t1,t1,_cycles				;\
        lw t2,SNCPU_nAbortCycles ;\
        subu t1,t1,t2 ;\
		sltiu t2,t1,SNCPU_SA1_BUS_UNIT_MAX ;\
		beq t2,zr,90f ;\
		sll t2,t0,12 ;\
		sll t0,t0,11 ;\
		addu t0,t0,t2 ;\
		lui t2,%hi(g_SNCPU_SA1BusPenaltyUnits) ;\
		addu t0,t0,t2 ;\
		addiu t0,t0,%lo(g_SNCPU_SA1BusPenaltyUnits) ;\
		addu t0,t0,t1 ;\
		lbu t0,0(t0) ;\
		beq		t0,zr,90f				;\
		nop						;\
		subu		R_Cycles,R_Cycles,t0			;\
		sltiu		t1,t0,(SNCPU_CYCLE_FAST*2)		;\
		addiu		t2,zr,2					;\
		subu		t1,t2,t1				;\
		lui		t2,%hi(g_SNCPU_SA1BusConflictTicks)	;\
		lw		t0,%lo(g_SNCPU_SA1BusConflictTicks)(t2)	;\
		addu		t0,t0,t1				;\
		sw		t0,%lo(g_SNCPU_SA1BusConflictTicks)(t2)	;\
90:

/* SA-1 control-flow timing: odd PRG-ROM branch targets and PRG-ROM
   jump/return destinations consume one additional SA-1 tick. */
/* Keep the invariant line-clock base across direct accesses; a C trap can
   change the abort budget, so refresh after restoring the architecture. */
#if defined(SNCPU_ASM_VARIANT_SA1)
#define SNCPU_SA1_ACCESS_CLOCK(_end,...) \
		lw t1,_end ;\
		subu t0,gp,R_Cycles ;\
		__VA_ARGS__
#else
#define SNCPU_SA1_ACCESS_CLOCK(_end,...) \
		lw t0,SNCPU_Counter2 ;\
		subu t0,t0,R_Cycles ;\
		lw t1,SNCPU_nAbortCycles ;\
		subu t0,t0,t1 ;\
		__VA_ARGS__ \
		lw t1,_end ;
#endif

/* Direct-access penalty paths avoid repeated bus classification. */
#if defined(SNCPU_SA1_ROM_EMPTY)
/* The dispatcher admits this image only when the finalized ROM row is
   empty or entirely behind the next SA-1 bus access. I-RAM and BW-RAM
   contention, all bus charges and control-flow timing remain active. */
#define SNCPU_SA1_ROM_PENALTY(_cycles)
#else
#define SNCPU_SA1_ROM_PENALTY(_cycles) \
		SNCPU_SA1_EXEC_GUARD(85f)			\
		SNCPU_SA1_ACCESS_CLOCK(SP_SA1RomEnd,subu t0,t0,_cycles ;) \
		sltu t1,t0,t1 ;\
		beq		t1,zr,85f				;\
		nop						;\
		lui		t1,%hi(g_SNCPU_SA1BusPenaltyUnits)	;\
		addiu		t1,t1,%lo(g_SNCPU_SA1BusPenaltyUnits)	;\
		addiu		t1,t1,(SNCPU_SA1_BUS_ROM*SNCPU_SA1_BUS_UNIT_MAX) ;\
		addu		t1,t1,t0				;\
		lbu		t0,0(t1)				;\
		beq		t0,zr,85f				;\
		nop						;\
		subu		R_Cycles,R_Cycles,t0			;\
		lui		t1,%hi(g_SNCPU_SA1BusConflictTicks)	;\
		lw		t0,%lo(g_SNCPU_SA1BusConflictTicks)(t1)	;\
		addiu		t0,t0,1					;\
		sw		t0,%lo(g_SNCPU_SA1BusConflictTicks)(t1)	;\
85:
#endif

#define SNCPU_SA1_IRAM_PENALTY() \
		SNCPU_SA1_ACCESS_CLOCK(SP_SA1IramEnd,addiu t0,t0,-SNCPU_CYCLE_FAST ;) \
		sltu t1,t0,t1 ;\
		beq		t1,zr,86f				;\
		nop						;\
		lui		t1,%hi(g_SNCPU_SA1BusPenaltyUnits)	;\
		addiu		t1,t1,%lo(g_SNCPU_SA1BusPenaltyUnits)	;\
		addiu		t1,t1,(SNCPU_SA1_BUS_IRAM*SNCPU_SA1_BUS_UNIT_MAX) ;\
		addu		t1,t1,t0				;\
		lbu		t0,0(t1)				;\
		beq		t0,zr,86f				;\
		nop						;\
		subu		R_Cycles,R_Cycles,t0			;\
		sltiu		t1,t0,(SNCPU_CYCLE_FAST*2)		;\
		addiu		t2,zr,2					;\
		subu		t1,t2,t1				;\
		lui		t2,%hi(g_SNCPU_SA1BusConflictTicks)	;\
		lw		t0,%lo(g_SNCPU_SA1BusConflictTicks)(t2)	;\
		addu		t0,t0,t1				;\
		sw		t0,%lo(g_SNCPU_SA1BusConflictTicks)(t2)	;\
86:

#if defined(SNCPU_ASM_VARIANT_SA1)
/* Direct BW-RAM transfers already know their bus. Its penalty row also
   covers the preceding tick of each two-tick access. The high byte of a
   word must query the clock after both the low byte and its penalty. */
#define SNCPU_SA1_BW_CYCLES(_bytes) \
        lw t1,SP_SA1BWEnd ;\
        subu t0,gp,R_Cycles ;\
        sltu t1,t0,t1 ;\
        beq t1,zr,84f ;\
        addiu R_Cycles,R_Cycles,-(2*SNCPU_CYCLE_FAST*_bytes) ;\
        la t1,g_SNCPU_SA1BusPenaltyUnits+(SNCPU_SA1_BUS_BWRAM*SNCPU_SA1_BUS_UNIT_MAX) ;\
        addu t1,t1,t0 ;\
        lbu t2,0(t1) ;\
        .if _bytes == 2 ;\
        addu t0,t0,t2 ;\
        lw t1,SP_SA1BWEnd ;\
        addiu t0,t0,(2*SNCPU_CYCLE_FAST) ;\
        sltu t1,t0,t1 ;\
        beq t1,zr,83f ;\
        nop ;\
        la t1,g_SNCPU_SA1BusPenaltyUnits+(SNCPU_SA1_BUS_BWRAM*SNCPU_SA1_BUS_UNIT_MAX) ;\
        addu t1,t1,t0 ;\
        lbu t0,0(t1) ;\
        addu t2,t2,t0 ;\
        .endif ;\
83:     beq t2,zr,84f ;\
        subu R_Cycles,R_Cycles,t2 ;\
        srl t0,t2,4 ;\
        sll t0,t0,1 ;\
        lui t1,%hi(g_SNCPU_SA1BusConflictTicks) ;\
        lw t2,%lo(g_SNCPU_SA1BusConflictTicks)(t1) ;\
        addiu t0,t0,2 ;\
        addu t2,t2,t0 ;\
        sw t2,%lo(g_SNCPU_SA1BusConflictTicks)(t1) ;\
84:

/* Resolve an ordinary BW-RAM word once. Preserve its logical offset
   for write protection. Bitmap mode, mapping edges and mirrored wraps
   need the individual byte handlers. */
#define SNCPU_SA1_BW_WORD_ADDR(_slow,_other) \
        srl t0,R_Addr,16 ;\
        addiu t1,t0,-0x40 ;\
        sltiu t1,t1,0x20 ;\
        beq t1,zr,81f ;\
        andi t2,R_Addr,0xffff ;\
        xori t2,t2,0xffff ;\
        beq t2,zr,_slow ;\
        sll t0,R_Addr,14 ;\
        b 82f ;\
        srl t0,t0,14 ;\
81:     andi t0,t0,0xff7f ;\
        sltiu t1,t0,0x40 ;\
        beq t1,zr,_slow ;\
        addiu t0,t2,-0x6000 ;\
        sltiu t1,t0,0x1fff ;\
        beq t1,zr,_other ;\
        lui t2,%hi(g_SNCPU_SA1BWRAMMap) ;\
        lw t2,%lo(g_SNCPU_SA1BWRAMMap)(t2) ;\
        andi t1,t2,0x80 ;\
        bne t1,zr,_slow ;\
        andi t2,t2,0x1f ;\
        sll t2,t2,13 ;\
        or t0,t0,t2 ;\
82:     lui t2,%hi(g_SNCPU_SA1BWRAMMask) ;\
        lw t2,%lo(g_SNCPU_SA1BWRAMMask)(t2) ;\
        bltz t2,_slow ;\
        and t1,t0,t2 ;\
        beq t1,t2,_slow ;\
        lui t2,%hi(g_SNCPU_SA1BWRAM) ;\
        lw t2,%lo(g_SNCPU_SA1BWRAM)(t2) ;\
        beq t2,zr,_slow ;\
        addu t1,t1,t2
#endif

#define SNCPU_SA1_JUMP_PENALTY() \
		SNCPU_SA1_EXEC_GUARD(88f)			\
		lwu		t0,SP_PCBank				;\
		subu		t0,R_PC,t0				;\
		srl		t1,t0,SNCPU_BANK_SHIFT			;\
		sll		t1,t1,4					;\
		addu		t1,t1,R_pCpu				;\
		lbu		t1,SNCPU_uSA1Bus(t1)			;\
		addiu		t2,zr,SNCPU_SA1_BUS_ROM		;\
		bne		t1,t2,88f				;\
		nop						;\
		addiu		R_CpuCycle,R_CpuCycle,1		;\
		addiu		R_Cycles,R_Cycles,-SNCPU_CYCLE_FAST	;\
88:

#define SNCPU_SA1_BRANCH_PENALTY() \
		SNCPU_SA1_EXEC_GUARD(87f)			\
		lwu		t0,SP_PCBank				;\
		subu		t0,R_PC,t0				;\
		andi		t1,t0,1					;\
		beq		t1,zr,87f				;\
		srl		t1,t0,SNCPU_BANK_SHIFT			;\
		sll		t1,t1,4					;\
		addu		t1,t1,R_pCpu				;\
		lbu		t1,SNCPU_uSA1Bus(t1)			;\
		addiu		t2,zr,SNCPU_SA1_BUS_ROM		;\
		bne		t1,t2,87f				;\
		nop						;\
		addiu		R_CpuCycle,R_CpuCycle,1		;\
		addiu		R_Cycles,R_Cycles,-SNCPU_CYCLE_FAST	;\
87:

#endif /* SA-1-side penalty variant */

#define SNCPU_ENDOP_TIMED(_nCycles)		\
		addiu	R_CpuCycle,R_CpuCycle,_nCycles	;\
		j		_SNCPUExecute_Loop	;	\
		addiu	R_Cycles,R_Cycles, -(_nCycles * SNCPU_CYCLE_FAST)	\

/* Most memory opcodes already paid every cycle in their helpers.  Keep
   the zero-tail dispatch compact; nonzero tails retain the old charge. */
#define SNCPU_ENDOP(_nCycles) SNCPU_ENDOP_##_nCycles
#define SNCPU_ENDOP_0 j _SNCPUExecute_Loop ; nop
#define SNCPU_ENDOP_1 SNCPU_ENDOP_TIMED(1)
#define SNCPU_ENDOP_2 SNCPU_ENDOP_TIMED(2)
#define SNCPU_ENDOP_3 SNCPU_ENDOP_TIMED(3)

#define SNCPU_ABORTOP() \
		j		_SNCPUExecute_Abort	;\
        nop

#define SNCPU_OP_ALL(_Opcode) \
	SNCPU_OP(0x0##_Opcode)	\
	SNCPU_OP(0x1##_Opcode)	\
	SNCPU_OP(0x2##_Opcode)	\
	SNCPU_OP(0x3##_Opcode)	\
	SNCPU_OP(0x4##_Opcode)

#define SNCPU_OP_E0(_Opcode) \
	SNCPU_OP(0x0##_Opcode)	\
	SNCPU_OP(0x1##_Opcode)	\
	SNCPU_OP(0x2##_Opcode)	\
	SNCPU_OP(0x3##_Opcode)	\

#define SNCPU_OP_E1(_Opcode) \
	SNCPU_OP(0x4##_Opcode)

#define SNCPU_OP_X0(_Opcode) \
	SNCPU_OP(0x0##_Opcode)	\
	SNCPU_OP(0x2##_Opcode)	\

#define SNCPU_OP_X1E1(_Opcode) \
	SNCPU_OP(0x1##_Opcode)	\
	SNCPU_OP(0x3##_Opcode)	\
	SNCPU_OP(0x4##_Opcode)

#define SNCPU_ADD(_dest, _src) 		addu	_dest,_dest,_src
#define SNCPU_SUB(_dest, _src) 		subu	_dest,_dest,_src
#define SNCPU_AND(_dest, _src) 		and		_dest,_dest,_src
#define SNCPU_OR(_dest, _src) 		or		_dest,_dest,_src
#define SNCPU_XOR(_dest, _src) 		xor		_dest,_dest,_src
#define SNCPU_SHR(_dest, _src) 		srlv	_dest,_dest,_src
#define SNCPU_SHL(_dest, _src) 		sllv	_dest,_dest,_src

#define SNCPU_ADDI(_dest, _src) 	addiu	_dest,_dest,_src
#define SNCPU_SUBI(_dest, _src) 	addiu	_dest,_dest,-(_src)
#define SNCPU_ANDI(_dest, _src) 	andi	_dest,_dest,_src
#define SNCPU_ORI(_dest, _src) 	    ori		_dest,_dest,_src
#define SNCPU_XORI(_dest, _src)    	xori	_dest,_dest,_src
#define SNCPU_SHRI(_dest, _src)    	srl		_dest,_dest,_src
#define SNCPU_SRAI(_dest, _src)    	sra		_dest,_dest,_src
#define SNCPU_SHLI(_dest, _src)    	sll		_dest,_dest,_src
#define SNCPU_NOT16(_dest)    		xori	_dest,_dest,0xFFFF
#define SNCPU_NOT8(_dest)    		xori	_dest,_dest,0xFF

// R_DPMASK packs the indexed-address mask in bits 0..15, the direct-page
// timing penalty in bits 16..23, and the emulation page base in bits 24..31.
#define SNCPU_WRAP_DP_INDEX(_dest) \
		and		_dest,_dest,R_DPMASK	;\
		srl		t0,R_DPMASK,16		;\
		andi	t0,t0,0xFF00		;\
		or		_dest,_dest,t0

#define SNCPU_DP_PENALTY() \
		srl		t0,R_DPMASK,16		;\
		andi	t0,t0,0x00FF		;\
		sltu	t1,zr,t0			;\
		addu	R_CpuCycle,R_CpuCycle,t1	;\
		subu	R_Cycles,R_Cycles,t0

#define SNCPU_INDEX_READ_PENALTY(_base,_index) \
		andi	t0,R_P,SNCPU_FLAG_X	;\
		beq		t0,zr,1f			;\
		addu	t1,_base,_index		;\
		xor		t0,t1,_base			;\
		andi	t0,t0,0xFF00			;\
		beq		t0,zr,2f			;\
		nop							;\
1:		addiu	R_CpuCycle,R_CpuCycle,1		;\
		addiu	R_Cycles,R_Cycles,-SNCPU_CYCLE_FAST ;\
2:

#define SNCPU_ADC8(_dest,_src)					\
		jal		_SNCPU_ADC8						;\
        move t0,R_t2

#define SNCPU_ADC16(_dest,_src)					\
		jal		_SNCPU_ADC16					;\
        move t0,R_t2

#define SNCPU_SBC8(_dest,_src)					\
		jal		_SNCPU_SBC8						;\
        move t0,R_t2

#define SNCPU_SBC16(_dest,_src)					\
		jal		_SNCPU_SBC16					;\
        move t0,R_t2

/* Stop at this instruction boundary when an asserted IRQ becomes unmasked.
   Save the cycles following the instruction so the outer scheduler vectors
   immediately rather than waiting until the next scanline slice. */
#define SNCPU_CHECKIRQ(_TailCycles) \
		lbu		t0,SNCPU_uSignal					;\
		andi	t0,t0,SNCPU_SIGNAL_IRQ			;\
		beq		t0,zr,9f						;\
		andi	t1,R_P,SNCPU_FLAG_I				;\
		bne		t1,zr,9f						;\
		addiu	t2,R_Cycles,-((_TailCycles) * SNCPU_CYCLE_FAST) ;\
		blez	t2,9f							;\
		nop									;\
		sw		R_Cycles,SNCPU_nAbortCycles				;\
		move	R_Cycles,zr						;\
9:

#define SNCPU_SETFLAG_I()   		ori		R_P,R_P,SNCPU_FLAG_I
#define SNCPU_CLRFLAG_I()   						\
		andi 	R_P,R_P,SNCPU_FLAG_I^0xFFFF	;\
		SNCPU_CHECKIRQ(1)
#define SNCPU_SETFLAG_D()   		ori		R_P,R_P,SNCPU_FLAG_D
#define SNCPU_CLRFLAG_D()   		andi 	R_P,R_P,SNCPU_FLAG_D^0xFFFF

#define SNCPU_SETFLAG_Z8(_src)   	sll		R_fZ,_src,8
#define SNCPU_SETFLAG_Z16(_src)   	sll		R_fZ,_src,0
#define SNCPU_SETFLAG_N8(_src)   	sll		R_fN,_src,8
#define SNCPU_SETFLAG_N16(_src)   	sll		R_fN,_src,0
#define SNCPU_SETFLAG_C(_src)   	andi	R_fC,_src,1
#define SNCPU_GETFLAG_C(_dest)   	andi	_dest,R_fC,1
#define SNCPU_SETFLAGI_C(_src)   	ori		R_fC,zr,1&(_src)

#define SNCPU_GETFLAG_V(_dest)   	andi	_dest,R_P,SNCPU_FLAG_V
#define SNCPU_GETFLAG_N(_dest)   	andi	_dest,R_fN,0x8000
#define SNCPU_GETFLAG_Z(_dest)   	\
		andi	R_fZ,R_fZ,0xFFFF	;\
        sltiu	_dest,R_fZ,1		;\

#define SNCPU_GETFLAG_E(_dest)   	lbu		_dest,SNCPU_rE
#define SNCPU_SETFLAG_E(_src)   	\
		jal		_SNCPU_UpdateOpTable	   ;\
		sb		_src,SNCPU_rE

#define SNCPU_SETFLAGI_V(_src)   					\
        andi	R_P,R_P,SNCPU_FLAG_V ^ 0xFFFF  ;	\
        or		R_P,R_P,(_src) << 6

#define SNCPU_SETFLAG_V(_src)   					\
		andi	t0,_src,1 					   ;	\
        andi	R_P,R_P,SNCPU_FLAG_V ^ 0xFFFF  ;	\
        sll		t0,t0,6						   ;	\
        or		R_P,R_P,t0

#define SNCPU_BREAK_TRUE(_reg)  	bne		_reg,zr,_SNCPUExecute_Loop
#define SNCPU_BREAK_FALSE(_reg)  	beq		_reg,zr,_SNCPUExecute_Loop

#define SNCPU_SET_X16(_src)   		andi	R_X,_src,0xFFFF
#define SNCPU_SET_Y16(_src)   		andi	R_Y,_src,0xFFFF
#define SNCPU_SET_X8(_src)   		andi	R_X,_src,0xFF
#define SNCPU_SET_Y8(_src)   		andi	R_Y,_src,0xFF
#define SNCPU_SET_A16(_src)   		andi	R_A,_src,0xFFFF
#define SNCPU_SET_A8(_src)   		\
		andi	t0,_src,0xFF	   ;	\
		andi	R_A,R_A,0xFF00	   ;	\
        or		R_A,R_A,t0

#define SNCPU_SET_S16(_src)   		andi	R_S,_src,0xFFFF
#define SNCPU_SET_S8(_src)   		\
		andi	t0,_src,0xFF	   ;	\
		andi	R_S,R_S,0xFF00	   ;	\
        or		R_S,R_S,t0

#define SNCPU_GET_DB(_src)   		move	_src,R_DB
#define SNCPU_SET_DB(_src)   		move	R_DB,_src

#define SNCPU_GETI(_dest, _imm) 	li		_dest,_imm

#define SNCPU_GET_X16(_dest)   		andi	_dest,R_X,0xFFFF
#define SNCPU_GET_X8(_dest)   		andi	_dest,R_X,0xFF
#define SNCPU_GET_Y16(_dest)   		andi	_dest,R_Y,0xFFFF
#define SNCPU_GET_Y8(_dest)   		andi	_dest,R_Y,0xFF
#define SNCPU_GET_A16(_dest)   		andi	_dest,R_A,0xFFFF
#define SNCPU_GET_A8(_dest)   		andi	_dest,R_A,0xFF
#define SNCPU_GET_S16(_dest)   		andi	_dest,R_S,0xFFFF
#define SNCPU_GET_S8(_dest)   		andi	_dest,R_S,0xFF

#define SNCPU_GET_DP(_dest)   		move	_dest,R_DP
#define SNCPU_SET_DP(_src)   		\
		jal		_SNCPU_UpdateDPMask	;\
		move	R_DP,_src

#define SNCPU_GET_P(_dest)   				\
			jal		_SNCPU_ComposeFlags	 ;	\
            nop							 ;	\
			move	_dest,R_P

#define SNCPU_SET_P(_src)   		  		;	\
			jal		_SNCPU_DecomposeFlags	;	\
			move	R_P,_src

#define SNCPU_GET_PC(_dest)   		\
		lwu		t0,SP_PCBank	   ;\
        subu	_dest, R_PC, t0 ;\
        andi	_dest,_dest,0xFFFF ;\
        lbu		t0,14(R_pCpu) ;\
        sll		t0,t0,16 ;\
        or		_dest,_dest,t0

// set lower 16-bits of PC and 8-bit PB
// PB is always stored in CPU struct
#define SNCPU_SET_PC24(_src)   		\
		move	R_PC,_src		   ;\
        sw		zr, SP_PCBank	   ;\
		lui		R_PCCount,0xC000   ;\
        sw		R_PC,SNCPU_rPC

// set lower 16-bits of PC while preserving 8-bit PB
// PB is always stored in CPU struct
// set PCCount to force bankswitch
#define SNCPU_SET_PC16(_src)   		\
        sh		_src,SNCPU_rPC	   ;\
        sw		zr, SP_PCBank	   ;\
		lui		R_PCCount,0xC000   ;\
        lwu		R_PC,SNCPU_rPC

// branch relative
// add rel to PC
// subtract rel from pccount.
// if pccount >= SNCPU_BANK_SIZE then force bankswitch
#define SNCPU_BREL_PC16(_rel)				\
        subu	R_PCCount,R_PCCount,_rel				;\
        lui		t1,0xC000								;\
        sltiu	t0, R_PCCount,SNCPU_BANK_SIZE			;\
		addu	R_PC,R_PC,_rel							;\
        movz	R_PCCount,t1,t0

/* Taken 8-bit branches cost another cycle on an emulation-mode page cross.
   Compare logical PCs, not host pointers, because the mapped bank base is not
   guaranteed to be 256-byte aligned. */
/* Native-mode branches never incur the emulation page penalty. Do the
   logical-PC comparison only when E is set; the common bank transition
   remains identical. _rel is R_t0 ($21), not a scratch t0/t1/t2. */
#define SNCPU_BREL8_PC16(_rel) \
		lbu t1,SNCPU_rE ;\
		beq t1,zr,96f ;\
		lwu t2,SP_PCBank ;\
		subu t2,R_PC,t2 ;\
		addu t0,t2,_rel ;\
		xor t0,t0,t2 ;\
		andi t0,t0,0xFF00 ;\
		beq t0,zr,96f ;\
		nop ;\
		addiu R_CpuCycle,R_CpuCycle,1 ;\
		addiu R_Cycles,R_Cycles,-SNCPU_CYCLE_FAST ;\
96: \
		SNCPU_BREL_PC16(_rel)

#define SNCPU_FETCH8(_dest)  		   \
		jal		_SNCPU_Fetch8		;  \
        nop							;  \
        move	_dest,R_Data

#define SNCPU_FETCH16(_dest)  		   \
		jal		_SNCPU_Fetch16		;  \
        nop							;  \
        move	_dest,R_Data

#define SNCPU_FETCH24(_dest)  		   \
		jal		_SNCPU_Fetch24		;  \
        nop							;  \
        move	_dest,R_Data

#define SNCPU_READ8(_addr,_data)  	   \
		jal		_SNCPU_Read8		;  \
		move	R_Addr, _addr		;  \
		move	_data,R_Data		   \

#define SNCPU_READ16(_addr,_data)  	   \
		jal		_SNCPU_Read16		;  \
		move	R_Addr, _addr		;  \
		move	_data,R_Data		   \

#define SNCPU_READ24(_addr,_data)  	   \
		jal		_SNCPU_Read24		;  \
		move	R_Addr, _addr		;  \
		move	_data,R_Data		   \

#define SNCPU_READ16_WRAP16(_addr,_data) \
		jal		_SNCPU_Read16Wrap16	;\
		move	R_Addr,_addr			;\
		move	_data,R_Data

#define SNCPU_READ24_WRAP16(_addr,_data) \
		jal		_SNCPU_Read24Wrap16	;\
		move	R_Addr,_addr			;\
		move	_data,R_Data

#define SNCPU_READ16_DP(_addr,_data) \
		jal		_SNCPU_Read16DP		;\
		move	R_Addr,_addr			;\
		move	_data,R_Data

#define SNCPU_READ16_DPX(_addr,_data) \
        jal     _SNCPU_Read16DPX        ;\
        move    R_Addr,_addr            ;\
        move    _data,R_Data

#define SNCPU_WRITE8(_addr,_data)  	   \
		move	R_Addr, _addr		;  \
		jal		_SNCPU_Write8		;  \
		move	R_Data, _data		   \

/* SA-1 direct-page hot path.  This is intentionally limited to DP=0,
   where an 8-bit direct-page operand is guaranteed to address I-RAM $0000-$00FF.
   Every other CPU/address case falls back to the canonical memory helper. */
#if defined(SNCPU_ASM_VARIANT_PLAIN) || defined(SNCPU_ASM_VARIANT_HOST)
#define SNCPU_SA1_DP_READ8(_addr,_data) SNCPU_READ8(_addr,_data)
#define SNCPU_SA1_DP_WRITE8(_addr,_data) SNCPU_WRITE8(_addr,_data)
#else
#define SNCPU_SA1_DP_READ8(_addr,_data) \
		SNCPU_SA1_EXEC_GUARD(93f)		\
		bne		R_DP,zr,93f			;\
		nop					;\
		lui		t0,%hi(g_SNCPU_SA1IRAM)		;\
		lw		t0,%lo(g_SNCPU_SA1IRAM)(t0)	;\
		beq		t0,zr,93f			;\
		nop					;\
		addu		t0,t0,_addr			;\
		lbu		_data,0(t0)			;\
		sb _data,SNCPU_uOpenBus ;\
		addiu	R_CpuCycle,R_CpuCycle,1	;\
		addiu		t2,zr,SNCPU_CYCLE_FAST		;\
		subu		R_Cycles,R_Cycles,t2		;\
		SNCPU_SA1_IRAM_PENALTY()		;\
		b		94f				;\
		nop					;\
93:		SNCPU_READ8(_addr,_data)		;\
94:

#define SNCPU_SA1_DP_WRITE8(_addr,_data) \
		SNCPU_SA1_EXEC_GUARD(95f)		\
		bne		R_DP,zr,95f			;\
		nop					;\
		/* DP=0 means this access is on I-RAM page 0; CIWP bit 0 gates it. */ \
		lui		t0,%hi(g_SNCPU_SA1CIWP)		;\
		lbu		t0,%lo(g_SNCPU_SA1CIWP)(t0)	;\
		andi		t0,t0,1			;\
		beq		t0,zr,96f			;\
		nop					;\
		lui		t0,%hi(g_SNCPU_SA1IRAM)		;\
		lw		t0,%lo(g_SNCPU_SA1IRAM)(t0)	;\
		beq		t0,zr,95f			;\
		nop					;\
		addu		t0,t0,_addr			;\
		sb		_data,0(t0)			;\
96:		sb _data,SNCPU_uOpenBus ;\
		addiu	R_CpuCycle,R_CpuCycle,1	;\
		addiu		t2,zr,SNCPU_CYCLE_FAST		;\
		subu		R_Cycles,R_Cycles,t2		;\
		SNCPU_SA1_IRAM_PENALTY()		;\
		b		97f				;\
		nop					;\
95:		SNCPU_WRITE8(_addr,_data)		;\
97:
#endif

#define SNCPU_WRITE16(_addr,_data)     \
		move	R_Addr, _addr		;  \
		jal		_SNCPU_Write16		;  \
		move	R_Data, _data		   \

#define SNCPU_WRITE16_WRAP16(_addr,_data) \
		move	R_Addr,_addr			;\
		jal		_SNCPU_Write16Wrap16	;\
		move	R_Data,_data

#define SNCPU_WRITE24(_addr,_data)     \
		move	R_Addr, _addr		;  \
		jal		_SNCPU_Write24		;  \
		move	R_Data, _data		   \

#define SNCPU_RESTRICT_STACK() \
        lbu     t0,SNCPU_rE             ;\
        beq     t0,zr,1f               ;\
        andi    R_S,R_S,0xFFFF         ;\
        andi    R_S,R_S,0x00FF         ;\
        ori     R_S,R_S,0x0100         ;\
1:

#define SNCPU_POP8(_dest)  		   \
		addiu	R_S,R_S,1			;  \
		SNCPU_RESTRICT_STACK()		;  \
		jal		_SNCPU_Read8		;  \
		move	R_Addr,R_S			;  \
		move	_dest,R_Data

#define SNCPU_POP8_RAW(_dest) \
		addiu	R_S,R_S,1			;  \
        andi    R_S,R_S,0xFFFF          ;\
		jal		_SNCPU_Read8		;  \
		move	R_Addr,R_S			;  \
		move	_dest,R_Data			;  \
		SNCPU_RESTRICT_STACK()

#define SNCPU_POP16(_dest)  		   \
		addiu	R_S,R_S,1			;  \
		SNCPU_RESTRICT_STACK()		;  \
		jal		_SNCPU_Read8		;  \
		move	R_Addr,R_S			;  \
		sb		R_Data,SP_Data0		;  \
		addiu	R_S,R_S,1			;  \
		SNCPU_RESTRICT_STACK()		;  \
		jal		_SNCPU_Read8		;  \
		move	R_Addr,R_S			;  \
		sb		R_Data,SP_Data1		;  \
		lhu		_dest,SP_Data0

#define SNCPU_POP24(_dest)  		   \
		sw		zr,SP_Data0			;  \
		addiu	R_S,R_S,1			;  \
		SNCPU_RESTRICT_STACK()		;  \
		jal		_SNCPU_Read8		;  \
		move	R_Addr,R_S			;  \
		sb		R_Data,SP_Data0		;  \
		addiu	R_S,R_S,1			;  \
		SNCPU_RESTRICT_STACK()		;  \
		jal		_SNCPU_Read8		;  \
		move	R_Addr,R_S			;  \
		sb		R_Data,SP_Data1		;  \
		addiu	R_S,R_S,1			;  \
		SNCPU_RESTRICT_STACK()		;  \
		jal		_SNCPU_Read8		;  \
		move	R_Addr,R_S			;  \
		sb		R_Data,SP_Data2		;  \
		lw		_dest,SP_Data0

#define SNCPU_PUSH8(_src)  	   \
		move	R_Addr,R_S			;  \
		jal		_SNCPU_Write8		;  \
		srl		R_Data,_src,0		;  \
		addiu	R_S,R_S,-1			;  \
		SNCPU_RESTRICT_STACK()

#define SNCPU_PUSH16(_src)  	   \
		move	R_Addr,R_S			;  \
		jal		_SNCPU_Write8		;  \
		srl		R_Data,_src,8		;  \
		addiu	R_S,R_S,-1			;  \
		SNCPU_RESTRICT_STACK()		;  \
		move	R_Addr,R_S			;  \
		jal		_SNCPU_Write8		;  \
		srl		R_Data,_src,0		;  \
		addiu	R_S,R_S,-1			;  \
		SNCPU_RESTRICT_STACK()

#define SNCPU_PUSH24(_src)  	   \
		move	R_Addr,R_S			;  \
		jal		_SNCPU_Write8		;  \
		srl		R_Data,_src,16		;  \
		addiu	R_S,R_S,-1			;  \
		SNCPU_RESTRICT_STACK()		;  \
		move	R_Addr,R_S			;  \
		jal		_SNCPU_Write8		;  \
		srl		R_Data,_src,8		;  \
		addiu	R_S,R_S,-1			;  \
		SNCPU_RESTRICT_STACK()		;  \
		move	R_Addr,R_S			;  \
		jal		_SNCPU_Write8		;  \
		srl		R_Data,_src,0		;  \
		addiu	R_S,R_S,-1			;  \
		SNCPU_RESTRICT_STACK()

// Raw multi-byte transfers defer emulation-page restriction until the end.
#define SNCPU_PUSH16_RAW(_src) \
		move	R_Addr,R_S			;\
		jal		_SNCPU_Write8		;\
		srl		R_Data,_src,8		;\
		addiu	R_S,R_S,-1			;\
        andi    R_S,R_S,0xFFFF          ;\
		move	R_Addr,R_S			;\
		jal		_SNCPU_Write8		;\
		srl		R_Data,_src,0		;\
		addiu	R_S,R_S,-1			;\
		SNCPU_RESTRICT_STACK()

#define SNCPU_PUSH24_RAW(_src) \
		move	R_Addr,R_S			;\
		jal		_SNCPU_Write8		;\
		srl		R_Data,_src,16		;\
		addiu	R_S,R_S,-1			;\
        andi    R_S,R_S,0xFFFF          ;\
		move	R_Addr,R_S			;\
		jal		_SNCPU_Write8		;\
		srl		R_Data,_src,8		;\
		addiu	R_S,R_S,-1			;\
        andi    R_S,R_S,0xFFFF          ;\
		move	R_Addr,R_S			;\
		jal		_SNCPU_Write8		;\
		srl		R_Data,_src,0		;\
		addiu	R_S,R_S,-1			;\
		SNCPU_RESTRICT_STACK()

#define SNCPU_POP16_RAW(_dest) \
		addiu	R_S,R_S,1			;\
        andi    R_S,R_S,0xFFFF          ;\
		jal		_SNCPU_Read8		;\
		move	R_Addr,R_S			;\
		sb		R_Data,SP_Data0		;\
		addiu	R_S,R_S,1			;\
        andi    R_S,R_S,0xFFFF          ;\
		jal		_SNCPU_Read8		;\
		move	R_Addr,R_S			;\
		sb		R_Data,SP_Data1		;\
		lhu		_dest,SP_Data0		;\
		SNCPU_RESTRICT_STACK()

#define SNCPU_POP24_RAW(_dest) \
		sw		zr,SP_Data0			;\
		addiu	R_S,R_S,1			;\
        andi    R_S,R_S,0xFFFF          ;\
		jal		_SNCPU_Read8		;\
		move	R_Addr,R_S			;\
		sb		R_Data,SP_Data0		;\
		addiu	R_S,R_S,1			;\
        andi    R_S,R_S,0xFFFF          ;\
		jal		_SNCPU_Read8		;\
		move	R_Addr,R_S			;\
		sb		R_Data,SP_Data1		;\
		addiu	R_S,R_S,1			;\
        andi    R_S,R_S,0xFFFF          ;\
		jal		_SNCPU_Read8		;\
		move	R_Addr,R_S			;\
		sb		R_Data,SP_Data2		;\
		lw		_dest,SP_Data0		;\
		SNCPU_RESTRICT_STACK()

#define SNCPU_SAVEARCHSTATE() \
        sh		R_A, SNCPU_rA			   ; \
        sh		R_X, SNCPU_rX			   ; \
        sh		R_Y, SNCPU_rY			   ; \
        sh		R_S, SNCPU_rS			   ; \
        sh		R_DP, SNCPU_rDP			   ; \
        sw		R_DB, SNCPU_rDB			   ; \
        sb		R_P, SNCPU_rP			   ; \
		sw		R_CpuCycle,SNCPU_uCpuCycleCount ; \
		sw		R_Cycles, SNCPU_Cycles

#if defined(SNCPU_ASM_VARIANT_SA1)
/* The dedicated interpreter owns gp between C calls. Keep the invariant
   line-clock origin in a register, instead of reloading a stack slot at
   every shared access. Restore the ABI gp at all C-call boundaries. */
#define SNCPU_SA1_REFRESH_CLOCK() \
		lw gp,SNCPU_Counter2 ;\
		lw t1,SNCPU_nAbortCycles ;\
		subu gp,gp,t1
#elif defined(SNCPU_ASM_VARIANT_HOST)
#define SNCPU_SA1_REFRESH_CLOCK() \
		lw t0,SNCPU_Counter2 ;\
		lw t1,SNCPU_nAbortCycles ;\
		subu t0,t0,t1 ;\
		sw t0,SP_SA1ClockBase
#else
#define SNCPU_SA1_REFRESH_CLOCK()
#endif

#define SNCPU_LOADARCHSTATE() \
        lhu		R_A, SNCPU_rA			   ; \
        lhu		R_X, SNCPU_rX			   ; \
        lhu		R_Y, SNCPU_rY			   ; \
        lhu		R_S, SNCPU_rS			   ; \
        lhu		R_DP, SNCPU_rDP			   ; \
        lwu		R_DB, SNCPU_rDB			   ; \
        lbu		R_P, SNCPU_rP			   ; \
		lw		R_CpuCycle,SNCPU_uCpuCycleCount ; \
		lw		R_Cycles,SNCPU_Cycles

#if defined(SNCPU_ASM_VARIANT_SA1)
#define SNCPU_HOST_FLUSH_EVENTS() ld gp,SP_HostGP
#define SNCPU_HOST_RELOAD_EVENTS()
#elif !defined(SNCPU_ASM_VARIANT_HOST)
#define SNCPU_HOST_FLUSH_EVENTS()
#define SNCPU_HOST_RELOAD_EVENTS()
#endif

#define SNCPU_SAVEREGSTATE() 				\
		sw		R_PCCount, SP_Save0		   ; \
		sw		R_DPMASK, SP_Save1		   ; \
		sw		R_pOpTable, SP_Save2 	   ; \
		sw		R_PCCycles, SP_Save3 	   ; \
		sw		R_PC, SP_Save4			   ; \
        SNCPU_SAVEARCHSTATE(); \
        SNCPU_HOST_FLUSH_EVENTS()

#define SNCPU_LOADREGSTATE()			    \
		lw		R_PCCount, SP_Save0		   ; \
		lwu		R_DPMASK, SP_Save1		   ; \
		lwu		R_pOpTable, SP_Save2 	   ; \
		lwu		R_PCCycles, SP_Save3 	   ; \
		lwu		R_PC, SP_Save4			   ; \
        SNCPU_LOADARCHSTATE(); \
        SNCPU_SA1_REFRESH_CLOCK(); \
        SNCPU_HOST_RELOAD_EVENTS()

/*
//
// _SNCPU_Write8
//
//  Inputs:
//		R_pCPU -> cpu state
//		R_Addr = ??aaaaaa
//  	R_Data = 000000dd
//
//  Destroyed:
//		t0,t1
//
*/

_SNCPU_Write8:
		addiu	R_CpuCycle,R_CpuCycle,1
		sb		R_Data,SNCPU_uOpenBus
#if !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_HOST)
#if !defined(SNCPU_ASM_VARIANT_SA1)
		lw		t1,SP_SA1Exec
		beq		t1,zr,_SNCPU_Write8HostStart
		nop
#endif
		/* Direct-page, stack, STZ/STX/STA hot paths in SA-1 games are usually
		   bank-0 I-RAM. Fast-dispatch those before any bank-map work. */
		sltiu		t0,R_Addr,0x0800
		bne		t0,zr,_SNCPU_Write8SA1IRAM
		andi		t0,R_Addr,0x07FF

		/* $40-$5F are raw SA-1 BW-RAM banks. */
		srl		t0,R_Addr,16
		sltiu		t1,t0,0x40
		bne		t1,zr,_SNCPU_Write8SA1CheckIRAM
		nop
		sltiu		t1,t0,0x60
		bne		t1,zr,_SNCPU_Write8SA1BWRAM
		nop

_SNCPU_Write8SA1CheckIRAM:
		/* System-bank $6000-$7FFF is the CBW-selected linear BW-RAM window.
		   Bitmap mode deliberately stays on the C path. */
		srl		t0,R_Addr,16
		sltiu		t1,t0,0x40
		bne		t1,zr,_SNCPU_Write8SA1SystemCheck
		nop
		addiu		t1,t0,-0x80
		sltiu		t1,t1,0x40
		beq		t1,zr,_SNCPU_Write8SA1Generic
		nop
_SNCPU_Write8SA1SystemCheck:
		andi		t0,R_Addr,0xFFFF
		sltiu		t1,t0,0x6000
		bne		t1,zr,_SNCPU_Write8SA1IRAMClassify
		nop
		srl		t1,t0,15
		beq		t1,zr,_SNCPU_Write8SA1BWRAMWindow
		nop

_SNCPU_Write8SA1IRAMClassify:
		/* System-bank I-RAM lives at $0000-$07FF and $3000-$37FF. */
		srl		t0,R_Addr,SNCPU_BANK_SHIFT
		sll		t1,t0,4
		addu		t1,t1,R_pCpu
		lbu		t1,SNCPU_uSA1Bus(t1)
		addiu		t2,zr,SNCPU_SA1_BUS_MIX_LOW
		beq		t1,t2,_SNCPU_Write8SA1IRAMLow
		andi		t0,R_Addr,SNCPU_BANK_MASK
		addiu		t2,zr,SNCPU_SA1_BUS_MIX_HIGH
		bne		t1,t2,_SNCPU_Write8SA1Generic
		nop
		sltiu		t1,t0,0x1000
		bne		t1,zr,_SNCPU_Write8SA1Generic
		nop
		sltiu		t1,t0,0x1800
		beq		t1,zr,_SNCPU_Write8SA1Generic
		nop
		b		_SNCPU_Write8SA1IRAM
		andi		t0,R_Addr,0x07FF

_SNCPU_Write8SA1IRAMLow:
		sltiu		t1,t0,0x0800
		beq		t1,zr,_SNCPU_Write8SA1Generic
		nop
		b		_SNCPU_Write8SA1IRAM
		andi		t0,R_Addr,0x07FF

_SNCPU_Write8SA1IRAM:
		/* CIWP: one write-enable bit per 256-byte I-RAM page. Protected writes
		   are ignored but still consume their bus timing. */
		srl		t1,t0,8
		addiu		t2,zr,1
		sllv		t2,t2,t1
		lui		t1,%hi(g_SNCPU_SA1CIWP)
		lbu		t1,%lo(g_SNCPU_SA1CIWP)(t1)
		and		t1,t1,t2
		beq		t1,zr,_SNCPU_Write8SA1IRAMTimed
		nop
		lui		t1,%hi(g_SNCPU_SA1IRAM)
		lw		t1,%lo(g_SNCPU_SA1IRAM)(t1)
		beq		t1,zr,_SNCPU_Write8SA1Generic
		nop
		addu		t1,t1,t0
		sb		R_Data,0(t1)

_SNCPU_Write8SA1IRAMTimed:
		addiu		t2,zr,SNCPU_CYCLE_FAST
		subu		R_Cycles,R_Cycles,t2
		SNCPU_SA1_IRAM_PENALTY()
		jr		ra
		sb		R_Data,SNCPU_uOpenBus

_SNCPU_Write8SA1BWRAMWindow:
		lui		t1,%hi(g_SNCPU_SA1BWRAMMap)
		lw		t1,%lo(g_SNCPU_SA1BWRAMMap)(t1)
		andi		t0,t1,0x80
		bne		t0,zr,_SNCPU_Write8SA1Generic
		nop
		andi		t0,t1,0x1F
		sll		t0,t0,13
		andi		t1,R_Addr,0x1FFF
		or		t0,t0,t1

		/* Window writes obey the same global BWPA/write-enable rule as the
		   precise C implementation. */
		lui		t1,%hi(g_SNCPU_SA1BWRAMWriteEnabled)
		lw		t1,%lo(g_SNCPU_SA1BWRAMWriteEnabled)(t1)
		bne		t1,zr,_SNCPU_Write8SA1BWRAMWindowStore
		nop
		lui		t1,%hi(g_SNCPU_SA1BWRAMProtectedBytes)
		lw		t1,%lo(g_SNCPU_SA1BWRAMProtectedBytes)(t1)
		sltu		t1,t0,t1
		bne		t1,zr,_SNCPU_Write8SA1BWRAMWindowTimed
		nop

_SNCPU_Write8SA1BWRAMWindowStore:
		lui		t1,%hi(g_SNCPU_SA1BWRAMMask)
		lw		t1,%lo(g_SNCPU_SA1BWRAMMask)(t1)
		bltz		t1,_SNCPU_Write8SA1Generic
		nop
		and		t0,t0,t1
		lui		t1,%hi(g_SNCPU_SA1BWRAM)
		lw		t1,%lo(g_SNCPU_SA1BWRAM)(t1)
		beq		t1,zr,_SNCPU_Write8SA1Generic
		nop
		addu		t1,t1,t0
		sb		R_Data,0(t1)

_SNCPU_Write8SA1BWRAMWindowTimed:
#if defined(SNCPU_ASM_VARIANT_SA1)
        SNCPU_SA1_BW_CYCLES(1)
#else
		addiu		t2,zr,(SNCPU_CYCLE_FAST*2)
		subu		R_Cycles,R_Cycles,t2
		SNCPU_SA1_PENALTY(R_Addr,t2)
#endif
		jr		ra
		sb		R_Data,SNCPU_uOpenBus

_SNCPU_Write8SA1BWRAM:
		lui		t1,%hi(g_SNCPU_SA1BWRAM)
		lw		t1,%lo(g_SNCPU_SA1BWRAM)(t1)
		beq		t1,zr,_SNCPU_Write8SA1Generic
		nop
		lui		t2,%hi(g_SNCPU_SA1BWRAMMask)
		lw		t2,%lo(g_SNCPU_SA1BWRAMMask)(t2)
		bltz		t2,_SNCPU_Write8SA1Generic
		nop
		/* Logical direct BW-RAM address is always low 18 bits. */
		sll		t0,R_Addr,14
		srl		t0,t0,14

		/* Either BW-RAM write-enable bit bypasses BWPA protection. */
		lui		t2,%hi(g_SNCPU_SA1BWRAMWriteEnabled)
		lw		t2,%lo(g_SNCPU_SA1BWRAMWriteEnabled)(t2)
		bne		t2,zr,_SNCPU_Write8SA1BWRAMStore
		nop
		lui		t2,%hi(g_SNCPU_SA1BWRAMProtectedBytes)
		lw		t2,%lo(g_SNCPU_SA1BWRAMProtectedBytes)(t2)
		sltu		t2,t0,t2
		bne		t2,zr,_SNCPU_Write8SA1BWRAMTimed
		nop

_SNCPU_Write8SA1BWRAMStore:
		lui		t2,%hi(g_SNCPU_SA1BWRAMMask)
		lw		t2,%lo(g_SNCPU_SA1BWRAMMask)(t2)
		and		t0,t0,t2
		addu		t1,t1,t0
		sb		R_Data,0(t1)

_SNCPU_Write8SA1BWRAMTimed:
#if defined(SNCPU_ASM_VARIANT_SA1)
        SNCPU_SA1_BW_CYCLES(1)
#else
		addiu		t2,zr,(SNCPU_CYCLE_FAST*2)
		subu		R_Cycles,R_Cycles,t2
		SNCPU_SA1_PENALTY(R_Addr,t2)
#endif
		jr		ra
		sb		R_Data,SNCPU_uOpenBus

_SNCPU_Write8SA1Generic:
		srl		t0,R_Addr,SNCPU_BANK_SHIFT
		b		_SNCPU_Write8Generic
		nop
#endif

_SNCPU_Write8HostStart:
        srl     t0,R_Addr,SNCPU_BANK_SHIFT
        beq     t0,zr,_SNCPU_Write8ZeroBank
#if defined(SNCPU_ASM_VARIANT_PLAIN)
        sll     t0,t0,4
_SNCPU_Write8Generic:
#else
        nop
_SNCPU_Write8Generic:
        sll     t0,t0,4
#endif
        addu	t0,t0,R_pCpu
        lh		t2,SNCPU_uBankCycle(t0)
        lw		t1,SNCPU_pMem(t0)
        bgez	t2,_SNCPU_Write8Trap
        andi	t2,t2,0xFF
        addu	t0,t1,R_Addr
		subu	R_Cycles, R_Cycles, t2
#if defined(SNCPU_ASM_VARIANT_PLAIN)
        jr ra
        sb R_Data,0(t0)
#else
        sb		R_Data, 0(t0)
		SNCPU_SA1_PENALTY(R_Addr,t2)
		SNCPU_SA1_TRACK(R_Addr,t2,1)
		jr		ra
        nop
#endif

_SNCPU_Write8ZeroBank:
        lw		t0,SNCPU_pMem(R_pCpu)	 				// t0 = bank addr
        addiu	R_Cycles,R_Cycles,-SNCPU_CYCLE_SLOW		// zero bank is slow
        addu	t0,t0,R_Addr
		jr		ra
        sb		R_Data, 0(t0)							// load byte unsigned

_SNCPU_Write8Trap:
		subu	R_Cycles, R_Cycles, t2					// consume cycles for memory access
		sw		t0,SP_SaveTrap
		SNCPU_SA1_PENALTY(R_Addr,t2)
		SNCPU_SA1_TRACK(R_Addr,t2,1)
#if defined(SNCPU_ASM_VARIANT_SA1)
        /* Dedicated arithmetic MMIO bank in system-bank mirrors. */
        andi t1,R_Addr,0xffff
        addiu t1,t1,-0x2250
        sltiu t1,t1,5
        beq t1,zr,91f
        srl t1,R_Addr,16
        andi t1,t1,0x40
        bne t1,zr,91f
        lw t0,SNCPU_pUserData
        bne t0,zr,_SNCPU_SA1MathWrite
        nop
91:
#endif
		lw		t0,SP_SaveTrap
        lw		t1,SNCPU_WriteTrap(t0)					// t1 -> trap handler

		// save volatile and temporary registers
		sw		ra,SP_RA1
		sw		R_Data,SP_Data0
        SNCPU_SAVEREGSTATE()

		// call trap handler
		move	a0, R_pCpu
		move	a1, R_Addr
		jalr	t1
        andi	a2,R_Data, 0xFF

		// restore volatile and temporary registers
		lw		ra,SP_RA1
		lw		R_Data,SP_Data0
        SNCPU_LOADREGSTATE()

		jr		ra
        nop

/*
//
// _SNCPU_Write16
//
//  Inputs:
//		R_pCPU -> cpu state
//		R_Addr = ??aaaaaa
//  	R_Data = 0000dddd
//
//  Destroyed:
//		t0,t1,t2
//		R_Data
//		SP_RA0
//
*/

#if !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_HOST)
_SNCPU_Write16SA1IRAM:
		sltiu t0,R_Addr,0x07FF
#if defined(SNCPU_ASM_VARIANT_SA1)
        beq t0,zr,_SNCPU_Write16SA1BW
#else
		beq t0,zr,_SNCPU_Write16_Slow
#endif
        move t2,R_Addr
_SNCPU_Write16SA1IRAMMapped:
        andi t0,t2,0xFF
		addiu t1,zr,0xFF
		beq t0,t1,_SNCPU_Write16_Slow
		srl t0,t2,8
		addiu t1,zr,1
		sllv t0,t1,t0
		lui t1,%hi(g_SNCPU_SA1CIWP)
		lbu t1,%lo(g_SNCPU_SA1CIWP)(t1)
		and t0,t0,t1
		beq t0,zr,1f
		nop
		lui t1,%hi(g_SNCPU_SA1IRAM)
		lw t1,%lo(g_SNCPU_SA1IRAM)(t1)
		beq t1,zr,_SNCPU_Write16_Slow
		nop
		addu t1,t1,t2
		sb R_Data,0(t1)
		srl t0,R_Data,8
		sb t0,1(t1)
1:
		addiu R_CpuCycle,R_CpuCycle,2
		addiu R_Cycles,R_Cycles,-SNCPU_CYCLE_FAST
		SNCPU_SA1_IRAM_PENALTY()
		addiu R_Cycles,R_Cycles,-SNCPU_CYCLE_FAST
		SNCPU_SA1_IRAM_PENALTY()
		srl R_Data,R_Data,8
		jr ra
		sb R_Data,SNCPU_uOpenBus
#if defined(SNCPU_ASM_VARIANT_SA1)
_SNCPU_Write16SA1BW:
        SNCPU_SA1_BW_WORD_ADDR(_SNCPU_Write16_Slow,_SNCPU_Write16SA1System)
        lui t2,%hi(g_SNCPU_SA1BWRAMWriteEnabled)
        lw t2,%lo(g_SNCPU_SA1BWRAMWriteEnabled)(t2)
        bne t2,zr,_SNCPU_Write16SA1BWStore
        lui t2,%hi(g_SNCPU_SA1BWRAMProtectedBytes)
        lw t2,%lo(g_SNCPU_SA1BWRAMProtectedBytes)(t2)
        sltu t2,t0,t2
        bne t2,zr,_SNCPU_Write16_Slow
        nop
_SNCPU_Write16SA1BWStore:
        sb R_Data,0(t1)
        srl R_Data,R_Data,8
        sb R_Data,1(t1)
        addiu R_CpuCycle,R_CpuCycle,2
        SNCPU_SA1_BW_CYCLES(2)
        jr ra
        sb R_Data,SNCPU_uOpenBus

_SNCPU_Write16SA1System:
        andi t2,R_Addr,0xffff
        sltiu t0,t2,0x07ff
        bne t0,zr,_SNCPU_Write16SA1IRAMMapped
        addiu t0,t2,-0x3000
        sltiu t1,t0,0x07ff
        bne t1,zr,_SNCPU_Write16SA1IRAMMapped
        movn t2,t0,t1
        b _SNCPU_SA1MathWriteWord
        nop
#endif
#endif

_SNCPU_Write16_Slow:
		sw		ra, SP_RA0

		jal		_SNCPU_Write8		// write addr + 0 (00XX)
        addiu	R_Addr,R_Addr,0

        srl		R_Data,R_Data,8
		jal		_SNCPU_Write8		// write addr + 1 (XX00)
        addiu	R_Addr,R_Addr,1

		lw		ra, SP_RA0
        addiu	R_Addr,R_Addr,-1

        jr		ra					// return
        nop

#if defined(SNCPU_ASM_VARIANT_PLAIN) || defined(SNCPU_ASM_VARIANT_HOST)
/* Both bytes remain separate bus transactions. Avoid a second complete
   spill/restore between the C callbacks; the cartridge CPU itself retains
   its precise ASM path. */
_SNCPU_Write16PlainTrap:
        sw      ra,SP_RA0
        SNCPU_SAVEREGSTATE()
        move    a0,R_pCpu
        move    a1,R_Addr
#if defined(SNCPU_ASM_VARIANT_HOST)
        jal     SNCPUWrite16HostTimed
#else
        jal     SNCPUWrite16PlainTimed
#endif
        move    a2,R_Data
        move    R_Data,v0
        lw      ra,SP_RA0
        SNCPU_LOADREGSTATE()
        jr      ra
        nop
#endif

_SNCPU_Write16:

_SNCPU_Write16_Fast:
#if defined(SNCPU_ASM_VARIANT_SA1)
		b		_SNCPU_Write16SA1IRAM
		nop
#elif !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_HOST)
		lw		t0,SP_SA1Exec
		bne		t0,zr,_SNCPU_Write16SA1IRAM
		nop
#endif
        addiu	t1,R_Addr,1								// t1 = addr + 1
		srl		t2,R_Addr,SNCPU_BANK_SHIFT				// t2 = bank

        srl		t1,t1,SNCPU_BANK_SHIFT					// t1 = second bank
        sll		t0,t2,4									// t0 = (bank << 4) & bank mask

		bne		t1,t2,_SNCPU_Write16_Slow				// reads from different banks? go to slow version
        addu	t0,t0,R_pCpu							// t0 -> Bank[bank]

        lh		t2,SNCPU_uBankCycle(t0)					// t2 = bank cycle count | (bRAM << 8)
        lw		t1,SNCPU_pMem(t0)						// t1 = bank addr

#if defined(SNCPU_ASM_VARIANT_PLAIN) || defined(SNCPU_ASM_VARIANT_HOST)
        bgez    t2,_SNCPU_Write16PlainTrap
#else
        bgez	t2,_SNCPU_Write16_Slow					// if !RAM goto write trap
#endif
        andi	t2,t2,0xFF								// t2 = nCycles
        addiu   R_CpuCycle,R_CpuCycle,2

        addu	t0,t1,R_Addr							// t0 = bank read addr +  R_Addr
        srl		t1,R_Data,8								// t1 = high byte
		subu	R_Cycles, R_Cycles, t2					// consume cycles for memory access

        sb		R_Data, 0(t0)							// store low byte
		subu	R_Cycles, R_Cycles, t2					// consume cycles for memory access
        sb		t1, 1(t0)								// store high byte
#if defined(SNCPU_ASM_VARIANT_PLAIN)
        jr ra
        sb t1,SNCPU_uOpenBus
#else
		sb		t1,SNCPU_uOpenBus	// recorder clobbers t1, including its delay slot
		SNCPU_SA1_TRACK(R_Addr,t2,2)

		jr		ra
        nop
#endif

/* Trapped words use the byte path: each transaction gets its own
   cycle debit and open-bus value, and resolves the current memory map. */

/* Store a word without allowing the high byte to carry into the next bank.
   This is the 65816 rule for 16-bit direct, stack-relative, and indirect
   bank-zero accesses at $FFFF. */
_SNCPU_Write16Wrap16:
		andi	t0,R_Addr,0xFFFF
		xori	t0,t0,0xFFFF
		bne		t0,zr,_SNCPU_Write16
		nop

		sw		ra,SP_RA0
		sw		R_Data,SP_Data0
		jal		_SNCPU_Write8
		nop

		lui		t0,0x00FF
		and		R_Addr,R_Addr,t0
		lw		R_Data,SP_Data0
		jal		_SNCPU_Write8
		srl		R_Data,R_Data,8

		lw		ra,SP_RA0
		jr		ra
		nop

/*
//
// _SNCPU_Read8
//
//  Inputs:
//		R_pCPU -> cpu state
//		R_Addr = ??aaaaaa
//
//	Outputs:
//  	R_Data = 000000dd
//
//  Destroyed:
//		t0-t2
//
*/

_SNCPU_Read8:
		addiu	R_CpuCycle,R_CpuCycle,1
#if !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_HOST)
#if !defined(SNCPU_ASM_VARIANT_SA1)
		lw		t1,SP_SA1Exec
		beq		t1,zr,_SNCPU_Read8HostStart
		nop
#endif
		/* Direct-page and stack overwhelmingly hit bank-0 I-RAM. Bypass the
		   generic bank-tag classifier for the common $0000-$07FF case. */
		sltiu		t0,R_Addr,0x0800
		bne		t0,zr,_SNCPU_Read8SA1IRAM
		andi		t0,R_Addr,0x07FF

		/* $40-$5F are raw SA-1 BW-RAM banks. */
		srl		t0,R_Addr,16
        sltiu   t1,t0,0xC0
        beq     t1,zr,_SNCPU_Read8SA1ROM
		sltiu		t1,t0,0x40
		bne		t1,zr,_SNCPU_Read8SA1CheckIRAM
		nop
		sltiu		t1,t0,0x60
		bne		t1,zr,_SNCPU_Read8SA1BWRAM
		nop

_SNCPU_Read8SA1CheckIRAM:
		/* System-bank $6000-$7FFF is the SA-1 CBW-selected BW-RAM window.
		   Keep bitmap mode on the precise C path, but make the normal linear
		   window a native R5900 load. */
		srl		t0,R_Addr,16
		sltiu		t1,t0,0x40
		bne		t1,zr,_SNCPU_Read8SA1SystemCheck
		nop
		addiu		t1,t0,-0x80
		sltiu		t1,t1,0x40
		beq		t1,zr,_SNCPU_Read8SA1Generic
		nop
_SNCPU_Read8SA1SystemCheck:
		andi		t0,R_Addr,0xFFFF
		sltiu		t1,t0,0x6000
		bne		t1,zr,_SNCPU_Read8SA1IRAMClassify
		nop
		srl		t1,t0,15
		beq		t1,zr,_SNCPU_Read8SA1BWRAMWindow
		nop

_SNCPU_Read8SA1IRAMClassify:
		srl		t0,R_Addr,SNCPU_BANK_SHIFT
		sll		t1,t0,4
		addu		t1,t1,R_pCpu
		lbu		t1,SNCPU_uSA1Bus(t1)
		addiu		t2,zr,SNCPU_SA1_BUS_MIX_LOW
		beq		t1,t2,1f
		andi		t0,R_Addr,SNCPU_BANK_MASK
		addiu		t2,zr,SNCPU_SA1_BUS_MIX_HIGH
		bne		t1,t2,_SNCPU_Read8SA1Generic
		nop
		sltiu		t1,t0,0x1000
		bne		t1,zr,_SNCPU_Read8SA1Generic
		nop
		sltiu		t1,t0,0x1800
		beq		t1,zr,_SNCPU_Read8SA1Generic
		nop
		b		_SNCPU_Read8SA1IRAM
		andi		t0,R_Addr,0x07FF
1:
		sltiu		t1,t0,0x0800
		beq		t1,zr,_SNCPU_Read8SA1Generic
		nop
		b		_SNCPU_Read8SA1IRAM
		andi		t0,R_Addr,0x07FF

_SNCPU_Read8SA1BWRAMWindow:
		lui		t1,%hi(g_SNCPU_SA1BWRAMMap)
		lw		t1,%lo(g_SNCPU_SA1BWRAMMap)(t1)
		andi		t0,t1,0x80
		bne		t0,zr,_SNCPU_Read8SA1Generic
		nop
		andi		t0,t1,0x1F
		sll		t0,t0,13
		andi		t1,R_Addr,0x1FFF
		or		t0,t0,t1
		lui		t1,%hi(g_SNCPU_SA1BWRAMMask)
		lw		t1,%lo(g_SNCPU_SA1BWRAMMask)(t1)
		bltz		t1,_SNCPU_Read8SA1Generic
		nop
		and		t0,t0,t1
		lui		t1,%hi(g_SNCPU_SA1BWRAM)
		lw		t1,%lo(g_SNCPU_SA1BWRAM)(t1)
		beq		t1,zr,_SNCPU_Read8SA1Generic
		nop
		addu		t1,t1,t0
		lbu		R_Data,0(t1)
#if defined(SNCPU_ASM_VARIANT_SA1)
        SNCPU_SA1_BW_CYCLES(1)
#else
		addiu		t2,zr,(SNCPU_CYCLE_FAST*2)
		subu		R_Cycles,R_Cycles,t2
		SNCPU_SA1_PENALTY(R_Addr,t2)
#endif
		jr		ra
		sb		R_Data,SNCPU_uOpenBus

_SNCPU_Read8SA1BWRAM:
		lui		t1,%hi(g_SNCPU_SA1BWRAM)
		lw		t1,%lo(g_SNCPU_SA1BWRAM)(t1)
		beq		t1,zr,_SNCPU_Read8SA1Generic
		nop
		lui		t2,%hi(g_SNCPU_SA1BWRAMMask)
		lw		t2,%lo(g_SNCPU_SA1BWRAMMask)(t2)
		bltz		t2,_SNCPU_Read8SA1Generic
		nop
		sll		t0,R_Addr,14
		srl		t0,t0,14
		and		t0,t0,t2
		addu		t1,t1,t0
		lbu		R_Data,0(t1)
#if defined(SNCPU_ASM_VARIANT_SA1)
        SNCPU_SA1_BW_CYCLES(1)
#else
		addiu		t2,zr,(SNCPU_CYCLE_FAST*2)
		subu		R_Cycles,R_Cycles,t2
		SNCPU_SA1_PENALTY(R_Addr,t2)
#endif
		jr		ra
		sb		R_Data,SNCPU_uOpenBus

/* Banks C0-FF are mapped program ROM. Long-indexed data loads
   in active SA-1 code use this same bus, not I-RAM or BW-RAM. */
_SNCPU_Read8SA1ROM:
        srl     t0,R_Addr,SNCPU_BANK_SHIFT
        sll     t0,t0,4
        addu    t0,t0,R_pCpu
        lw      t1,SNCPU_pMem(t0)
        beq     t1,zr,_SNCPU_Read8SA1Generic
        lbu     t2,SNCPU_uBankCycle(t0)
        addu    t1,t1,R_Addr
        lbu     R_Data,0(t1)
        subu    R_Cycles,R_Cycles,t2
        SNCPU_SA1_ROM_PENALTY(t2)
        jr      ra
        sb      R_Data,SNCPU_uOpenBus

_SNCPU_Read8SA1Generic:
		srl		t0,R_Addr,SNCPU_BANK_SHIFT
		b		4f
		nop
#endif

_SNCPU_Read8HostStart:
        srl     t0,R_Addr,SNCPU_BANK_SHIFT
        beq     t0,zr,_SNCPU_Read8ZeroBank
#if defined(SNCPU_ASM_VARIANT_PLAIN)
        sll     t0,t0,4
#else
        nop
4:
        sll     t0,t0,4
#endif

        addu	t0,t0,R_pCpu							// t0 -> Bank[bank]

        lw		t1,SNCPU_pMem(t0)						// t1 = bank addr
        lbu		t2,SNCPU_uBankCycle(t0)					// t2 = bank cycle count

        beq		t1,zr,_SNCPU_Read8Trap					// if bankaddr==0 goto trap
		subu	R_Cycles, R_Cycles, t2					// consume cycles for memory access

        addu	t0,t1,R_Addr							// t0 = bank read addr +  R_Addr
        lbu		R_Data, 0(t0)							// load byte unsigned
		SNCPU_SA1_PENALTY(R_Addr,t2)
		SNCPU_SA1_TRACK(R_Addr,t2,1)

		jr		ra
        sb		R_Data,SNCPU_uOpenBus

_SNCPU_Read8SA1IRAM:
		lui		t1,%hi(g_SNCPU_SA1IRAM)
		lw		t1,%lo(g_SNCPU_SA1IRAM)(t1)
		beq		t1,zr,2f
		nop
		addu		t1,t1,t0
		lbu		R_Data,0(t1)
		addiu		t2,zr,SNCPU_CYCLE_FAST
		subu		R_Cycles,R_Cycles,t2
		SNCPU_SA1_IRAM_PENALTY()
		jr		ra
		sb		R_Data,SNCPU_uOpenBus
2:
		// Defensive fallback if the sidecar pointer was not installed.
		srl		t0,R_Addr,SNCPU_BANK_SHIFT
		sll		t0,t0,4
		addu		t0,t0,R_pCpu
		addiu		t2,zr,SNCPU_CYCLE_FAST
		b		_SNCPU_Read8Trap
		subu		R_Cycles,R_Cycles,t2

_SNCPU_Read8ZeroBank:
        lw		t0,SNCPU_pMem(R_pCpu)	 				// t0 = bank addr
        addiu	R_Cycles,R_Cycles,-SNCPU_CYCLE_SLOW		// zero bank is slow
        addu	t0,t0,R_Addr
        lbu		R_Data, 0(t0)							// load byte unsigned
		jr		ra
        sb		R_Data,SNCPU_uOpenBus

_SNCPU_Read8Trap:
		sw		t0,SP_SaveTrap
		SNCPU_SA1_PENALTY(R_Addr,t2)
		SNCPU_SA1_TRACK(R_Addr,t2,1)
#if defined(SNCPU_ASM_VARIANT_SA1)
        /* Dedicated arithmetic MMIO bank in system-bank mirrors. */
        andi t1,R_Addr,0xffff
        addiu t1,t1,-0x2306
        sltiu t1,t1,6
        beq t1,zr,91f
        srl t1,R_Addr,16
        andi t1,t1,0x40
        bne t1,zr,91f
        lw t0,SNCPU_pUserData
        bne t0,zr,_SNCPU_SA1MathRead
        nop
91:
#endif
		lw		t0,SP_SaveTrap
        lw		t1,SNCPU_ReadTrap(t0)					// t1 -> trap handler

		// save volatile and temporary registers
		sw		ra,SP_RA1
        SNCPU_SAVEREGSTATE()

		// call trap handler
		move	a0, R_pCpu
		jalr	t1
		move	a1, R_Addr

        andi	R_Data, v0, 0xFF

		lw		ra,SP_RA1
        SNCPU_LOADREGSTATE()

		jr		ra
        sb		R_Data,SNCPU_uOpenBus

#if defined(SNCPU_ASM_VARIANT_SA1)
#include "snsa1math_ee.inc"
#endif

/*
//
// _SNCPU_Read16
//
//  Inputs:
//		R_pCPU -> cpu state
//		R_Addr = ??aaaaaa
//
//	Outputs:
//  	R_Data = 0000dddd
//
//  Destroyed:
//		t0-t2
//		SP_RA0
//
*/

#if !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_HOST)
_SNCPU_Read16SA1IRAM:
		sltiu t0,R_Addr,0x07FF
		beq t0,zr,_SNCPU_Read16SA1ROM
        move t2,R_Addr
_SNCPU_Read16SA1IRAMMapped:
		lui t1,%hi(g_SNCPU_SA1IRAM)
		lw t1,%lo(g_SNCPU_SA1IRAM)(t1)
		beq t1,zr,_SNCPU_Read16_Slow
		nop
		addu t1,t1,t2
		lbu R_Data,0(t1)
		lbu t0,1(t1)
		sll t0,t0,8
		or R_Data,R_Data,t0
		addiu R_CpuCycle,R_CpuCycle,2
		addiu R_Cycles,R_Cycles,-SNCPU_CYCLE_FAST
		SNCPU_SA1_IRAM_PENALTY()
		addiu R_Cycles,R_Cycles,-SNCPU_CYCLE_FAST
		SNCPU_SA1_IRAM_PENALTY()
		srl t0,R_Data,8
		jr ra
		sb t0,SNCPU_uOpenBus
/* Two individually timed ROM bytes in one mapped page. Keep the
   byte path for page/wrap boundaries and every non-ROM device. */
_SNCPU_Read16SA1ROM:
        srl     t0,R_Addr,16
        sltiu   t0,t0,0xC0
#if defined(SNCPU_ASM_VARIANT_SA1)
        bne     t0,zr,_SNCPU_Read16SA1BW
#else
        bne     t0,zr,_SNCPU_Read16_Slow
#endif
        andi    t0,R_Addr,SNCPU_BANK_MASK
        xori    t0,t0,SNCPU_BANK_MASK
        beq     t0,zr,_SNCPU_Read16_Slow
        srl     t0,R_Addr,SNCPU_BANK_SHIFT
        sll     t0,t0,4
        addu    t0,t0,R_pCpu
        lw      t1,SNCPU_pMem(t0)
        beq     t1,zr,_SNCPU_Read16_Slow
        lbu     t2,SNCPU_uBankCycle(t0)
        addu    t1,t1,R_Addr
        lbu     R_Data,0(t1)
        lbu     t0,1(t1)
        sll     t0,t0,8
        or      R_Data,R_Data,t0
        addiu   R_CpuCycle,R_CpuCycle,2
        subu    R_Cycles,R_Cycles,t2
        SNCPU_SA1_ROM_PENALTY(t2)
        subu    R_Cycles,R_Cycles,t2
        SNCPU_SA1_ROM_PENALTY(t2)
        srl     t0,R_Data,8
        jr      ra
        sb      t0,SNCPU_uOpenBus
#if defined(SNCPU_ASM_VARIANT_SA1)
_SNCPU_Read16SA1BW:
        SNCPU_SA1_BW_WORD_ADDR(_SNCPU_Read16_Slow,_SNCPU_Read16SA1System)
        lbu R_Data,0(t1)
        lbu t0,1(t1)
        sll t0,t0,8
        or R_Data,R_Data,t0
        addiu R_CpuCycle,R_CpuCycle,2
        SNCPU_SA1_BW_CYCLES(2)
        srl t0,R_Data,8
        jr ra
        sb t0,SNCPU_uOpenBus

_SNCPU_Read16SA1System:
        andi t2,R_Addr,0xffff
        sltiu t0,t2,0x07ff
        bne t0,zr,_SNCPU_Read16SA1IRAMMapped
        addiu t0,t2,-0x3000
        sltiu t1,t0,0x07ff
        bne t1,zr,_SNCPU_Read16SA1IRAMMapped
        movn t2,t0,t1
        b _SNCPU_SA1MathReadWord
        nop
#endif
#endif

_SNCPU_Read16_Slow:
		sw		ra, SP_RA0

		jal		_SNCPU_Read8		// read addr + 0(00XX)
        addiu	R_Addr,R_Addr,0
        sb		R_Data,SP_Data0

		jal		_SNCPU_Read8		// read addr + 1  (XX00)
        addiu	R_Addr,R_Addr,1
        sb		R_Data,SP_Data1

		lw		ra, SP_RA0
        lhu		R_Data,SP_Data0

        jr		ra					// return
        addiu	R_Addr,R_Addr,-1

#if defined(SNCPU_ASM_VARIANT_PLAIN) || defined(SNCPU_ASM_VARIANT_HOST)
_SNCPU_Read16PlainTrap:
        sw      ra,SP_RA0
        SNCPU_SAVEREGSTATE()
        move    a0,R_pCpu
#if defined(SNCPU_ASM_VARIANT_HOST)
        jal     SNCPURead16HostTimed
#else
        jal     SNCPURead16PlainTimed
#endif
        move    a1,R_Addr
        move    R_Data,v0
        lw      ra,SP_RA0
        SNCPU_LOADREGSTATE()
        jr      ra
        nop
#endif

_SNCPU_Read16:
_SNCPU_Read16_Fast:
#if defined(SNCPU_ASM_VARIANT_SA1)
		b		_SNCPU_Read16SA1IRAM
		nop
#elif !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_HOST)
		lw		t0,SP_SA1Exec
		bne		t0,zr,_SNCPU_Read16SA1IRAM
		nop
#endif
        addiu	t1,R_Addr,1								// t1 = addr + 1
		srl		t2,R_Addr,SNCPU_BANK_SHIFT				// t2 = bank

        srl		t1,t1,SNCPU_BANK_SHIFT					// t1 = second bank
        sll		t0,t2,4									// t0 = (bank << 4) & bank mask

		bne		t1,t2,_SNCPU_Read16_Slow				// reads from different banks? go to slow version
        addu	t0,t0,R_pCpu							// t0 -> Bank[bank]

        lw		t1,SNCPU_pMem(t0)						// t1 = bank addr
        lbu		t2,SNCPU_uBankCycle(t0)					// t2 = bank cycle count

#if defined(SNCPU_ASM_VARIANT_PLAIN) || defined(SNCPU_ASM_VARIANT_HOST)
        beq     t1,zr,_SNCPU_Read16PlainTrap
#else
        beq		t1,zr,_SNCPU_Read16_Slow					// if bankaddr==0 goto trap
#endif
        addu	t0,t1,R_Addr							// t0 = bank read addr +  R_Addr
        addiu   R_CpuCycle,R_CpuCycle,2

        subu    R_Cycles,R_Cycles,t2
		subu	R_Cycles, R_Cycles, t2					// consume cycles for second memory access

#if defined(SNCPU_ASM_VARIANT_PLAIN)
        lbu     R_Data,0(t0)
        lbu     t1,1(t0)
        sll     t2,t1,8
        or      R_Data,R_Data,t2
        jr      ra
        sb      t1,SNCPU_uOpenBus
#else
        lwr		R_Data, 0(t0)							// load word
        lwl		R_Data, 3(t0)
		SNCPU_SA1_TRACK(R_Addr,t2,2)

        andi	R_Data,R_Data,0xFFFF
		srl		t0,R_Data,8
		jr		ra
        sb		t0,SNCPU_uOpenBus
#endif

/* Trapped words use the byte path: each transaction gets its own
   cycle debit and open-bus value, and resolves the current memory map. */

/*
//
// _SNCPU_Read24
//
//  Inputs:
//		R_pCPU -> cpu state
//		R_Addr = ??aaaaaa
//
//	Outputs:
//  	R_Data = 00dddddd
//
//  Destroyed:
//		t0-t2
//		SP_RA0
//
*/

_SNCPU_Read24:
#if defined(SNCPU_ASM_VARIANT_PLAIN)
        /* All three bytes must be in the same directly mapped 8 KiB page.
           Byte loads avoid reading a fourth byte beyond the mapping. The
           caller handles 16-bit bank wrapping; I/O and page crossings keep
           the original byte-by-byte path. No SA-1 accounting is bypassed. */
        andi    t0,R_Addr,SNCPU_BANK_MASK
        sltiu   t0,t0,(SNCPU_BANK_SIZE-2)
        beq     t0,zr,_SNCPU_Read24_Slow
        srl     t0,R_Addr,SNCPU_BANK_SHIFT
        sll     t0,t0,4
        addu    t0,t0,R_pCpu
        lw      t1,SNCPU_pMem(t0)
        lbu     t2,SNCPU_uBankCycle(t0)
        beq     t1,zr,_SNCPU_Read24_Slow
        addu    t0,t1,R_Addr
        subu    R_Cycles,R_Cycles,t2
        subu    R_Cycles,R_Cycles,t2
        subu    R_Cycles,R_Cycles,t2
        addiu   R_CpuCycle,R_CpuCycle,3
        lbu     R_Data,0(t0)
        lbu     t1,1(t0)
        lbu     t2,2(t0)
        sll     t1,t1,8
        sb      t2,SNCPU_uOpenBus
        sll     t2,t2,16
        or      R_Data,R_Data,t1
        jr      ra
        or      R_Data,R_Data,t2
_SNCPU_Read24_Slow:
#endif
		sw		ra, SP_RA0
        sw		zr,SP_Data0

		jal		_SNCPU_Read8		// read addr + 0  (0000XX)
        addiu	R_Addr,R_Addr,0
        sb		R_Data,SP_Data0

		jal		_SNCPU_Read8		// read addr + 1  (00XX00)
        addiu	R_Addr,R_Addr,1
        sb		R_Data,SP_Data1

		jal		_SNCPU_Read8		// read addr + 2  (XX0000)
        addiu	R_Addr,R_Addr,1
        sb		R_Data,SP_Data2

		lw		ra, SP_RA0
        lw		R_Data,SP_Data0

		jr		ra					// return
        addiu	R_Addr,R_Addr,-2

/* Word and long pointer/data reads wrap the low 16 address bits while
   preserving the bank.  The normal path still uses the original fast reader;
   only the one or two boundary addresses take the byte-wise path. */
_SNCPU_Read16Wrap16:
		andi	t0,R_Addr,0xFFFF
		xori	t0,t0,0xFFFF
		bne		t0,zr,_SNCPU_Read16
		nop

		sw		ra,SP_RA0
		jal		_SNCPU_Read8
		nop
		sb		R_Data,SP_Data0

		lui		t0,0x00FF
		and		R_Addr,R_Addr,t0
		jal		_SNCPU_Read8
		nop
		sb		R_Data,SP_Data1

		lw		ra,SP_RA0
		jr		ra
		lhu		R_Data,SP_Data0

/* (dp,X): only a page-end pointer needs special handling.  E mode
   wraps the high byte in the effective page even when DL is nonzero. */
_SNCPU_Read16DPX:
        andi    t0,R_Addr,0x00FF
        xori    t0,t0,0x00FF
        bne     t0,zr,_SNCPU_Read16
        nop
        lbu     t1,SNCPU_rE
        beq     t1,zr,_SNCPU_Read16Wrap16
        nop
        b       _SNCPU_Read16DPBytes
        andi    t0,R_Addr,0xFF00

/* Direct-page indirect pointers additionally wrap inside D's page in
   emulation mode when DL is zero.  R_DPMASK contains both that page base and
   the regular $FFFF bank-wrap mask. */
_SNCPU_Read16DP:
#if defined(SNCPU_ASM_VARIANT_PLAIN)
        andi    t0,R_Addr,0x00FF
        xori    t0,t0,0x00FF
        bne     t0,zr,_SNCPU_Read16
        addiu   t0,R_Addr,1
#else
        addiu   t0,R_Addr,1
#endif
		andi	t1,R_DPMASK,0xFFFF
		and		t0,t0,t1
		srl		t1,R_DPMASK,16
		andi	t1,t1,0xFF00
		or		t0,t0,t1
		addiu	t1,R_Addr,1
		beq		t0,t1,_SNCPU_Read16
		nop

_SNCPU_Read16DPBytes:
		sw		ra,SP_RA0
		sw		t0,SP_WrapAddr
		jal		_SNCPU_Read8
		nop
		sb		R_Data,SP_Data0

		lw		R_Addr,SP_WrapAddr
		jal		_SNCPU_Read8
		nop
		sb		R_Data,SP_Data1

		lw		ra,SP_RA0
		jr		ra
		lhu		R_Data,SP_Data0

_SNCPU_Read24Wrap16:
		andi	t0,R_Addr,0xFFFF
		li		t1,0xFFFE
		sltu	t0,t0,t1
		bne		t0,zr,_SNCPU_Read24
		nop

		sw		ra,SP_RA0
		sw		R_Addr,SP_WrapAddr
		sw		zr,SP_Data0
		jal		_SNCPU_Read8
		nop
		sb		R_Data,SP_Data0

		lw		t0,SP_WrapAddr
		lui		t1,0x00FF
		and		t1,t0,t1
		addiu	t0,t0,1
		andi	t0,t0,0xFFFF
		or		R_Addr,t0,t1
		jal		_SNCPU_Read8
		nop
		sb		R_Data,SP_Data1

		lw		t0,SP_WrapAddr
		lui		t1,0x00FF
		and		t1,t0,t1
		addiu	t0,t0,2
		andi	t0,t0,0xFFFF
		or		R_Addr,t0,t1
		jal		_SNCPU_Read8
		nop
		sb		R_Data,SP_Data2

		lw		ra,SP_RA0
		jr		ra
		lw		R_Data,SP_Data0

/*
//
// _SNCPU_Fetch8
//
//  Inputs:
//		R_pCPU -> cpu state
//		R_PC   = 24-bit PC
//
//	Outputs:
//  	R_Data = 000000dd
//
//  Destroyed:
//		t0-t2
//		R_Addr
//
*/

_SNCPU_Fetch8:
_SNCPU_Fetch8Fast:
		bltz	R_PCCount,_SNCPU_Fetch8Update
		addiu	R_PCCount,R_PCCount,-1

#if defined(SNCPU_ASM_VARIANT_PLAIN)
_SNCPU_Fetch8Mapped:
#endif
#if !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_SA1) && !defined(SNCPU_ASM_VARIANT_HOST)
		lwu		t0,SP_PCBank
		subu	R_Addr,R_PC,t0
#endif
		addiu	R_CpuCycle,R_CpuCycle,1
		lbu		R_Data,0(R_PC)
        addiu	R_PC,R_PC,1
        subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		SNCPU_SA1_TRACK_PC(R_Addr,R_PCCycles,1)

		jr		ra
        sb		R_Data,SNCPU_uOpenBus

_SNCPU_Fetch8Update:
		lwu		t0,SP_PCBank			// restore PC to normal

        subu	R_PC, R_PC, t0

        sh		R_PC,SNCPU_rPC	  		// dont allow PB to change. It may only change by a SETPC24
        lwu		R_PC,SNCPU_rPC

		srl		t0,R_PC,SNCPU_BANK_SHIFT					// t0 = pc bank
        sll		t0,t0,4										// t0 = (bank << 4) & bank mask
        addu	t0,t0,R_pCpu								// t0 -> Bank[bank]

        lw		t1,SNCPU_pMem(t0)							// t1 = bank read addr
        lbu		R_PCCycles,SNCPU_uBankCycle(t0)				// R_PCCycles = bank cycle count

        beq		t1,zr,_SNCPU_Fetch8Trap   					// if bankaddr==0 goto trap
        sw		t1,SP_PCBank								// save pcbank
#if !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_SA1)
#if !defined(SNCPU_ASM_VARIANT_HOST)
		lw t0,SP_SA1Track
		beq t0,zr,1f
#endif
		srl t0,R_PC,SNCPU_BANK_SHIFT
		andi t0,t0,0x7FF
		lui t2,%hi(g_SNCPU_SA1HostBusPage)
		addiu t2,t2,%lo(g_SNCPU_SA1HostBusPage)
		addu t0,t0,t2
		lbu t0,0(t0)
		sw t0,SP_SA1PCType
1:
#endif

        andi	R_PCCount, R_PC, SNCPU_BANK_MASK		// R_PCCount = PC & 0x1FFF ^ 0x1FFF
        xori	R_PCCount, R_PCCount, SNCPU_BANK_MASK

#if defined(SNCPU_ASM_VARIANT_PLAIN)
        /* The newly mapped page contains this byte by construction. */
        addu    R_PC,t1,R_PC
        j       _SNCPU_Fetch8Mapped
        addiu   R_PCCount,R_PCCount,-1
#else
		j		_SNCPU_Fetch8Fast        					// refetch byte
        addu	R_PC,t1,R_PC  								// R_PC -> bank read addr +  R_PC
#endif

_SNCPU_Fetch8Trap:
		lui		R_PCCount,0xC000							// invalidate PCCount
        move	R_Addr, R_PC								// perform trap at PC address
		j		_SNCPU_Read8
        addiu	R_PC,R_PC,1

_SNCPU_Fetch8Slow:
		move	R_Addr, R_PC

		j		_SNCPU_Read8
        addiu	R_PC,R_PC,1		// increment pc

/*
//
// _SNCPU_Fetch16
//
//  Inputs:
//		R_pCPU -> cpu state
//		R_PC   = 24-bit PC
//
//	Outputs:
//  	R_Data = 0000dddd
//
//  Destroyed:
//		t0-t2
//		R_Addr
//		SP_RA0
//
//
*/

_SNCPU_Fetch16:

_SNCPU_Fetch16Fast:
#if defined(SNCPU_ASM_VARIANT_PLAIN)
        blez    R_PCCount,_SNCPU_Fetch16Trap
        addiu   R_PCCount,R_PCCount,-2
#else
        addiu   R_PCCount,R_PCCount,-2
        blez    R_PCCount,_SNCPU_Fetch16Trap
        nop
#endif
		addiu	R_CpuCycle,R_CpuCycle,2

#if !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_SA1) && !defined(SNCPU_ASM_VARIANT_HOST)
		lwu		t0,SP_PCBank
		subu	R_Addr,R_PC,t0
#endif

#if defined(SNCPU_ASM_VARIANT_PLAIN)
        lbu     R_Data,0(R_PC)
        lbu     t1,1(R_PC)
        addiu   R_PC,R_PC,2
        sll     t0,t1,8
        or      R_Data,R_Data,t0
        sb      t1,SNCPU_uOpenBus
#else
		lwr		R_Data,0(R_PC)
		lwl		R_Data,3(R_PC)
		addiu	R_PC,R_PC,2
		andi	R_Data,R_Data,0xFFFF
		srl		t0,R_Data,8
		sb		t0,SNCPU_uOpenBus
#endif

#if defined(SNCPU_ASM_VARIANT_PLAIN)
		subu	R_Cycles,R_Cycles,R_PCCycles
		jr		ra
		subu	R_Cycles,R_Cycles,R_PCCycles
#elif defined(SNCPU_ASM_VARIANT_HOST)
        subu R_Cycles,R_Cycles,R_PCCycles
        subu R_Cycles,R_Cycles,R_PCCycles
        SNCPU_SA1_TRACK_PC(R_Addr,R_PCCycles,2)
        jr ra
        nop
#elif defined(SNCPU_SA1_ROM_EMPTY)
		subu R_Cycles,R_Cycles,R_PCCycles
		jr ra
		subu R_Cycles,R_Cycles,R_PCCycles
#elif defined(SNCPU_ASM_VARIANT_SA1)
		lw t0,SP_SA1RomEnd
		beq t0,zr,_SNCPU_Fetch16HostTiming
		nop
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		jr		ra
		nop
#else
		lw		t0,SP_SA1Exec
		beq		t0,zr,_SNCPU_Fetch16HostTiming
		nop
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		jr		ra
		nop
#endif

_SNCPU_Fetch16HostTiming:
		subu	R_Cycles,R_Cycles,R_PCCycles
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_TRACK_PC(R_Addr,R_PCCycles,2)
		jr		ra
		nop

_SNCPU_Fetch16Trap:
		sw		ra, SP_RA0

        jal		_SNCPU_Fetch8
		addiu	R_PCCount,R_PCCount,2

        jal		_SNCPU_Fetch8
        sb		R_Data,SP_Data0

        lw		ra, SP_RA0
        sb		R_Data,SP_Data1

        jr		ra
        lhu		R_Data,SP_Data0

_SNCPU_Fetch16Slow:
		move	R_Addr, R_PC

		j		_SNCPU_Read16
        addiu	R_PC,R_PC,2		// increment pc

/*
//
// _SNCPU_Fetch24
//
//  Inputs:
//		R_pCPU -> cpu state
//		R_PC   = 24-bit PC
//
//	Outputs:
//  	R_Data = 00dddddd
//
//  Destroyed:
//		t0-t2
//		R_Addr
//		SP_RA0
//
//
*/

_SNCPU_Fetch24:
_SNCPU_Fetch24Fast:
#if defined(SNCPU_ASM_VARIANT_PLAIN)
        slti    t0,R_PCCount,2
        bne     t0,zr,_SNCPU_Fetch24Trap
        addiu   R_PCCount,R_PCCount,-3
#else
		addiu	R_PCCount,R_PCCount,-3
		blez	R_PCCount,_SNCPU_Fetch24Trap
		nop
#endif
		addiu	R_CpuCycle,R_CpuCycle,3

#if !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_SA1) && !defined(SNCPU_ASM_VARIANT_HOST)
		lwu		t0,SP_PCBank
		subu	R_Addr,R_PC,t0
#endif
#if defined(SNCPU_ASM_VARIANT_PLAIN)
        lbu R_Data,0(R_PC)
        lbu t1,1(R_PC)
        lbu t2,2(R_PC)
        addiu R_PC,R_PC,3
        sll t1,t1,8
        sb t2,SNCPU_uOpenBus
        sll t2,t2,16
        or R_Data,R_Data,t1
        or R_Data,R_Data,t2
#else
		lwr		R_Data,0(R_PC)
		lwl		R_Data,3(R_PC)
		addiu	R_PC,R_PC,3
		sll		R_Data,R_Data,8
		srl		R_Data,R_Data,8
		srl		t0,R_Data,16
		sb		t0,SNCPU_uOpenBus
#endif

#if defined(SNCPU_ASM_VARIANT_PLAIN)
		subu	R_Cycles,R_Cycles,R_PCCycles
		subu	R_Cycles,R_Cycles,R_PCCycles
		jr		ra
		subu	R_Cycles,R_Cycles,R_PCCycles
#elif defined(SNCPU_ASM_VARIANT_HOST)
        subu R_Cycles,R_Cycles,R_PCCycles
        subu R_Cycles,R_Cycles,R_PCCycles
        subu R_Cycles,R_Cycles,R_PCCycles
        SNCPU_SA1_TRACK_PC(R_Addr,R_PCCycles,3)
        jr ra
        nop
#elif defined(SNCPU_SA1_ROM_EMPTY)
		subu R_Cycles,R_Cycles,R_PCCycles
		subu R_Cycles,R_Cycles,R_PCCycles
		jr ra
		subu R_Cycles,R_Cycles,R_PCCycles
#elif defined(SNCPU_ASM_VARIANT_SA1)
		lw t0,SP_SA1RomEnd
		beq t0,zr,_SNCPU_Fetch24HostTiming
		nop
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		jr		ra
		nop
#else
		lw		t0,SP_SA1Exec
		beq		t0,zr,_SNCPU_Fetch24HostTiming
		nop
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		jr		ra
		nop
#endif

_SNCPU_Fetch24HostTiming:
		subu	R_Cycles,R_Cycles,R_PCCycles
		subu	R_Cycles,R_Cycles,R_PCCycles
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_TRACK_PC(R_Addr,R_PCCycles,3)
		jr		ra
		nop

_SNCPU_Fetch24Trap:
		sw		ra, SP_RA0
        sw		zr, SP_Data0

        jal		_SNCPU_Fetch8
		addiu	R_PCCount,R_PCCount,3

        jal		_SNCPU_Fetch8
        sb		R_Data,SP_Data0

        jal		_SNCPU_Fetch8
        sb		R_Data,SP_Data1

        lw		ra, SP_RA0
        sb		R_Data,SP_Data2

        jr		ra
        lw		R_Data,SP_Data0

_SNCPU_Fetch24Slow:
		move	R_Addr, R_PC

		j		_SNCPU_Read24
        addiu	R_PC,R_PC,3		// increment pc

/*
//
// _SNCPU_ComposeFlags
//
//  Inputs:
//		R_pCPU -> cpu state
//		R_P 	= processor flags
//  	R_fN = N???????
//  	R_fZ = ZZZZZZZZ
//  	R_fC = 0000000C
//
//
//	Outputs:
//		R_P = flags | N | Z | C
//
//  Destroyed:
//
//
*/

_SNCPU_ComposeFlags:
		andi	R_P, R_P, (SNCPU_FLAG_C | SNCPU_FLAG_Z |SNCPU_FLAG_N) ^ 0xFFFF
        andi	R_fC, R_fC,1

        srl		t0,R_fN,8
        or		R_P, R_P, R_fC

        andi	t0,t0,0x80
        andi	R_fZ,R_fZ,0xFFFF

        or		R_P,R_P,t0

        or		t1,R_P,SNCPU_FLAG_Z

		jr		ra
        movz	R_P,t1,R_fZ

/*
//
// _SNCPU_DecomposeFlags
//
//  Inputs:
//		R_pCPU -> cpu state
//		R_P 	= processor flags (NZC)
//
//	Outputs:
//  	R_fN = N???????
//  	R_fZ = ZZZZZZZZ
//  	R_fC = 0000000C
//
//  Destroyed:
//		t0-t2
//
*/

_SNCPU_DecomposeFlags:
		andi	R_fZ, R_P, SNCPU_FLAG_Z
		andi	R_fC, R_P, SNCPU_FLAG_C
		sll		R_fN, R_P, 8
        xori	R_fZ, R_fZ, SNCPU_FLAG_Z

        andi	t0,R_P, SNCPU_FLAG_X
        andi	t1,R_X, 0xFF
        andi	t2,R_Y, 0xFF
        movn	R_X,t1,t0
		j		_SNCPU_UpdateOpTable
        movn	R_Y,t2,t0

/*
//
// _SNCPU_UpdateOpTable
//
//  Inputs:
//		R_pCPU -> cpu state
//		R_P 		= processor flags
//		SNCPU_rE 	= E-bit
//
//	Outputs:
//		R_pOpTable	-> opcode table
//
//	if e=0
//		R_DPMASK caches the direct-page mask/base/timing state
//
//	if e=1
//		R_DP is preserved (XCE never clears D on a real 65C816)
//		R_S		    = 0x01??
//		R_P		   |= SNCPU_FLAG_M | SNCPU_FLAG_X
//
//  Destroyed:
//		t0-t2
//
*/

_SNCPU_UpdateOpTable:
		lbu		t0, SNCPU_rE				// t0 = E bit
		andi	t1, R_P, 0x30				// t1 = M and X bits

        bne		t0,zr, _E1
        nop

// E=0
_E0:
		la		R_pOpTable, SNCPU_ASM_OPTABLE	// get pointer to optable base
		sll		t1,t1, 4 + 2				// t1 = opcode table offset

		j		_SNCPU_UpdateDPMask
        addu	R_pOpTable,R_pOpTable,t1

// E=1
_E1:
		la		R_pOpTable, SNCPU_ASM_OPTABLE	// get pointer to optable base
        addiu	R_pOpTable,R_pOpTable, 0x400*4	// point to E=1 instructions
        ori		R_P,R_P, SNCPU_FLAG_M | SNCPU_FLAG_X
        andi	R_X,R_X,0x00FF
        andi	R_Y,R_Y,0x00FF
        andi	R_S,R_S,0x00FF
		j		_SNCPU_UpdateDPMask
        ori		R_S,R_S,0x0100

// Refresh cached direct-page wrapping and timing state after E or D changes.
_SNCPU_UpdateDPMask:
		andi	t0,R_DP,0x00FF
		beq		t0,zr,_SNCPU_DPLowZero
		li		R_DPMASK,0x0000FFFF

		// DL != 0: full 16-bit arithmetic plus one 6-master-clock cycle.
		lui		R_DPMASK,0x0006
		jr		ra
		ori		R_DPMASK,R_DPMASK,0xFFFF

_SNCPU_DPLowZero:
		lbu		t0,SNCPU_rE
		beq		t0,zr,_SNCPU_DPMaskDone
		nop

		// E=1 and DL=0: wrap indexed operands inside D's selected page.
		andi	t0,R_DP,0xFF00
		sll		t0,t0,16
		ori		R_DPMASK,t0,0x00FF

_SNCPU_DPMaskDone:
		jr		ra
		nop

// adc sbc functions
//  R_t2 = R_t2 + R_t1

_SNCPU_ADC8:
        andi	R_P,R_P,SNCPU_FLAG_V ^ 0xFF		 // clear overflow flag
        addu	R_t2,R_t2,R_t1					 // dest = target + src
        addu	R_t2,R_t2,R_fC					 // dest+= carry
        xor		t1,t0,R_t1						 // t1= target ^ src
        xor		t2,t0,R_t2						 // t2= target ^ dest
        nor		t1,t1,zr						 // t1= ~(target ^ src)
        and		t1,t1,t2						 // t1 = (dest ^ target) &	~(target ^ src)
        srl		t1,t1,1							 // shift into bit position
        andi	t1,t1,SNCPU_FLAG_V
		andi t2,R_P,SNCPU_FLAG_D
		bne t2,zr,_SNCPU_ADC8_DECIMAL
		or R_P,R_P,t1

		jr		ra
		nop

_SNCPU_ADC16:
        andi	R_P,R_P,SNCPU_FLAG_V ^ 0xFF
        addu	R_t2,R_t2,R_t1
        addu	R_t2,R_t2,R_fC					 // dest+= carry
        xor		t1,t0,R_t1
        xor		t2,t0,R_t2
        nor		t1,t1,zr
        and		t1,t1,t2
        srl		t1,t1,9
        andi	t1,t1,SNCPU_FLAG_V
		andi t2,R_P,SNCPU_FLAG_D
		bne t2,zr,_SNCPU_ADC16_DECIMAL
		or R_P,R_P,t1

		jr		ra
		nop

_SNCPU_SBC8:
        andi	R_P,R_P,SNCPU_FLAG_V ^ 0xFF
        addu	R_t2,R_t2,R_t1
        addu	R_t2,R_t2,R_fC					 // dest+= carry
        xor		t1,t0,R_t1
        xor		t2,t0,R_t2
        nor		t1,t1,zr
        and		t1,t1,t2
        srl		t1,t1,1
        andi	t1,t1,SNCPU_FLAG_V
		andi t2,R_P,SNCPU_FLAG_D
		bne t2,zr,_SNCPU_SBC8_DECIMAL
		or R_P,R_P,t1

		jr		ra
		nop

_SNCPU_SBC16:
        andi	R_P,R_P,SNCPU_FLAG_V ^ 0xFF
        addu	R_t2,R_t2,R_t1
        addu	R_t2,R_t2,R_fC					 // dest+= carry
        xor		t1,t0,R_t1
        xor		t2,t0,R_t2
        nor		t1,t1,zr
        and		t1,t1,t2
        srl		t1,t1,9
        andi	t1,t1,SNCPU_FLAG_V
		andi t2,R_P,SNCPU_FLAG_D
		bne t2,zr,_SNCPU_SBC16_DECIMAL
		or R_P,R_P,t1

		jr		ra
		nop

#define _SNCPU_DECIMAL_CALL(_helper) \
		sw		ra,SP_RA0			;\
		SNCPU_SAVEREGSTATE()		;\
		andi	a0,R_fC,1			;\
		move	a1,t0				;\
		jal		_helper				;\
		move	a2,R_t1			;\
		move	R_t2,v0			;\
		SNCPU_LOADREGSTATE()		;\
		lw		ra,SP_RA0

/* Keep the C and PS2 interpreters on one decimal implementation.  Besides
   removing two subtly different algorithms, this preserves the real 65816
   behavior for invalid BCD digits, which several games and test ROMs probe. */
_SNCPU_ADC8_DECIMAL:
		_SNCPU_DECIMAL_CALL(_SNCpuDecimalADC8)
		andi	R_P,R_P,SNCPU_FLAG_V ^ 0xFFFF
		andi	t0,R_t2,0x0200
		srl		t0,t0,3
		jr		ra
		or		R_P,R_P,t0

_SNCPU_ADC16_DECIMAL:
		_SNCPU_DECIMAL_CALL(_SNCpuDecimalADC16)
		andi	R_P,R_P,SNCPU_FLAG_V ^ 0xFFFF
		li		t0,0x00020000
		and		t0,R_t2,t0
		srl		t0,t0,11
		jr		ra
		or		R_P,R_P,t0

_SNCPU_SBC8_DECIMAL:
		_SNCPU_DECIMAL_CALL(_SNCpuDecimalSBC8)
		jr		ra
		nop

_SNCPU_SBC16_DECIMAL:
		_SNCPU_DECIMAL_CALL(_SNCpuDecimalSBC16)
		jr		ra
		nop

/*
//
//	 _SNCPUExecute_ASM
//
//	 Inputs:
//
//	    a0 -> cpu state
//
//	 Outputs:
//
//	    none
//
//   Destroyed:
//
//
//
*/

#if !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_SA1) && !defined(SNCPU_ASM_VARIANT_HOST)
SNCPU_ASM_EXECUTE:
		b		_SNCPUExecute_ASM_SharedEntry
		move	a1,zr
SNCPUExecute_ASM_SA1:
		addiu	a1,zr,1
_SNCPUExecute_ASM_SharedEntry:
#elif defined(SNCPU_ASM_VARIANT_SA1)
SNCPU_ASM_EXECUTE:
        move a1,zr
SNCPU_ASM_SA1_BURST:
#else
SNCPU_ASM_EXECUTE:
#endif
		addiu	sp,sp,-SNCPU_STACK_SIZE
        sd		s0,0x00(sp)
        sd		s1,0x08(sp)
        sd		s2,0x10(sp)
        sd		s3,0x18(sp)
        sd		s4,0x20(sp)
        sd		s5,0x28(sp)
        sd		s6,0x30(sp)
        sd		s7,0x38(sp)
        sd		ra,0x40(sp)
        sd		fp,0x48(sp)

		move	R_pCpu, a0
#if defined(SNCPU_ASM_VARIANT_HOST)
        sd gp,SP_HostGP
        SNCPU_HOST_RELOAD_EVENTS()
        sw zr,SP_SA1PCType
#elif defined(SNCPU_ASM_VARIANT_PLAIN)
		/* No SA-1 sidecars are referenced by this specialization. */
#else
#if defined(SNCPU_ASM_VARIANT_SA1)
        sd gp,SP_HostGP
        sw a1,SP_SA1Burst
#else
		/* a1=0 selects the host recorder, a1=1 the SA-1 penalty paths. */
        sw zr,SP_SA1PCType
		sw a1,SP_SA1Exec
		xori t0,a1,1
		beq a1,zr,1f
		sw t0,SP_SA1Track
#endif
		/* Finalized rows stay immutable throughout an SA-1 entry. */
		lui t0,%hi(g_SNCPU_SA1BusDirtyEnd)
		addiu t0,t0,%lo(g_SNCPU_SA1BusDirtyEnd)
		lw t1,4(t0)
		lw t2,12(t0)
		sw t1,SP_SA1RomEnd
		sw t2,SP_SA1IramEnd
#if defined(SNCPU_ASM_VARIANT_SA1)
        lw t1,8(t0)
        sw t1,SP_SA1BWEnd
#endif
1:
#endif

		/* Entry initializes all interpreter-private registers below; never
		   load uninitialized spill slots from the fresh stack frame. */
		SNCPU_LOADARCHSTATE();
        SNCPU_SA1_REFRESH_CLOCK();

        jal		_SNCPU_DecomposeFlags		// decompose flags
        nop

        // setup PC
		lwu		R_PC, SNCPU_rPC
#if defined(SNCPU_ASM_VARIANT_PLAIN)
        /* The architectural PC is already normalized on entry. Skip the
           invalid-cursor probe and operand-fetch round trip. */
        blez    R_Cycles,_SNCPUExecute_DoneNoRewind
        sw      zr,SP_PCBank
        b       _SNCPU_ExecuteMapPC
        srl     t0,R_PC,SNCPU_BANK_SHIFT
#else
		sw		zr,SP_PCBank
        move	R_PCCycles,zr
		lui		R_PCCount,0xC000							// invalidate PCCount
#endif

#if !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_HOST)
        /* SA-1 often enters for only one or two instructions. Map the
           initial PC directly instead of bouncing through Fetch8Update
           and its subroutine return. Only mapped pages qualify; traps
           retain the canonical fetch path. Host bus recording is unchanged. */
#if !defined(SNCPU_ASM_VARIANT_SA1)
        lw      t0,SP_SA1Exec
        beq     t0,zr,_SNCPUExecute_Loop
        nop
#endif
        srl     t0,R_PC,SNCPU_BANK_SHIFT
        sll     t0,t0,4
        addu    t0,t0,R_pCpu
        lw      t1,SNCPU_pMem(t0)
        beq     t1,zr,_SNCPUExecute_Loop
        lbu     R_PCCycles,SNCPU_uBankCycle(t0)
        sw      t1,SP_PCBank
        andi    R_PCCount,R_PC,SNCPU_BANK_MASK
        xori    R_PCCount,R_PCCount,SNCPU_BANK_MASK
        addu    R_PC,R_PC,t1
#endif

// interpreter loop

	// fetch opcode
_SNCPUExecute_Loop:

		bltz	R_PCCount,_SNCPU_ExecuteFetchUpdate
		addiu	R_PCCount,R_PCCount,-1

#if !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_SA1) && !defined(SNCPU_ASM_VARIANT_HOST)
		lwu		t1,SP_PCBank
		subu	R_Addr,R_PC,t1
#endif
#if defined(SNCPU_ASM_VARIANT_PLAIN)
_SNCPU_ExecuteMappedOpcode:
#endif
		lbu		R_Data,0(R_PC)

		blez	R_Cycles, _SNCPUExecute_Done
        addiu	R_PC,R_PC,1

        // Only count the opcode when it will execute. The terminal probe
        // above rewinds PC at Done and must not advance the 5A22 math clock.
#if defined(SNCPU_ASM_VARIANT_PLAIN)
        // Schedule independent clock/open-bus work around the dispatch-table
        // load instead of a dependent LW/JR pair (EE Core manual 2.3.2).
        sll     t0,R_Data,2
        addiu   R_CpuCycle,R_CpuCycle,1
        addu    t0,t0,R_pOpTable
        lw      t0,0(t0)
        subu    R_Cycles,R_Cycles,R_PCCycles
        jr      t0
        sb      R_Data,SNCPU_uOpenBus
#else
        addiu   R_CpuCycle,R_CpuCycle,1
        sb      R_Data,SNCPU_uOpenBus
        subu    R_Cycles,R_Cycles,R_PCCycles
        SNCPU_SA1_ROM_PENALTY(R_PCCycles)
        SNCPU_SA1_TRACK_PC(R_Addr,R_PCCycles,1)

        sll     t0,R_Data,2
        addu    t0,t0,R_pOpTable
        lw      t0,0(t0)
        jr      t0
        nop
#endif

_SNCPU_ExecuteFetchUpdate:
#if defined(SNCPU_ASM_VARIANT_SA1)
        blez R_Cycles,_SNCPU_SA1BurstAtFetchBoundary
        nop
#else
        blez R_Cycles,_SNCPUExecute_DoneNoRewind
        nop
#endif
#if defined(SNCPU_ASM_VARIANT_PLAIN)
        /* Normalize only at a page crossing or an invalidated cursor.
           PB must not change at the $ffff -> $0000 boundary. */
        lwu     t0,SP_PCBank
        subu    R_PC,R_PC,t0
        sh      R_PC,SNCPU_rPC
        lwu     R_PC,SNCPU_rPC
        srl     t0,R_PC,SNCPU_BANK_SHIFT
_SNCPU_ExecuteMapPC:
        sll     t0,t0,4
        addu    t0,t0,R_pCpu
        lw      t1,SNCPU_pMem(t0)
        lbu     R_PCCycles,SNCPU_uBankCycle(t0)
        beq     t1,zr,_SNCPU_ExecuteFetchTrapped
        sw      t1,SP_PCBank
        andi    R_PCCount,R_PC,SNCPU_BANK_MASK
        xori    R_PCCount,R_PCCount,SNCPU_BANK_MASK
        addu    R_PC,R_PC,t1
        j       _SNCPU_ExecuteMappedOpcode
        addiu   R_PCCount,R_PCCount,-1
_SNCPU_ExecuteFetchTrapped:
        /* Preserve the original observable read callback and its clocks. */
        jal     _SNCPU_Fetch8Trap
        nop
#else
        jal _SNCPU_Fetch8Update
        nop
#endif

		sll		t0, R_Data, 2							// R_Data = opcode * 4
        addu	t0, t0, R_pOpTable  					// t0 = OpTable + opcode * 4
        lw		t0, 0x00(t0)							// t0 -> opcode function
        jr		t0
        nop

  /*

_SNCPUExecute_Loop:
		blez	R_Cycles, _SNCPUExecute_Done
        nop

		jal		_SNCPU_Fetch8
        nop

		sll		t0, R_Data, 2							// R_Data = opcode * 4

        addu	t0, t0, R_pOpTable  					// t0 = OpTable + opcode * 4

        lw		t0, 0x00(t0)							// t0 -> opcode function

        jr		t0
        nop
*/

_SNCPUExecute_Abort:
#if defined(SNCPU_ASM_VARIANT_SA1)
        b _SNCPUExecute_DoneNoRewind
        addiu R_PC,R_PC,-1
#endif

_SNCPUExecute_Done:
        addiu R_PC,R_PC,-1
#if defined(SNCPU_ASM_VARIANT_SA1)
_SNCPU_SA1BurstAtFetchBoundary:
        b _SNCPU_SA1BurstBoundary
        addiu R_PCCount,R_PCCount,1

#include "snsa1burst_ee.inc"
#endif

_SNCPUExecute_DoneNoRewind:
		lw		t0,SP_PCBank
        subu	R_PC, R_PC, t0
		sh		R_PC, SNCPU_rPC     // remember, the PB is never updated! only the lower 16-bits of the PC are significant in the register

        jal		_SNCPU_ComposeFlags		// decompose flags
        nop

		/* No callback follows: the private spill slots are dead at exit. */
		SNCPU_SAVEARCHSTATE();
        SNCPU_HOST_FLUSH_EVENTS()

// cleanup stack frame

        ld		fp,0x48(sp)
        ld		ra,0x40(sp)
        ld		s7,0x38(sp)
        ld		s6,0x30(sp)
        ld		s5,0x28(sp)
        ld		s4,0x20(sp)
        ld		s3,0x18(sp)
        ld		s2,0x10(sp)
        ld		s1,0x08(sp)
        ld		s0,0x00(sp)
		jr		ra
		addiu	sp,sp,SNCPU_STACK_SIZE

		// addr_imm8_SEP_
	SNCPU_OP_E0(e2);
		SNCPU_FETCH8(R_t0);
        SNCPU_OR(R_P,R_t0);

		la		R_pOpTable, SNCPU_ASM_OPTABLE	// get pointer to optable base

        // set C flag
        andi 	t0,R_t0,SNCPU_FLAG_C
        or		R_fC, R_fC, t0

		// set N flag
        sll 	t1,R_t0,8
        or		R_fN, R_fN, t1

		// set Z flag
        andi 	t2,R_t0,SNCPU_FLAG_Z
        movn	R_fZ, zr, t2

        andi	t0,R_P, SNCPU_FLAG_X
        andi	t1,R_X, 0xFF
        andi	t2,R_Y, 0xFF
        movn	R_X,t1,t0
        movn	R_Y,t2,t0

		andi	t1, R_P, 0x30				// t1 = M and X bits

		sll		t1,t1, 4 + 2				// t1 = opcode table offset

        addu	R_pOpTable,R_pOpTable,t1

	SNCPU_ENDOP(1)

		// addr_imm8_REP_
	SNCPU_OP_E0(c2);
		SNCPU_FETCH8(R_t0);
        SNCPU_NOT8(R_t0);       // R_t0 = ~rep bits
        SNCPU_AND(R_P,R_t0);

		la		R_pOpTable, SNCPU_ASM_OPTABLE	// get pointer to optable base

        // clear C flag
        and		R_fC, R_fC, R_t0

		// clear N flag
        sll 	t1,R_t0,8
        and		R_fN, R_fN, t1

		// clear Z flag
        andi 	t2,R_t0,SNCPU_FLAG_Z
        movz	R_fZ, R_pOpTable, t2

		andi	t1, R_P, 0x30				// t1 = M and X bits

		sll		t1,t1, 4 + 2				// t1 = opcode table offset

        addu	R_pOpTable,R_pOpTable,t1
		SNCPU_CHECKIRQ(1)

	SNCPU_ENDOP(1)

		// addr_imm8_SEP_
	SNCPU_OP_E1(e2);
		SNCPU_FETCH8(R_t0);

        // set bits of P
        SNCPU_OR(R_P,R_t0);

        // set C flag
        andi 	t0,R_t0,SNCPU_FLAG_C
        or		R_fC, R_fC, t0

		// set N flag
        sll 	t1,R_t0,8
        or		R_fN, R_fN, t1

		// set Z flag
        andi 	t2,R_t0,SNCPU_FLAG_Z
        movn	R_fZ, zr, t2

        andi	t0,R_P, SNCPU_FLAG_X
        andi	t1,R_X, 0xFF
        andi	t2,R_Y, 0xFF
        movn	R_X,t1,t0
        movn	R_Y,t2,t0

		jal		_SNCPU_UpdateOpTable
        nop

	SNCPU_ENDOP(1)

		// addr_imm8_REP_
	SNCPU_OP_E1(c2);
		SNCPU_FETCH8(R_t0);

        // clear bits of P
        SNCPU_OR(R_P,R_t0);
        SNCPU_XOR(R_P,R_t0);

        // clear C flag
        andi 	t0,R_t0,SNCPU_FLAG_C
        or		R_fC, R_fC, t0
        xor		R_fC, R_fC, t0

		// clear N flag
        sll 	t1,R_t0,8
        or		R_fN, R_fN, t1
        xor		R_fN, R_fN, t1

		// clear Z flag
        andi 	t2,R_t0,SNCPU_FLAG_Z
        movn	R_fZ, R_t0, t2

		jal		_SNCPU_UpdateOpTable
        nop
		SNCPU_CHECKIRQ(1)

	SNCPU_ENDOP(1)

#if defined(SNCPU_ASM_VARIANT_PLAIN)
    /* Eight conditional branches share the same taken tail. No change to
       emulated timing; not-taken branches pay one extra native jump. */
    SNCPU_OP_ALL(10);
        SNCPU_GETFLAG_N(R_t1);
        SNCPU_FETCH8(R_t0)
        beq     R_t1,zr,_SNCPU_Branch8Taken
        sll     R_t0,R_t0,24
        j       _SNCPUExecute_Loop
        nop
    SNCPU_OP_ALL(30);
        SNCPU_GETFLAG_N(R_t1);
        SNCPU_FETCH8(R_t0)
        bne     R_t1,zr,_SNCPU_Branch8Taken
        sll     R_t0,R_t0,24
        j       _SNCPUExecute_Loop
        nop
    SNCPU_OP_ALL(f0);
        andi R_t1,R_fZ,0xFFFF
        SNCPU_FETCH8(R_t0)
        beq     R_t1,zr,_SNCPU_Branch8Taken
        sll     R_t0,R_t0,24
        j       _SNCPUExecute_Loop
        nop
    SNCPU_OP_ALL(d0);
        andi R_t1,R_fZ,0xFFFF
        SNCPU_FETCH8(R_t0)
        bne     R_t1,zr,_SNCPU_Branch8Taken
        sll     R_t0,R_t0,24
        j       _SNCPUExecute_Loop
        nop
    SNCPU_OP_ALL(90);
        SNCPU_FETCH8(R_t0)
        beq     R_fC,zr,_SNCPU_Branch8Taken
        sll     R_t0,R_t0,24
        j       _SNCPUExecute_Loop
        nop
    SNCPU_OP_ALL(b0);
        SNCPU_FETCH8(R_t0)
        bne     R_fC,zr,_SNCPU_Branch8Taken
        sll     R_t0,R_t0,24
        j       _SNCPUExecute_Loop
        nop
    SNCPU_OP_ALL(50);
        SNCPU_GETFLAG_V(R_t1);
        SNCPU_FETCH8(R_t0)
        beq     R_t1,zr,_SNCPU_Branch8Taken
        sll     R_t0,R_t0,24
        j       _SNCPUExecute_Loop
        nop
    SNCPU_OP_ALL(70);
        SNCPU_GETFLAG_V(R_t1);
        SNCPU_FETCH8(R_t0)
        bne     R_t1,zr,_SNCPU_Branch8Taken
        sll     R_t0,R_t0,24
        j       _SNCPUExecute_Loop
        nop
    SNCPU_OP_ALL(80);
        SNCPU_FETCH8(R_t0)
        sll     R_t0,R_t0,24
_SNCPU_Branch8Taken:
        sra     R_t0,R_t0,24
        SNCPU_BREL8_PC16(R_t0);
    SNCPU_ENDOP(1)
#else
	SNCPU_OP_ALL(10);
		// BPL N=0
        SNCPU_GETFLAG_N(R_t1);
		SNCPU_FETCH8(R_t0)

        SNCPU_BREAK_TRUE(R_t1)

        SNCPU_SHLI(R_t0,24)
        SNCPU_SRAI(R_t0,24)

		SNCPU_BREL8_PC16(R_t0);
	SNCPU_ENDOP(1)

	SNCPU_OP_ALL(30);
		// BMI N=1
        SNCPU_GETFLAG_N(R_t1);
		SNCPU_FETCH8(R_t0)

        SNCPU_BREAK_FALSE(R_t1);

        SNCPU_SHLI(R_t0,24)
        SNCPU_SRAI(R_t0,24)

		SNCPU_BREL8_PC16(R_t0);
	SNCPU_ENDOP(1)

	SNCPU_OP_ALL(f0);
		// BEQ Z=1
        SNCPU_GETFLAG_Z(R_t1);
		SNCPU_FETCH8(R_t0)

        SNCPU_BREAK_FALSE(R_t1);

        SNCPU_SHLI(R_t0,24)
        SNCPU_SRAI(R_t0,24)

		SNCPU_BREL8_PC16(R_t0);
	SNCPU_ENDOP(1)

	SNCPU_OP_ALL(d0);
		// BNE Z=0
        SNCPU_GETFLAG_Z(R_t1);
		SNCPU_FETCH8(R_t0)

        SNCPU_BREAK_TRUE(R_t1);

        SNCPU_SHLI(R_t0,24)
        SNCPU_SRAI(R_t0,24)

		SNCPU_BREL8_PC16(R_t0);
	SNCPU_ENDOP(1)

	SNCPU_OP_ALL(90);
		// BCC
        SNCPU_GETFLAG_C(R_t1);
		SNCPU_FETCH8(R_t0)

        SNCPU_BREAK_TRUE(R_t1);

        SNCPU_SHLI(R_t0,24)
        SNCPU_SRAI(R_t0,24)

		SNCPU_BREL8_PC16(R_t0);
	SNCPU_ENDOP(1)

	SNCPU_OP_ALL(b0);
		// BCS
        SNCPU_GETFLAG_C(R_t1);
		SNCPU_FETCH8(R_t0)

        SNCPU_BREAK_FALSE(R_t1);

        SNCPU_SHLI(R_t0,24)
        SNCPU_SRAI(R_t0,24)

		SNCPU_BREL8_PC16(R_t0);
	SNCPU_ENDOP(1)

	SNCPU_OP_ALL(50);
		// BVC
        SNCPU_GETFLAG_V(R_t1);
		SNCPU_FETCH8(R_t0)

        SNCPU_BREAK_TRUE(R_t1);

        SNCPU_SHLI(R_t0,24)
        SNCPU_SRAI(R_t0,24)

		SNCPU_BREL8_PC16(R_t0);
	SNCPU_ENDOP(1)

	SNCPU_OP_ALL(70);
		// BVS
        SNCPU_GETFLAG_V(R_t1);
		SNCPU_FETCH8(R_t0)

        SNCPU_BREAK_FALSE(R_t1);

        SNCPU_SHLI(R_t0,24)
        SNCPU_SRAI(R_t0,24)

		SNCPU_BREL8_PC16(R_t0);
	SNCPU_ENDOP(1)

	SNCPU_OP_ALL(80);
		// BRA
		SNCPU_FETCH8(R_t0)

        SNCPU_SHLI(R_t0,24)
        SNCPU_SRAI(R_t0,24)

		SNCPU_BREL8_PC16(R_t0);
	SNCPU_ENDOP(1)

#endif

	SNCPU_OP_ALL(82);

		// BRL
		SNCPU_FETCH16(R_t0)

		SNCPU_SHLI(R_t0,16)
		SNCPU_SRAI(R_t0,16)

		SNCPU_BREL_PC16(R_t0);
	SNCPU_ENDOP(1)

	SNCPU_OP_X0(54);

		// MVN
        SNCPU_FETCH8(R_t0)		// dest bank
        SNCPU_FETCH8(R_t1)		// src bank

		/* SA-1 games use MVN $00,$00 as an I-RAM memcpy primitive.  The
		   architectural instruction remains interruptible at byte boundaries,
		   but re-fetching 54/00/00 and redispatching for every byte is pure
		   emulator overhead. Batch only while both 16-bit addresses are in
		   the two real I-RAM windows; all other cases keep the generic path. */

#if !defined(SNCPU_ASM_VARIANT_PLAIN) && !defined(SNCPU_ASM_VARIANT_HOST)
#if defined(SNCPU_ASM_VARIANT_SA1)
		or		t0,R_t0,R_t1
#else
		lw		t0,SP_SA1Exec
		beq		t0,zr,_SNCPU_MVN_X0_Normal
		or		t0,R_t0,R_t1
#endif
		bne		t0,zr,_SNCPU_MVN_X0_Normal
		nop
        /* Virtual refetch is safe only for three bytes within one directly
           mapped ROM page. RAM execution may modify the opcode/operands. */
        bltz    R_PCCount,_SNCPU_MVN_X0_Normal
        lwu     t0,SP_PCBank
        subu    t0,R_PC,t0
        andi    t1,t0,SNCPU_BANK_MASK
        sltiu   t1,t1,3
        bne     t1,zr,_SNCPU_MVN_X0_Normal
        addiu   t0,t0,-3
        srl     t0,t0,SNCPU_BANK_SHIFT
        sll     t0,t0,4
        addu    t0,t0,R_pCpu
        lbu     t1,SNCPU_uSA1Bus(t0)
        addiu   t2,zr,SNCPU_SA1_BUS_ROM
        bne     t1,t2,_SNCPU_MVN_X0_Normal
        nop
		lui		t0,%hi(g_SNCPU_SA1BWRAMMap)
		lw		t0,%lo(g_SNCPU_SA1BWRAMMap)(t0)
		andi		t0,t0,0x80
		bne		t0,zr,_SNCPU_MVN_X0_Normal
		nop

		/* source X: I-RAM or the linear $6000-$7FFF BW-RAM window */
		sltiu		t0,R_X,0x0800
		bne		t0,zr,_SNCPU_SA1_MVN00_X0_CheckY
		nop
		sltiu		t0,R_X,0x3000
		bne		t0,zr,_SNCPU_MVN_X0_Normal
		nop
		sltiu		t0,R_X,0x3800
		bne		t0,zr,_SNCPU_SA1_MVN00_X0_CheckY
		nop
		sltiu		t0,R_X,0x6000
		bne		t0,zr,_SNCPU_MVN_X0_Normal
		nop
		srl		t0,R_X,15
		bne		t0,zr,_SNCPU_MVN_X0_Normal
		nop

_SNCPU_SA1_MVN00_X0_CheckY:
		/* destination Y: $0000-$07FF or $3000-$37FF */
		sltiu		t0,R_Y,0x0800
		bne		t0,zr,_SNCPU_SA1_MVN00_X0_Transfer
		move	R_DB,zr
		sltiu		t0,R_Y,0x3000
		bne		t0,zr,_SNCPU_MVN_X0_Normal
		nop
		sltiu		t0,R_Y,0x3800
		bne		t0,zr,_SNCPU_SA1_MVN00_X0_SetDB
		nop
		sltiu		t0,R_Y,0x6000
		bne		t0,zr,_SNCPU_MVN_X0_Normal
		nop
		srl		t0,R_Y,15
		bne		t0,zr,_SNCPU_MVN_X0_Normal
		nop
_SNCPU_SA1_MVN00_X0_SetDB:
		move	R_DB,zr

_SNCPU_SA1_MVN00_X0_Transfer:
		/* PC/PCCount are currently after the two bank operands. */
		move	R_Addr,R_X
		jal		_SNCPU_Read8
		nop
		move	R_Addr,R_Y
		jal		_SNCPU_Write8
		nop

		addiu	R_X,R_X,1
		addiu	R_Y,R_Y,1
		andi	R_X,R_X,0xFFFF
		andi	R_Y,R_Y,0xFFFF

		/* Two internal clocks complete the normal 7-clock MVN byte:
		   opcode + two operands + read + write + two internal. */
		addiu	R_CpuCycle,R_CpuCycle,2
		addiu	R_Cycles,R_Cycles,-(2 * SNCPU_CYCLE_FAST)
		move	t0,R_A
		addiu	R_A,R_A,-1
		andi	R_A,R_A,0xFFFF
		beq		t0,zr,_SNCPU_SA1_MVN00_X0_Final
		nop

		/* Non-final MVN bytes architecturally rewind to the opcode. */
		addiu	R_PC,R_PC,-3
		addiu	R_PCCount,R_PCCount,3
#if defined(SNCPU_ASM_VARIANT_SA1)
        blez R_Cycles,_SNCPU_SA1BurstBoundary
        nop
#else
		blez	R_Cycles,_SNCPUExecute_DoneNoRewind
		nop
#endif

		/* Stop batching before either pointer leaves I-RAM. The next byte then
		   runs through the ordinary instruction path with identical state. */
		sltiu		t0,R_X,0x0800
		bne		t0,zr,_SNCPU_SA1_MVN00_X0_NextY
		nop
		sltiu		t0,R_X,0x3000
		bne		t0,zr,_SNCPUExecute_Loop
		nop
		sltiu		t0,R_X,0x3800
		bne		t0,zr,_SNCPU_SA1_MVN00_X0_NextY
		nop
		sltiu		t0,R_X,0x6000
		bne		t0,zr,_SNCPUExecute_Loop
		nop
		srl		t0,R_X,15
		bne		t0,zr,_SNCPUExecute_Loop
		nop

_SNCPU_SA1_MVN00_X0_NextY:
		sltiu		t0,R_Y,0x0800
		bne		t0,zr,_SNCPU_SA1_MVN00_X0_VirtualFetch
		nop
		sltiu		t0,R_Y,0x3000
		bne		t0,zr,_SNCPUExecute_Loop
		nop
		sltiu		t0,R_Y,0x3800
		bne		t0,zr,_SNCPU_SA1_MVN00_X0_VirtualFetch
		nop
		sltiu		t0,R_Y,0x6000
		bne		t0,zr,_SNCPUExecute_Loop
		nop
		srl		t0,R_Y,15
		bne		t0,zr,_SNCPUExecute_Loop
		nop

_SNCPU_SA1_MVN00_X0_VirtualFetch:
		/* Reproduce the three ROM bus phases without physically re-reading the
		   immutable opcode/operands. This keeps SA-1/S-CPU contention timing. */
		addiu	R_PC,R_PC,3
		addiu	R_PCCount,R_PCCount,-3
		addiu	R_CpuCycle,R_CpuCycle,3
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		subu	R_Cycles,R_Cycles,R_PCCycles
		SNCPU_SA1_ROM_PENALTY(R_PCCycles)
		b		_SNCPU_SA1_MVN00_X0_Transfer
		nop

_SNCPU_SA1_MVN00_X0_Final:
		/* Final byte does not rewind; execution continues after the operands. */
		j		_SNCPUExecute_Loop
		nop
#endif

_SNCPU_MVN_X0_Normal:
        SNCPU_SHLI(R_t0,16)
        SNCPU_SHLI(R_t1,16)

        SNCPU_SET_DB(R_t0)		// set DB

        SNCPU_OR(R_t0, R_Y)
        SNCPU_OR(R_t1, R_X)

        SNCPU_READ8(R_t1, R_t2)
        SNCPU_WRITE8(R_t0,R_t2)

        SNCPU_ADDI(R_X, 1)
        SNCPU_ADDI(R_Y, 1)
        SNCPU_ANDI(R_X,0xFFFF)
        SNCPU_ANDI(R_Y,0xFFFF)

        addiu	t0,R_PC,-3			// if A!=0, PC-=3
        addiu	t1,R_PCCount, 3		//  PCCount+=3 also
        movn R_PC,t0,R_A
        movn R_PCCount,t1,R_A
        /* A rewind spanning a mapped page needs a new mapping. */
        sltiu t0,R_PCCount,SNCPU_BANK_SIZE
        lui t1,0xC000
        movz R_PCCount,t1,t0
        SNCPU_ADDI(R_A,-1)
        SNCPU_ANDI(R_A,0xFFFF)
	SNCPU_ENDOP(2)

	SNCPU_OP_X1E1(54);

		// MVN
        SNCPU_FETCH8(R_t0)		// dest bank
        SNCPU_FETCH8(R_t1)		// src bank

        SNCPU_SHLI(R_t0,16)
        SNCPU_SHLI(R_t1,16)

        SNCPU_SET_DB(R_t0)		// set DB

        SNCPU_OR(R_t0, R_Y)
        SNCPU_OR(R_t1, R_X)

        SNCPU_READ8(R_t1, R_t2)
        SNCPU_WRITE8(R_t0,R_t2)

        SNCPU_ADDI(R_X, 1)
        SNCPU_ADDI(R_Y, 1)
        SNCPU_ANDI(R_X,0xFF)
        SNCPU_ANDI(R_Y,0xFF)

        addiu	t0,R_PC,-3			// if A!=0, PC-=3
        addiu	t1,R_PCCount, 3		//  PCCount+=3 also
        movn R_PC,t0,R_A
        movn R_PCCount,t1,R_A
        /* A rewind spanning a mapped page needs a new mapping. */
        sltiu t0,R_PCCount,SNCPU_BANK_SIZE
        lui t1,0xC000
        movz R_PCCount,t1,t0
        SNCPU_ADDI(R_A,-1)
        SNCPU_ANDI(R_A,0xFFFF)
	SNCPU_ENDOP(2)

	SNCPU_OP_X0(44);

		// MVP
        SNCPU_FETCH8(R_t0)		// dest bank
        SNCPU_FETCH8(R_t1)		// src bank

        SNCPU_SHLI(R_t0,16)
        SNCPU_SHLI(R_t1,16)

        SNCPU_SET_DB(R_t0)		// set DB

        SNCPU_OR(R_t0, R_Y)
        SNCPU_OR(R_t1, R_X)

        SNCPU_READ8(R_t1, R_t2)
        SNCPU_WRITE8(R_t0,R_t2)

        SNCPU_ADDI(R_X, -1)
        SNCPU_ADDI(R_Y, -1)
        SNCPU_ANDI(R_X,0xFFFF)
        SNCPU_ANDI(R_Y,0xFFFF)

        addiu	t0,R_PC,-3			// if A!=0, PC-=3
        addiu	t1,R_PCCount, 3		//  PCCount+=3 also
        movn R_PC,t0,R_A
        movn R_PCCount,t1,R_A
        /* A rewind spanning a mapped page needs a new mapping. */
        sltiu t0,R_PCCount,SNCPU_BANK_SIZE
        lui t1,0xC000
        movz R_PCCount,t1,t0
        SNCPU_ADDI(R_A,-1)
        SNCPU_ANDI(R_A,0xFFFF)
	SNCPU_ENDOP(2)

	SNCPU_OP_X1E1(44);

		// MVP
        SNCPU_FETCH8(R_t0)		// dest bank
        SNCPU_FETCH8(R_t1)		// src bank

        SNCPU_SHLI(R_t0,16)
        SNCPU_SHLI(R_t1,16)

        SNCPU_SET_DB(R_t0)		// set DB

        SNCPU_OR(R_t0, R_Y)
        SNCPU_OR(R_t1, R_X)

        SNCPU_READ8(R_t1, R_t2)
        SNCPU_WRITE8(R_t0,R_t2)

        SNCPU_ADDI(R_X, -1)
        SNCPU_ADDI(R_Y, -1)
        SNCPU_ANDI(R_X,0xFF)
        SNCPU_ANDI(R_Y,0xFF)

        addiu	t0,R_PC,-3			// if A!=0, PC-=3
        addiu	t1,R_PCCount, 3		//  PCCount+=3 also
        movn R_PC,t0,R_A
        movn R_PCCount,t1,R_A
        /* A rewind spanning a mapped page needs a new mapping. */
        sltiu t0,R_PCCount,SNCPU_BANK_SIZE
        lui t1,0xC000
        movz R_PCCount,t1,t0
        SNCPU_ADDI(R_A,-1)
        SNCPU_ANDI(R_A,0xFFFF)
	SNCPU_ENDOP(2)

	SNCPU_OP_ALL(cb);
		lbu		t0,SNCPU_uSignal

		andi	t1,t0,(SNCPU_SIGNAL_IRQ | SNCPU_SIGNAL_NMIEDGE)
		ori 	t0,t0,SNCPU_SIGNAL_WAI		// clear wai signal
		xori 	t0,t0,SNCPU_SIGNAL_WAI		// clear wai signal

		bne		t1,zr, _WAI_SkipIRQ
		nop

		// WAI; PC already points at the following instruction.
		ori		t0,t0,SNCPU_SIGNAL_WAI		// set wai signal
		sb		t0,SNCPU_uSignal
		addiu	R_CpuCycle,R_CpuCycle,3	// same entry cost as the C core
		move	R_Cycles,zr
		j		_SNCPUExecute_DoneNoRewind
		nop

_WAI_SkipIRQ:

		sb		t0,SNCPU_uSignal			// store new wai signal

	SNCPU_ENDOP(3)

// unimplemented, unused in mario

	SNCPU_OP_ALL(42);
		// WDM is a two-byte reserved instruction.  Its signature byte is
		// ignored, but still has to be consumed so execution resumes at the
		// following opcode instead of falling through into STP.
		SNCPU_FETCH8(R_t0)
	SNCPU_ENDOP(0)

	SNCPU_OP_ALL(db);
		// STP: latch the stopped state until reset.
		lbu		t0,SNCPU_uSignal
		ori		t0,t0,SNCPU_SIGNAL_STP
		sb		t0,SNCPU_uSignal
		addiu	R_CpuCycle,R_CpuCycle,3
		move	R_Cycles,zr
		j		_SNCPUExecute_DoneNoRewind
		nop

#include "op65816_mips.h"

