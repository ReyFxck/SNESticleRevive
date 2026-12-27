/*
 * Copyright (c) 1997-2004-2022 Icer Addis
 * Re-Worked By ReyFxck, Claude Aí, ChatGPT
 * Declares the snqueue interface for the SNES emulation core.
 */

#ifndef _SNQUEUE_H
#define _SNQUEUE_H

#define SNQUEUE_SIZE (512)
#define SNPPU_QUEUE_SIZE (4096)

struct SNQueueElementT
{
	Uint32	uCycle;
	Uint16	uAddr;
	Uint8	uData;
	Uint8	uPad;
};

template <Int32 t_nSize>
class SNQueueT
{
public:
    SNQueueT()
    {
        Reset();
    }

	inline void Reset()
	{
		m_iHead = m_iTail = m_nCount = 0;
	}

    inline const SNQueueElementT *PendingAt(Uint32 offset) const
    {
        if (offset >= (Uint32)m_nCount) return NULL;
        Int32 index = m_iHead + (Int32)offset;
        if (index >= t_nSize) index -= t_nSize;
        return &m_Elements[index];
    }

	inline Bool IsEmpty()
	{
		return m_nCount == 0;
	}

	inline Bool Enqueue(Uint32 uCycle, Uint32 uAddr, Uint8 uData)
	{
		if (m_nCount < t_nSize)
		{
			SNQueueElementT *pElement = &m_Elements[m_iTail];
			m_iTail = Next(m_iTail);
			m_nCount++;

			// enqueue write
			pElement->uCycle = uCycle;
			pElement->uAddr  = uAddr;
			pElement->uData = uData;
			pElement->uPad = 0;
			return TRUE;
		} else
		{
			// write cannot be enqueued, buffer full
			return FALSE;
		}
	}

    // All-or-nothing admission for a pair of writes to one raster port.
    // Never partially enqueue: the caller must fall back in bus order.
    inline Bool EnqueuePair(Uint32 cycle, Uint32 addr, Uint8 low, Uint8 high)
    {
        if (m_nCount > t_nSize - 2) return FALSE;
        SNQueueElementT *first = &m_Elements[m_iTail];
        m_iTail = Next(m_iTail);
        SNQueueElementT *second = &m_Elements[m_iTail];
        m_iTail = Next(m_iTail);
        first->uCycle = second->uCycle = cycle;
        first->uAddr = second->uAddr = (Uint16)addr;
        first->uData = low;
        second->uData = high;
        m_nCount += 2;
        return TRUE;
    }

    // Admission of an entire mapped HDMA group, with distinct register
    // offsets. No partial enqueue on overflow or invalid group length.
    inline Bool EnqueueHDMAGroup(Uint32 cycle, Uint32 base,
                                 const Uint8 *offsets, const Uint8 *data,
                                 Uint32 count)
    {
        if ((count != 2 && count != 4) || m_nCount > t_nSize - (Int32)count)
            return FALSE;
        // The group is exactly two or four bytes. Unroll the common
        // raster writes without changing ring layout, ordering or capacity.
        Int32 tail = m_iTail;
        SNQueueElementT &a = m_Elements[tail];
        tail = Next(tail);
        SNQueueElementT &b = m_Elements[tail];
        tail = Next(tail);
        a.uCycle = b.uCycle = cycle;
        a.uAddr = (Uint16)(base + offsets[0]);
        b.uAddr = (Uint16)(base + offsets[1]);
        a.uData = data[0];
        b.uData = data[1];
        if (count == 4)
        {
            SNQueueElementT &c = m_Elements[tail];
            tail = Next(tail);
            SNQueueElementT &d = m_Elements[tail];
            tail = Next(tail);
            c.uCycle = d.uCycle = cycle;
            c.uAddr = (Uint16)(base + offsets[2]);
            d.uAddr = (Uint16)(base + offsets[3]);
            c.uData = data[2];
            d.uData = data[3];
        }
        m_iTail = tail;
        m_nCount += count;
        return TRUE;
    }

	inline SNQueueElementT	*Dequeue(Uint32 uCycle)
	{
		// dequeue element only if it is earlier than cycle time given
		if (m_nCount > 0 && (uCycle > m_Elements[m_iHead].uCycle))
		{
			SNQueueElementT *pElement = &m_Elements[m_iHead];
			m_iHead = Next(m_iHead);
			m_nCount--;
			return pElement;
		}
		return NULL;
	}

	inline SNQueueElementT *DequeueAtOrBefore(Uint32 uCycle)
	{
		if (m_nCount > 0 && (Int32)(uCycle - m_Elements[m_iHead].uCycle) >= 0)
		{
			SNQueueElementT *pElement = &m_Elements[m_iHead];
			m_iHead = Next(m_iHead);
			m_nCount--;
			return pElement;
		}
		return NULL;
	}

    // Coalesce writes to the same latch on the very same master tick.
    // No reader can observe the superseded value between equal timestamps.
    inline Bool ReplaceSameCycle(Uint32 cycle, Uint32 addr, Uint8 data)
    {
        Int32 index = m_iTail;
        for (Int32 n = 0; n < m_nCount; ++n) {
            index = index ? index - 1 : t_nSize - 1;
            SNQueueElementT &e = m_Elements[index];
            if (e.uCycle != cycle) break;
            if (e.uAddr == addr) { e.uData = data; return TRUE; }
        }
        return FALSE;
    }

    inline Uint32 CopyPending(SNQueueElementT *out) const
    {
        Int32 index = m_iHead;
        for (Int32 n = 0; n < m_nCount; ++n) {
            out[n] = m_Elements[index];
            out[n].uPad = 0;
            index = Next(index);
        }
        return (Uint32)m_nCount;
    }

	inline SNQueueElementT	*Dequeue()
	{
		if (m_nCount > 0)
		{
			SNQueueElementT *pElement = &m_Elements[m_iHead];
			m_iHead = Next(m_iHead);
			m_nCount--;
			return pElement;
		}
		return NULL;
	}

private:
    static inline Int32 Next(Int32 index)
    {
        // Both production queues are powers of two. Keep the generic
        // non-power-of-two template semantics for any other instantiation.
        if ((t_nSize & (t_nSize - 1)) == 0)
            return (index + 1) & (t_nSize - 1);
        return index + 1 == t_nSize ? 0 : index + 1;
    }
    Int32			m_iHead;	// current read position within write queue
    Int32			m_iTail;	// current write position within write queue
	Int32           m_nCount;
	SNQueueElementT	m_Elements[t_nSize];

};

/* SPC queues retain the original footprint.  Raster-heavy games can issue
   more than two thousand PPU writes in one frame, so the PPU gets a separate
   ring large enough to avoid forced mid-frame flushes. */
typedef SNQueueT<SNQUEUE_SIZE> SNQueue;
typedef SNQueueT<SNPPU_QUEUE_SIZE> SNPPUQueue;

#endif
