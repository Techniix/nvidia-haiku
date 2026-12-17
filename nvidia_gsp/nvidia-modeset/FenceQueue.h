#pragma once

/*
 * The pending-fence bookkeeping of a semaphore-surface fence context
 * (Fences.cpp), kept free of kernel and NVIDIA headers so that
 * tests/fence-queue runs it on the host.
 *
 * Entries are kept sorted by wait value, as nvidia-drm's pending list
 * (kernel-open/nvidia-drm/nvidia-drm-fence.c, MIT), so the context needs
 * one semaphore callback only, for the lowest value. Unlike nvidia-drm,
 * Collect() looks at every entry's deadline, not only at the entries in
 * front of the first one still pending: a fence with a higher value but a
 * shorter timeout times out on time.
 */

#include <stdint.h>


struct FenceQueueEntry {
	FenceQueueEntry*	next;
	uint64_t			waitValue;
	int64_t				deadline;	// system_time() at which it times out
	void*				fence;		// the owner's; FenceQueue never touches it
};


class FenceQueue {
public:
	static constexpr int64_t kNoDeadline = INT64_MAX;

	bool IsEmpty() const {return fHead == nullptr;}

	// After every entry with the same or a lower wait value, so fences with
	// equal values signal in creation order.
	void Insert(FenceQueueEntry* entry)
	{
		FenceQueueEntry** link = &fHead;
		while (*link != nullptr && (*link)->waitValue <= entry->waitValue)
			link = &(*link)->next;
		entry->next = *link;
		*link = entry;
	}

	// Moves the entries the semaphore has reached (wait value <= value) to
	// *done, then those whose deadline is at or before now to *timedOut,
	// both in queue order, appended to what the lists already hold.
	void Collect(uint64_t value, int64_t now, FenceQueueEntry** done,
		FenceQueueEntry** timedOut)
	{
		FenceQueueEntry** doneTail = Tail(done);
		FenceQueueEntry** timedOutTail = Tail(timedOut);
		FenceQueueEntry** link = &fHead;
		while (*link != nullptr) {
			FenceQueueEntry* entry = *link;
			FenceQueueEntry*** tail;
			if (entry->waitValue <= value)
				tail = &doneTail;
			else if (entry->deadline <= now)
				tail = &timedOutTail;
			else {
				link = &entry->next;
				continue;
			}
			*link = entry->next;
			entry->next = nullptr;
			**tail = entry;
			*tail = &entry->next;
		}
	}

	// The lowest wait value still pending, or 0 if none.
	uint64_t NextWaitValue() const
	{
		return fHead != nullptr ? fHead->waitValue : 0;
	}

	// The earliest deadline still pending, or kNoDeadline.
	int64_t NextDeadline() const
	{
		int64_t deadline = kNoDeadline;
		for (FenceQueueEntry* entry = fHead; entry != nullptr;
				entry = entry->next) {
			if (entry->deadline < deadline)
				deadline = entry->deadline;
		}
		return deadline;
	}

	// Empties the queue and returns its entries in order.
	FenceQueueEntry* TakeAll()
	{
		FenceQueueEntry* all = fHead;
		fHead = nullptr;
		return all;
	}

private:
	static FenceQueueEntry** Tail(FenceQueueEntry** list)
	{
		while (*list != nullptr)
			list = &(*list)->next;
		return list;
	}

	FenceQueueEntry* fHead = nullptr;
};


/*
 * The 64-bit value of a semaphore-surface slot, as nvidia-drm's
 * __nv_drm_get_semsurf_ctx_seqno(): GPUs with 32-bit semaphores keep the
 * high half in a "max submitted" word next to the slot, which must be read
 * first (see NvTimeSemFermiGetPayload()).
 */
static inline uint64_t
semaphore_surface_value(volatile const void* slot,
	volatile const uint64_t* maxSubmitted)
{
	if (maxSubmitted == nullptr)
		return *(volatile const uint64_t*)slot;

	uint64_t max = *maxSubmitted;
	__atomic_thread_fence(__ATOMIC_ACQUIRE);
	uint64_t value = *(volatile const uint32_t*)slot;
	if ((max & 0xffffffffull) < value)
		max -= 0x100000000ull;
	return value | (max & 0xffffffff00000000ull);
}
