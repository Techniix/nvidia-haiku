#pragma once

/*
 * What the Graphics preferences show about each NVIDIA GPU, from RM
 * controls on /dev/nvidiactl (the same ones NVK uses). Every value that RM
 * does not answer is left unknown, so the page shows what it can.
 */

#include <cstdint>
#include <string>
#include <vector>

#include "PcieLink.h"


struct GpuInfo {
	std::string name;				// "NVIDIA GeForce RTX 5070"
	uint32_t pciDomain = 0;
	uint8_t pciBus = 0, pciSlot = 0, pciFunction = 0;
	uint16_t pciDeviceId = 0;
	uint32_t deviceInstance = 0;	// RM's, which NVKMS calls the device id
	uint64_t vramTotal = 0;			// bytes, 0 if unknown
	uint64_t vramFree = 0;			// bytes, valid if vramTotal != 0
	int32_t pstate = -1;			// P0 = 0 (fastest); -1 if unknown
	// Busy time over about the last second, in percent; -1 if unknown.
	int32_t graphicsLoad = -1;
	int32_t memoryLoad = -1;		// frame buffer bandwidth
	int32_t videoDecodeLoad = -1;
	// Why the loads are unknown, when they are: RM's answer to the
	// utilization control, or that its sample ring was empty.
	std::string loadDetail;
	PcieLink pcie;					// each part -1 if unknown
	std::string error;				// why this GPU could not be read
	std::string errorDetail;		// untranslated detail for error, or ""
};


struct GpuSummary {
	bool driverLoaded = false;		// /dev/nvidiactl exists
	std::string driverVersion;		// RM's build version, "" if unknown
	std::vector<GpuInfo> gpus;
	std::string error;				// why nothing could be read
	std::string errorDetail;		// untranslated detail for error, or ""
};


// Reads everything now (a few RM controls per GPU); call it from a thread
// other than the window's if it is called often.
GpuSummary QueryGpus();
