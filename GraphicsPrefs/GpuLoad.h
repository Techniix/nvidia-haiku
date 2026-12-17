#pragma once

/*
 * Averages the newest entries of one of RM's GPU monitoring ring buffers
 * (NV2080_CTRL_CMD_PERF_GET_GPUMON_PERFMON_UTIL_SAMPLES_V2): `size`
 * entries, `count` of them valid, `tracker` the index after the newest
 * (the oldest when the buffer is full). `value(i)` reads entry i.
 * Returns -1 without a valid entry.
 */

#include <algorithm>
#include <cstdint>


template<typename Value>
int64_t
AverageNewest(uint32_t size, uint32_t count, uint32_t tracker,
	uint32_t wanted, Value value)
{
	if (size == 0)
		return -1;
	const uint32_t valid = std::min(count, size);
	const uint32_t n = std::min(wanted, valid);
	if (n == 0)
		return -1;
	uint64_t sum = 0;
	uint32_t index = tracker % size;
	for (uint32_t i = 0; i < n; i++) {
		index = (index + size - 1) % size;
		sum += value(index);
	}
	return (int64_t)(sum / n);
}
