/*
 * Host test of FenceQueue.h, the pending-fence bookkeeping of the
 * nvidia-modeset fence contexts (nvidia_gsp/nvidia-modeset/Fences.cpp).
 * Build and run: tests/fence-queue/run.sh
 */

#include <stdio.h>
#include <stdlib.h>
#include <vector>

#include "FenceQueue.h"


static int sFailures;

#define CHECK(x) do { if (!(x)) { \
	fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #x); \
	sFailures++; } } while (0)


static std::vector<int>
ids(FenceQueueEntry* list)
{
	std::vector<int> out;
	for (; list != nullptr; list = list->next)
		out.push_back((int)(intptr_t)list->fence);
	return out;
}


static FenceQueueEntry*
entry(int id, uint64_t value, int64_t deadline)
{
	auto e = new FenceQueueEntry {nullptr, value, deadline, (void*)(intptr_t)id};
	return e;
}


static void
free_list(FenceQueueEntry* list)
{
	while (list != nullptr) {
		FenceQueueEntry* next = list->next;
		delete list;
		list = next;
	}
}


static void
test_order()
{
	FenceQueue q;
	CHECK(q.IsEmpty());
	CHECK(q.NextWaitValue() == 0);
	CHECK(q.NextDeadline() == FenceQueue::kNoDeadline);

	q.Insert(entry(1, 30, 1000));
	q.Insert(entry(2, 10, 1000));
	q.Insert(entry(3, 20, 1000));
	q.Insert(entry(4, 10, 1000));	// equal value: after 2
	CHECK(q.NextWaitValue() == 10);
	FenceQueueEntry* all = q.TakeAll();
	CHECK((ids(all) == std::vector<int> {2, 4, 3, 1}));
	CHECK(q.IsEmpty());
	free_list(all);
}


static void
test_collect()
{
	FenceQueue q;
	q.Insert(entry(1, 10, 500));
	q.Insert(entry(2, 20, 100));	// times out first, behind a pending one
	q.Insert(entry(3, 30, 900));
	q.Insert(entry(4, 5, 900));
	CHECK(q.NextDeadline() == 100);

	FenceQueueEntry* done = nullptr;
	FenceQueueEntry* timedOut = nullptr;
	q.Collect(5, 50, &done, &timedOut);
	CHECK((ids(done) == std::vector<int> {4}));
	CHECK(timedOut == nullptr);
	CHECK(q.NextWaitValue() == 10);

	// Value 10 reached at 150: 1 done; 2 timed out though 1 was in front
	// of it until now (nvidia-drm would only time out a prefix).
	q.Collect(10, 150, &done, &timedOut);
	CHECK((ids(done) == std::vector<int> {4, 1}));
	CHECK((ids(timedOut) == std::vector<int> {2}));
	CHECK(q.NextWaitValue() == 30);
	CHECK(q.NextDeadline() == 900);

	// A deadline exactly now times out; a reached value wins over it.
	q.Insert(entry(5, 40, 900));
	q.Collect(30, 900, &done, &timedOut);
	CHECK((ids(done) == std::vector<int> {4, 1, 3}));
	CHECK((ids(timedOut) == std::vector<int> {2, 5}));
	CHECK(q.IsEmpty());
	CHECK(q.NextWaitValue() == 0);
	free_list(done);
	free_list(timedOut);
}


static void
test_zero_value()
{
	// Wait value 0 is reached by any slot value: done at once.
	FenceQueue q;
	q.Insert(entry(1, 0, 1000));
	FenceQueueEntry* done = nullptr;
	FenceQueueEntry* timedOut = nullptr;
	q.Collect(0, 0, &done, &timedOut);
	CHECK((ids(done) == std::vector<int> {1}));
	free_list(done);
}


static void
test_value64()
{
	uint64_t slot = 0x123456789abcdef0ull;
	CHECK(semaphore_surface_value(&slot, nullptr) == 0x123456789abcdef0ull);
}


static void
test_value32()
{
	// 32-bit semaphores: the high half comes from max submitted.
	uint32_t slot;
	uint64_t max;

	// Same epoch.
	slot = 0x10;
	max = 0x0000000500000020ull;
	CHECK(semaphore_surface_value(&slot, &max) == 0x0000000500000010ull);

	// Equal low halves.
	slot = 0x20;
	CHECK(semaphore_surface_value(&slot, &max) == 0x0000000500000020ull);

	// Max submitted wrapped past 2^32, the GPU not yet: the previous epoch.
	slot = 0xfffffff0u;
	max = 0x0000000600000005ull;
	CHECK(semaphore_surface_value(&slot, &max) == 0x00000005fffffff0ull);

	// Both wrapped.
	slot = 0x3;
	CHECK(semaphore_surface_value(&slot, &max) == 0x0000000600000003ull);
}


int
main()
{
	test_order();
	test_collect();
	test_zero_value();
	test_value64();
	test_value32();
	if (sFailures != 0) {
		fprintf(stderr, "fence-queue: %d checks failed\n", sFailures);
		return 1;
	}
	printf("fence-queue: all checks passed\n");
	return 0;
}
