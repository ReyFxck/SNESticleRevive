/* Run another real scheduler slice while the S-CPU executes its verified
   status wait. The opcode cursor and 65C816 registers are still live.
   The host has no bus events left to record within this wait. */
_SNCPU_SA1BurstBoundary:
    lw t0,SP_SA1Burst
    beq t0,zr,_SNCPUExecute_DoneNoRewind
    nop
    lw t1,SNCPU_nAbortCycles
    lbu t2,SNCPU_uSignal
    or t1,t1,t2
    bne t1,zr,_SNCPUExecute_DoneNoRewind
    lw R_t0,SNCPU_pUserData

_SNCPU_SA1BurstCheck:
    lw t1,SA1_BURST_HIGH_DELTA(t0)
    beq t1,zr,_SNCPU_SA1BWMoveRead
    lw R_Addr,SA1_BURST_GRANTED(t0)
    andi t1,R_Addr,1
    beq t1,zr,_SNCPU_SA1BurstHighDone
    nop
    /* The low byte drives SFR and the high byte repeats it. */
    lbu t1,SA1_EE_REGS+0x09(R_t0)
    lbu t2,SA1_EE_REGS+0x100(R_t0)
    andi t1,t1,0x5f
    andi t2,t2,0xa0
    or t1,t1,t2
    sw t1,SA1_BURST_VALUE(t0)
    lw t2,SA1_BURST_STATUS(t0)
    bne t1,t2,_SNCPUExecute_DoneNoRewind
    lw R_Data,SA1_BURST_HIGH_DELTA(t0)
    b _SNCPU_SA1BurstAdvance
    nop

_SNCPU_SA1BurstHighDone:
    lw t1,SA1_BURST_LIMIT(t0)
    beq R_Addr,t1,_SNCPUExecute_DoneNoRewind
    lw R_Data,SA1_BURST_LOW_DELTA(t0)
    lbu t1,SA1_EE_REGS+0x100(R_t0)
    lbu t2,SA1_EE_REGS+0x01(R_t0)
    and t1,t1,t2
    andi t1,t1,0xa0
    bne t1,zr,_SNCPUExecute_DoneNoRewind
    nop

_SNCPU_SA1BWMoveRead:
    lbu t1,SA1_EE_CC1_ACTIVE(R_t0)
    bne t1,zr,_SNCPUExecute_DoneNoRewind
    lw t1,SA1_BW_MOVE_SOURCE(t0)
    lw t2,SA1_BW_MOVE_DESTINATION(t0)
    lbu R_t1,0(t1)
    sb R_t1,0(t2)
    lw R_t1,SA1_BW_MOVE_STEP(t0)
    addu t1,t1,R_t1
    addu t2,t2,R_t1
    sw t1,SA1_BW_MOVE_SOURCE(t0)
    sw t2,SA1_BW_MOVE_DESTINATION(t0)
    sw R_Addr,SA1_BW_MOVE_COPIED(t0)
    lw t1,SA1_BURST_LIMIT(t0)
    beq R_Addr,t1,_SNCPUExecute_DoneNoRewind
    lw R_Data,SA1_BURST_LOW_DELTA(t0)
    lbu t1,SA1_EE_REGS+0x100(R_t0)
    lbu t2,SA1_EE_REGS+0x01(R_t0)
    and t1,t1,t2
    andi t1,t1,0xa0
    bne t1,zr,_SNCPUExecute_DoneNoRewind
    nop

_SNCPU_SA1BurstAdvance:
    /* Yield before granting clocks to any state the full scheduler owns. */
    lbu t1,SA1_EE_RUNNING(R_t0)
    lbu t2,SA1_EE_DMA_RUNNING(R_t0)
    beq t1,zr,_SNCPUExecute_DoneNoRewind
    lbu t1,SA1_EE_NMI_PENDING(R_t0)
    or t2,t2,t1
    lbu t1,SA1_EE_TIMER_MATCH(R_t0)
    or t2,t2,t1
    lbu t1,SA1_EE_REGS+0x10(R_t0)
    andi t1,t1,0x83
    or t2,t2,t1
    lbu t1,SNCPU_rE
    or t2,t2,t1
    bne t2,zr,_SNCPUExecute_DoneNoRewind
    andi t1,R_P,SNCPU_FLAG_M
    beq t1,zr,_SNCPU_SA1BurstCanCredit
    nop

    /* M=1 polling opcodes must go through C's idle-loop recognizer. */
    lw t1,SP_PCBank
    bltz R_PCCount,_SNCPUExecute_DoneNoRewind
    nop
    beq t1,zr,_SNCPUExecute_DoneNoRewind
    nop
    lbu t1,0(R_PC)
    addiu t2,zr,0xa5
    beq t1,t2,_SNCPUExecute_DoneNoRewind
    addiu t2,zr,0xf0
    beq t1,t2,_SNCPUExecute_DoneNoRewind
    addiu t2,zr,0xd0
    beq t1,t2,_SNCPUExecute_DoneNoRewind
    nop

