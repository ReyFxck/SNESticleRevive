/*
 * EE/R5900 stereo voice accumulator, N32 ABI.
 *
 * void SNSpcMixVoicePS2(int32_t *left, int32_t *right,
 *                        const int16_t *pcm, const uint8_t *envelope,
 *                        int32_t samples, int32_t volumeLeft,
 *                        int32_t volumeRight);
 *
 * The PS2 EE N32 ABI passes these seven integer/pointer arguments in
 * GPR $4-$10. Only caller-saved registers are used.
 *
 * This deliberately preserves the historical Revive mixer math:
 *   mix = (pcm * envelope) >> 7;
 *   left  += mix * volumeLeft;
 *   right += mix * volumeRight;
 *
 * PMON/OUTX use a separately clamped/even S-DSP voice latch; do not feed
 * that latch into this mixer or the low output bits change.
 */
	.text
	.p2align 4
	.set noreorder
	.set noat
	.globl SNSpcMixVoicePS2
	.ent SNSpcMixVoicePS2
SNSpcMixVoicePS2:
	/* $4=L, $5=R, $6=PCM, $7=ENV, $8=count, $9=VL, $10=VR */
	blez	$8, 2f
	nop
1:
	lh	$11, 0($6)
	lbu	$12, 0($7)
	lw	$14, 0($4)
	lw	$15, 0($5)

	mult	$11, $12
	addiu	$6, $6, 2
	addiu	$7, $7, 1
	mflo	$13
	sra	$13, $13, 7

	mult	$13, $9
	addiu	$8, $8, -1
	mflo	$24
	addu	$24, $24, $14
	sw	$24, 0($4)

	mult	$13, $10
	addiu	$4, $4, 4
	mflo	$24
	addu	$24, $24, $15
	sw	$24, 0($5)

	bgtz	$8, 1b
	addiu	$5, $5, 4
2:
	jr	$31
	nop
	.end SNSpcMixVoicePS2

/*
 * Four-sample R5900 MMI voice mixer. The wrapper proves the alignment
 * and passes a count divisible by four. The optional eighth argument
 * points to two 32-bit echo-plane pointers, or is NULL (main only).
 * No callee-saved GPR or stack use. HI/LO are caller-saved.
 *
 * Keep the intermediate sample in 32-bit lanes: an unsigned 8-bit
 * envelope can produce [-65280,65278], so a halfword multiply after
 * the >>7 would silently corrupt loud samples. PMULTW handles this.
 */
	.p2align 4
	.globl SNSpcMixVoiceMMIPS2
	.ent SNSpcMixVoiceMMIPS2
SNSpcMixVoiceMMIPS2:
	/* $4=L, $5=R, $6=PCM, $7=ENV, $8=count, $9=VL, $10=VR, $11=echo pair */
	blez	$8, 5f
	andi	$12, $8, 3
	bne	$12, $0, 5f
	nop
	pcpyld	$9, $9, $9
	beq	$11, $0, 3f
	pcpyld	$10, $10, $10
	lw	$2, 0($11)
	lw	$3, 4($11)
	pnor	$24, $0, $0
	psrlw	$24, $24, 17	/* 32767 in each word */
	pnor	$25, $0, $0
	psllw	$25, $25, 15	/* -32768 in each word */
3:
	ld	$12, 0($6)	/* exactly four signed PCM halfwords */
	lw	$13, 0($7)	/* exactly four unsigned ENV bytes */
	pextlb	$13, $0, $13
	pmulth	$0, $12, $13
	addiu	$6, $6, 8
	addiu	$7, $7, 4
	pmflo	$12
	pmfhi	$13
	pcpyld	$12, $13, $12	/* products 0,1,2,3 */
	psraw	$12, $12, 7
	pextlw	$13, $0, $12	/* mix0,0,mix1,0 */
	pextuw	$12, $0, $12	/* mix2,0,mix3,0 */
	pmultw	$14, $13, $9
	pmultw	$15, $12, $9
	ppacw	$14, $15, $14	/* four signed left products */
	pmultw	$15, $13, $10
	pmultw	$13, $12, $10
	ppacw	$15, $13, $15	/* four signed right products */
	lq	$12, 0($4)
	lq	$13, 0($5)
	paddw	$12, $12, $14	/* wrap 32-bit accumulation */
	paddw	$13, $13, $15
	sq	$12, 0($4)
	sq	$13, 0($5)
	beq	$11, $0, 4f
	addiu	$4, $4, 16

	/* Echo accumulates product >>7, then clamps to signed 16-bit.
	   Widen the existing echo values before adding; saturation must
	   not happen before the addition. */
	ld	$12, 0($2)
	ld	$13, 0($3)
	psraw	$14, $14, 7
	psraw	$15, $15, 7
	/* Echo pair was loaded on entry; reuse its register for sign extension. */
	psrah	$11, $12, 15
	pextlh	$12, $11, $12
	psrah	$11, $13, 15
	pextlh	$13, $11, $13
	paddw	$14, $14, $12
	paddw	$15, $15, $13
	pminw	$14, $14, $24
	pminw	$15, $15, $24
	pmaxw	$14, $14, $25
	pmaxw	$15, $15, $25
	ppach	$14, $0, $14
	ppach	$15, $0, $15
	sd	$14, 0($2)
	sd	$15, 0($3)
	addiu	$2, $2, 8
	addiu	$3, $3, 8
	/* Echo pointer pair was consumed on entry; restore nonzero flag. */
	addiu	$11, $0, 1
4:
	addiu	$8, $8, -4
	bgtz	$8, 3b
	addiu	$5, $5, 16
5:
	jr	$31
	nop
	.end SNSpcMixVoiceMMIPS2

/*
 * Stereo FIR dot product on three aligned arrays of eight signed halfwords.
 * Coefficients are signed DSP bytes expanded to halfwords and rotated by
 * the caller to match the ring index. The sum of eight products fits in
 * signed 32 bits. No intermediate narrowing or saturation.
 */
	.p2align 4
	.globl SNSpcFIRDotMMIPS2
	.ent SNSpcFIRDotMMIPS2
SNSpcFIRDotMMIPS2:
	/* $4=historyL, $5=historyR, $6=coefficients, $7=two output words */
	lq	$8, 0($4)
	lq	$9, 0($5)
	lq	$10, 0($6)
	phmadh	$8, $8, $10
	phmadh	$9, $9, $10
	pcpyud	$10, $8, $8
	pcpyud	$11, $9, $9
	paddw	$8, $8, $10
	paddw	$9, $9, $11
	dsrl32	$10, $8, 0
	dsrl32	$11, $9, 0
	addu	$8, $8, $10
	addu	$9, $9, $11
	sw	$8, 0($7)
	jr	$31
	sw	$9, 4($7)
	.end SNSpcFIRDotMMIPS2
