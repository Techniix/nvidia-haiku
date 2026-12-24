/*
 * Read-only report of the NVIDIA GPUs, for the hardware run
 * (renga-test.sh): what the Graphics preferences' GPU page shows, from the
 * same code (GraphicsPrefs/GpuInfo.cpp). It allocates RM objects of its own
 * on /dev/nvidiactl and frees them; it never touches the display.
 *
 *   gpu-report
 *
 * Exit: 0 at least one GPU was read, 1 the driver could not be read,
 * 2 a GPU reported an error.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <cinttypes>
#include <cstdio>
#include <string>

#include "GpuInfo.h"


static std::string
Known(int32_t value, const char *unit)
{
	if (value < 0)
		return "unknown";
	return std::to_string(value) + unit;
}


static std::string
Link(int32_t generation, int32_t width)
{
	if (generation <= 0 || width <= 0)
		return "unknown";
	return std::to_string(generation) + ".0 x" + std::to_string(width);
}


int
main()
{
	GpuSummary summary = QueryGpus();
	printf("driver loaded: %s, version: %s\n",
		summary.driverLoaded ? "yes" : "no",
		summary.driverVersion.empty() ? "unknown" : summary.driverVersion.c_str());
	if (!summary.error.empty()) {
		printf("gpu-report: %s %s\n", summary.error.c_str(),
			summary.errorDetail.c_str());
		return 1;
	}

	int status = 0;
	for (const GpuInfo &gpu : summary.gpus) {
		printf("\n%s\n", gpu.name.empty() ? "NVIDIA GPU" : gpu.name.c_str());
		printf("  PCI location:        %04" PRIx32 ":%02x:%02x.%x (device %04x),"
			" RM device instance %" PRIu32 "\n", gpu.pciDomain, gpu.pciBus,
			gpu.pciSlot, gpu.pciFunction, gpu.pciDeviceId, gpu.deviceInstance);
		if (gpu.vramTotal != 0) {
			printf("  video memory:        %" PRIu64 " MiB in use of %" PRIu64
				" MiB\n", (gpu.vramTotal - gpu.vramFree) >> 20,
				gpu.vramTotal >> 20);
		} else
			printf("  video memory:        unknown\n");
		printf("  load:                graphics %s, memory %s, video decoder %s\n",
			Known(gpu.graphicsLoad, " %").c_str(),
			Known(gpu.memoryLoad, " %").c_str(),
			Known(gpu.videoDecodeLoad, " %").c_str());
		if (!gpu.loadDetail.empty())
			printf("  load unknown:        %s\n", gpu.loadDetail.c_str());
		printf("  performance state:   %s\n",
			gpu.pstate >= 0 ? ("P" + std::to_string(gpu.pstate)).c_str()
				: "unknown");
		printf("  PCI Express link:    %s now, at most %s\n",
			Link(gpu.pcie.generation, gpu.pcie.width).c_str(),
			Link(gpu.pcie.maxGeneration, gpu.pcie.maxWidth).c_str());
		if (!gpu.error.empty()) {
			printf("  error:               %s %s\n", gpu.error.c_str(),
				gpu.errorDetail.c_str());
			status = 2;
		}
	}
	return status;
}
