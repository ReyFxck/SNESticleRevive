/* The read/write trap entries already charged the bus cycle. This file is
   included only by the dedicated SA-1 interpreter variants. */
#define SA1_MATH_SAVE(resume)                  \
    sd R_t0,SP_SA1Math0 ;                     \
    sd R_t1,SP_SA1Math1 ;                     \
    sd R_t2,SP_SA1Math2 ;                     \
    lui R_t2,%hi(resume) ;                    \
    b _SNCPU_SA1MathAdvance ;                 \
    addiu R_t2,R_t2,%lo(resume)

#define SA1_MATH_CLOCK(reg,temp)               \
    lw reg,SNCPU_Counter1 ;                   \
    lw temp,SNCPU_nAbortCycles ;              \
    subu reg,reg,R_Cycles ;                   \
    subu reg,reg,temp

_SNCPU_SA1MathRead:
    SA1_MATH_SAVE(_SNCPU_SA1MathReadResult)
_SNCPU_SA1MathWrite:
    SA1_MATH_SAVE(_SNCPU_SA1MathWriteResult)

/* t0 = SA1State, R_t2 = local continuation. Apply a completed
   operation before observing or replacing any arithmetic register. */
_SNCPU_SA1MathAdvance:
    lbu t1,SA1_EE_MATH_PENDING(t0)
    beq t1,zr,_SNCPU_SA1MathAdvanceDone
    lbu R_t1,SA1_EE_REGS+0x50(t0)
    SA1_MATH_CLOCK(t2,t1)
    lw t1,SA1_EE_MATH_START(t0)
    subu t2,t2,t1
    andi R_t1,R_t1,3
    andi t1,R_t1,2
    beq t1,zr,1f
    sltiu R_t0,t2,(5*SNCPU_CYCLE_FAST)
    sltiu R_t0,t2,(6*SNCPU_CYCLE_FAST)
1:
    bne R_t0,zr,_SNCPU_SA1MathAdvanceDone
    nop
    sb zr,SA1_EE_MATH_PENDING(t0)
    andi t1,R_t1,2
    bne t1,zr,_SNCPU_SA1MathAccumulate
    andi t1,R_t1,1
    bne t1,zr,_SNCPU_SA1MathDivide
    lh t1,SA1_EE_MATH_OP1(t0)

    lh t2,SA1_EE_MATH_OP2(t0)
    mult t1,t2
    mflo t1
    sw t1,SA1_EE_MATH_RESULT(t0)
    sw zr,SA1_EE_MATH_RESULT+4(t0)
    b _SNCPU_SA1MathClearOp2
    sb zr,SA1_EE_MATH_OVERFLOW(t0)

_SNCPU_SA1MathAccumulate:
    lh t1,SA1_EE_MATH_OP1(t0)
    lh t2,SA1_EE_MATH_OP2(t0)
    ld R_t0,SA1_EE_MATH_RESULT(t0)
    mult t1,t2
    dsll R_t0,R_t0,24
    dsra R_t0,R_t0,24
    mflo t1
    sll t1,t1,0
    daddu R_t0,R_t0,t1
    dsll t1,R_t0,24
    dsra t2,t1,24
    dsrl t1,t1,24
    xor t2,t2,R_t0
    sltu t2,zr,t2
    sd t1,SA1_EE_MATH_RESULT(t0)
    b _SNCPU_SA1MathClearOp2
    sb t2,SA1_EE_MATH_OVERFLOW(t0)

/* Signed dividend, unsigned 16-bit divisor. Correct the R5900 remainder
   to the SA-1's nonnegative remainder before packing the two words. */
_SNCPU_SA1MathDivide:
    lhu R_t0,SA1_EE_MATH_OP2(t0)
    beq R_t0,zr,_SNCPU_SA1MathDivideZero
    nop
    div zr,t1,R_t0
    mflo t2
    mfhi t1
    bgez t1,_SNCPU_SA1MathPackDivide
    nop
    addu t1,t1,R_t0
    b _SNCPU_SA1MathPackDivide
    addiu t2,t2,-1

_SNCPU_SA1MathDivideZero:
    bgtz t1,_SNCPU_SA1MathPackDivide
    addiu t2,zr,-1
    beq t1,zr,_SNCPU_SA1MathPackDivide
    move t2,zr
    subu t1,zr,t1
    addiu t2,zr,1

_SNCPU_SA1MathPackDivide:
    sll t1,t1,16
    andi t2,t2,0xffff
    or t1,t1,t2
    sw t1,SA1_EE_MATH_RESULT(t0)
    sw zr,SA1_EE_MATH_RESULT+4(t0)
    sb zr,SA1_EE_MATH_OVERFLOW(t0)
    sh zr,SA1_EE_MATH_OP1(t0)
    sb zr,SA1_EE_REGS+0x51(t0)
    sb zr,SA1_EE_REGS+0x52(t0)

_SNCPU_SA1MathClearOp2:
    sh zr,SA1_EE_MATH_OP2(t0)
    sb zr,SA1_EE_REGS+0x53(t0)
    sb zr,SA1_EE_REGS+0x54(t0)

_SNCPU_SA1MathAdvanceDone:
    jr R_t2
    nop

_SNCPU_SA1MathReadResult:
    andi t1,R_Addr,0xffff
    addiu t1,t1,-0x2306
    sltiu t2,t1,5
    beq t2,zr,_SNCPU_SA1MathReadOverflow
    addu t1,t1,t0
    b _SNCPU_SA1MathReturn
    lbu R_Data,SA1_EE_MATH_RESULT(t1)

_SNCPU_SA1MathReadOverflow:
    lbu R_Data,SA1_EE_MATH_OVERFLOW(t0)
    sltu R_Data,zr,R_Data
    b _SNCPU_SA1MathReturn
    sll R_Data,R_Data,7

_SNCPU_SA1MathWriteResult:
    andi t1,R_Addr,0xffff
    addiu t1,t1,-0x2250
    addu t2,t0,t1
    sb R_Data,SA1_EE_REGS+0x50(t2)
    beq t1,zr,_SNCPU_SA1MathWriteMode
    nop
    sb R_Data,SA1_EE_MATH_OP1-1(t2)
    addiu t1,t1,-4
    bne t1,zr,_SNCPU_SA1MathReturn
    nop
    SA1_MATH_CLOCK(t2,t1)
    sw t2,SA1_EE_MATH_START(t0)
    addiu t1,zr,1
    b _SNCPU_SA1MathReturn
    sb t1,SA1_EE_MATH_PENDING(t0)

_SNCPU_SA1MathWriteMode:
    andi t1,R_Data,2
    beq t1,zr,_SNCPU_SA1MathReturn
    nop
    sd zr,SA1_EE_MATH_RESULT(t0)
    sb zr,SA1_EE_MATH_OVERFLOW(t0)

_SNCPU_SA1MathReturn:
    ld R_t0,SP_SA1Math0
    ld R_t1,SP_SA1Math1
    ld R_t2,SP_SA1Math2
    jr ra
    sb R_Data,SNCPU_uOpenBus

#undef SA1_MATH_CLOCK
#undef SA1_MATH_SAVE
