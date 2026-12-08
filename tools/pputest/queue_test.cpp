/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Exercises queue test behavior in the pputest regression suite.
 */

#include <cstdio>
#include <initializer_list>

#include "types.h"
#include "snqueue.h"

static int g_Failures;

static void Check(const char *pName, int nGot, int nExpected)
{
	if (nGot != nExpected)
	{
		std::printf("FAIL %s: %d != %d\n", pName, nGot, nExpected);
		g_Failures++;
	}
}

template <int N>
static void CheckPair()
{
    SNQueueT<N> q;
    for(int i=0;i<N-1;++i) Check("pair prefill",q.Enqueue(i,0x2100,i),TRUE);
    Check("pair rejects one free slot",q.EnqueuePair(99,0x2122,0x55,0xaa),FALSE);
    for(int i=0;i<N-1;++i) {
        SNQueueElementT *e=q.Dequeue();
        Check("pair rejection preserves FIFO",e?e->uData:-1,i);
    }
    Check("pair rejection doesn't enqueue a byte",q.IsEmpty(),TRUE);
    // Tail is at N-1: this pair has to wrap across the ring endpoint.
    Check("pair admitted across ring wrap",q.EnqueuePair(7,0x210d,0x34,0x12),TRUE);
    for(int value : {0x34,0x12}) {
        SNQueueElementT *e=q.Dequeue();
        Check("pair byte order",e?e->uData:-1,value);
        Check("pair port",e?e->uAddr:-1,0x210d);
        Check("pair line",e?e->uCycle:-1,7);
    }
    Check("pair fully drained",q.IsEmpty(),TRUE);
}

template <int N>
static void CheckGroup()
{
    SNQueueT<N> q;
    const Uint8 offsets[]={0,0,1,1}, data[]={1,2,3,4};
    for(int i=0;i<N-3;++i) q.Enqueue(i,0x2100,i);
    Check("group rejects partial capacity",q.EnqueueHDMAGroup(7,0x210d,offsets,data,4),FALSE);
    for(int i=0;i<N-3;++i) Check("group preserves FIFO",q.Dequeue()->uData,i);
    Check("group empty after rejection",q.IsEmpty(),TRUE);
    Check("group wraps",q.EnqueueHDMAGroup(7,0x210d,offsets,data,4),TRUE);
    for(int i=0;i<4;++i) {
        SNQueueElementT *e=q.Dequeue();
        Check("group port",e->uAddr,0x210d+offsets[i]);
        Check("group byte",e->uData,data[i]);
        Check("group line",e->uCycle,7);
    }
    Check("group empty",q.IsEmpty(),TRUE);
    // Exercise both group sizes at every ring alignment, including wraps.
    for (int tail=0;tail<N;++tail)
        for (unsigned count : {2u,4u})
        {
            q.Reset();
            for(int i=0;i<tail;++i) q.Enqueue(i,0x2100,i);
            for(int i=0;i<tail;++i) q.Dequeue();
            Check("group admitted",q.EnqueueHDMAGroup(10,0x210d,offsets,data,count),TRUE);
            Check("group keeps equal-line writes",q.Dequeue(10)==NULL,TRUE);
            for(unsigned i=0;i<count;++i)
            {
                SNQueueElementT *e=q.Dequeue(11);
                Check("group byte order",e?e->uData:-1,data[i]);
                Check("group port order",e?e->uAddr:-1,0x210d+offsets[i]);
                Check("group cycle",e?e->uCycle:-1,10);
            }
            Check("group fully drained",q.IsEmpty(),TRUE);
        }
}

int main()
{
    CheckPair<8>();
    CheckPair<7>();
    CheckGroup<8>();
    CheckGroup<7>();
	SNQueueT<8> queue;
	SNQueueElementT *pElement;
	int i;

	for (i = 0; i < 8; ++i)
		Check("initial fill", queue.Enqueue((Uint32)i, 0x2100, (Uint8)i), TRUE);
	Check("genuine full queue", queue.Enqueue(900, 0x2100, 0), FALSE);

	for (i = 0; i < 5; ++i)
	{
		pElement = queue.Dequeue();
		Check("dequeue before wrap", pElement ? (int)pElement->uCycle : -1, i);
	}

	for (i = 8; i < 13; ++i)
		Check("enqueue wraps into consumed prefix",
		      queue.Enqueue((Uint32)i, 0x2122, (Uint8)i), TRUE);
	Check("wrapped queue is full", queue.Enqueue(999, 0x2122, 0x5A), FALSE);
	for (i = 5; i < 13; ++i)
	{
		pElement = queue.Dequeue();
		Check("FIFO survives wrap", pElement ? (int)pElement->uCycle : -1, i);
	}
	Check("queue empty after drain", queue.IsEmpty(), TRUE);

	queue.Enqueue(10, 0x2100, 0);
	Check("timed dequeue excludes equal cycle", queue.Dequeue(10) == NULL, TRUE);
	pElement = queue.Dequeue(11);
	Check("timed dequeue accepts later cycle", pElement ? (int)pElement->uCycle : -1, 10);

	std::printf(g_Failures ? "FAIL (%d)\n" : "PASS\n", g_Failures);
	return g_Failures ? 1 : 0;
}
