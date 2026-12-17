// Host test of AverageNewest() (GraphicsPrefs/GpuLoad.h): which entries of
// RM's GPU monitoring ring it averages.

#include "GpuLoad.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

static int sChecks;
#define CHECK(x) do { sChecks++; if (!(x)) { \
	fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #x); \
	exit(1); } } while (0)

int
main()
{
	std::vector<uint32_t> ring(8, 0);
	auto at = [&](uint32_t i) { return (uint64_t)ring[i]; };

	// Empty, or nothing asked for.
	CHECK(AverageNewest(8, 0, 0, 3, at) == -1);
	CHECK(AverageNewest(8, 5, 5, 0, at) == -1);
	CHECK(AverageNewest(0, 5, 5, 3, at) == -1);

	// Not full: entries 0..tracker-1 valid, the newest at tracker-1.
	ring = {10, 20, 30, 0, 0, 0, 0, 0};
	CHECK(AverageNewest(8, 3, 3, 1, at) == 30);
	CHECK(AverageNewest(8, 3, 3, 2, at) == 25);
	CHECK(AverageNewest(8, 3, 3, 7, at) == 20);	// only 3 valid

	// Full and wrapped: tracker points at the oldest.
	ring = {90, 100, 30, 40, 50, 60, 70, 80};	// newest 100 at 1
	CHECK(AverageNewest(8, 8, 2, 1, at) == 100);
	CHECK(AverageNewest(8, 8, 2, 2, at) == 95);
	CHECK(AverageNewest(8, 8, 2, 3, at) == 90);	// 100, 90, 80
	CHECK(AverageNewest(8, 8, 2, 8, at) == 65);	// all
	CHECK(AverageNewest(8, 8, 0, 2, at) == 75);	// tracker 0: newest at 7

	// A count above the size is treated as full; a tracker past the end
	// wraps.
	CHECK(AverageNewest(8, 100, 10, 1, at) == 100);

	// 0.01 % units, as RM reports them: 100 % stays 10000.
	ring.assign(8, 10000);
	CHECK(AverageNewest(8, 8, 3, 7, at) == 10000);

	printf("gpu-load test: %d checks passed\n", sChecks);
	return 0;
}
