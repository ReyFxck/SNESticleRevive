/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the snspcbrr interface for SNES audio processing.
 */

#ifndef _SNSPCBRR_H
#define _SNSPCBRR_H

typedef struct SNSpcBRRBlock_t
{
	Uint8	header;
	Int8	data[8];
} SNSpcBRRBlockT;

/* Cache only pure decoded data: no address-based coherency assumptions.
   The nine current bytes and both relevant predictor histories must match. */
#define SNSPC_BRR_CACHE_ENTRIES 64
typedef struct SNSpcBRRCacheEntryT
{
	Int32 Prev0, Prev1;
	Uint8 Bytes[9];
	Uint8 Valid;
	Int16 Samples[16];
} SNSpcBRRCacheEntryT;
typedef struct SNSpcBRRCacheT
{
	SNSpcBRRCacheEntryT Entry[SNSPC_BRR_CACHE_ENTRIES];
} SNSpcBRRCacheT;

Uint8 SNSpcBRRDecodeCached(SNSpcBRRCacheT *cache, Uint16 address,
	const Uint8 *pBRRBlock, Int16 *pOut, Int32 iPrev0, Int32 iPrev1);
Uint8 SNSpcBRRDecode(const Uint8 *pBRRBlock, Int16 *pOut, Int32 iPrev0, Int32 iPrev1);
void SNSpcBRRClear(Int16 *pOut, Int16 iPrev);

#endif