_SNCPU_SA1BurstCanCredit:
    lw t1,SA1_BURST_HIGH_DELTA(t0)
    beq t1,zr,_SNCPU_SA1BWMoveCredit
    addiu R_t1,zr,1

    /* A high byte with no runnable clocks has no architectural observer:
       it returns the retained low byte. Credit it with the next low slice. */
    andi t1,R_Addr,1
    beq t1,zr,_SNCPU_SA1BurstCredit
    addiu R_t1,zr,1
    lw t1,SA1_BURST_LIMIT(t0)
    addiu t1,t1,-1
    beq R_Addr,t1,_SNCPU_SA1BurstCredit
    sll t2,R_Data,1
    addu t2,t2,R_Data
    addu t2,t2,R_Cycles
    bgtz t2,_SNCPU_SA1BurstCredit
    lw t1,SA1_BURST_LOW_DELTA(t0)
    addu R_Data,R_Data,t1
    b _SNCPU_SA1BurstCredit
    addiu R_t1,zr,2

_SNCPU_SA1BWMoveCredit:
    /* Some paths loop back here without a fresh instruction after a
       debt-only slice. The active scheduler still owns every transition. */
    lbu t1,SNCPU_uSignal
    bne t1,zr,_SNCPUExecute_DoneNoRewind
    lw t1,SA1_EE_HCOUNTER(R_t0)
    addu t1,t1,R_Data
    sltiu t2,t1,1364
    beq t2,zr,_SNCPUExecute_DoneNoRewind
    nop

    sll t1,R_Data,1
    addu t1,t1,R_Data
    addu R_t1,t1,R_Cycles
    SNCPU_SAVEREGSTATE()
    lw a0,SP_SA1Burst
    jal SNCPUSA1RecordBWMove
    slt a1,zr,R_t1
    SNCPU_LOADREGSTATE()
    lui t0,%hi(g_SNCPU_SA1BusDirtyEnd)
    addiu t0,t0,%lo(g_SNCPU_SA1BusDirtyEnd)
    lw t1,4(t0)
    sw t1,SP_SA1RomEnd
    lw t0,SP_SA1Burst
    lw R_Addr,SA1_BURST_GRANTED(t0)
    lw R_Data,SA1_BURST_LOW_DELTA(t0)
    lw R_t0,SNCPU_pUserData
    addiu R_t1,zr,1

_SNCPU_SA1BurstCredit:
    lw t1,SA1_EE_HCOUNTER(R_t0)
    addu t1,t1,R_Data
    sltiu t2,t1,1364
    beq t2,zr,_SNCPUExecute_DoneNoRewind
    nop

    sw t1,SA1_EE_HCOUNTER(R_t0)
    addu R_Addr,R_Addr,R_t1
    sw R_Addr,SA1_BURST_GRANTED(t0)
    lw t1,SA1_EE_SLICES(R_t0)
    addu t1,t1,R_t1
    sw t1,SA1_EE_SLICES(R_t0)

    /* Even host deltas leave both independent half-tick remainders intact. */
    ld t1,SA1_EE_MASTER(R_t0)
    daddu t1,t1,R_Data
    sd t1,SA1_EE_MASTER(R_t0)
    srl t2,R_Data,1
    addiu R_t1,R_t1,-1
    beq R_t1,zr,1f
    move t1,t2
    lw t1,SA1_BURST_LOW_DELTA(t0)
    srl t1,t1,1
1:
    sw t1,SA1_EE_LAST_TICKS(R_t0)
    ld t1,SA1_EE_SCHEDULED(R_t0)
    ld R_t1,SA1_EE_EXECUTED(R_t0)
    daddu t1,t1,t2
    daddu R_t1,R_t1,t2
    sd t1,SA1_EE_SCHEDULED(R_t0)
    sd R_t1,SA1_EE_EXECUTED(R_t0)

    /* Three interpreter units per host clock. Keep the resident line
       origin and the C-visible counters consistent at every horizon. */
    sll t2,R_Data,1
    addu t2,t2,R_Data
    addu R_Cycles,R_Cycles,t2
    addu gp,gp,t2
    lw t1,SNCPU_Counter0
    lw R_t1,SNCPU_Counter1
    addu t1,t1,t2
    addu R_t1,R_t1,t2
    sw t1,SNCPU_Counter0
    sw R_t1,SNCPU_Counter1
    lw t1,SNCPU_Counter2
    lw R_t1,SNCPU_Counter3
    addu t1,t1,t2
    addu R_t1,R_t1,t2
    sw t1,SNCPU_Counter2
    blez R_Cycles,_SNCPU_SA1BurstCheck
    sw R_t1,SNCPU_Counter3

    /* Arithmetic completes at the same active entry clock as in C. */
    move t0,R_t0
    lui R_t2,%hi(_SNCPUExecute_Loop)
    b _SNCPU_SA1MathAdvance
    addiu R_t2,R_t2,%lo(_SNCPUExecute_Loop)
