#include "GpuInfo.h"
#include "GpuLoad.h"
#include "Translation.h"

#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <fcntl.h>
#include <unistd.h>

#include <NvRmApi.h>
#include <NvRmDevice.h>
#include <ErrorUtils.h>

extern "C" {
#include "class/cl0080.h"	// NV01_DEVICE_0
#include "class/cl2080.h"	// NV20_SUBDEVICE_0
#include "ctrl/ctrl0000/ctrl0000gpu.h"
#include "ctrl/ctrl0000/ctrl0000system.h"
#include "ctrl/ctrl2080/ctrl2080bus.h"
#include "ctrl/ctrl2080/ctrl2080fb.h"
#include "ctrl/ctrl2080/ctrl2080gpu.h"
#include "ctrl/ctrl2080/ctrl2080perf.h"
}


static const int kMaxGpus = 32;


static int32_t
PstateNumber(NvU32 pstate)
{
	// NV2080_CTRL_PERF_PSTATES_P0.. are single bits.
	for (int32_t i = 0; i < 32; i++) {
		if (pstate == (1u << i))
			return i;
	}
	return -1;
}


static void
QueryOne(NvRmApi &rm, const nv_ioctl_card_info_t &card, GpuInfo &info)
{
	info.pciDomain = card.pci_info.domain;
	info.pciBus = card.pci_info.bus;
	info.pciSlot = card.pci_info.slot;
	info.pciFunction = card.pci_info.function;
	info.pciDeviceId = card.pci_info.device_id;

	// The GPU's own node is open while RM objects for it exist, as NVK
	// keeps it (opening it attaches the GPU).
	char node[64];
	snprintf(node, sizeof(node), "/dev/graphics/nvidia%u", card.minor_number);
	int fd = open(node, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		info.error = GP_MARK("Cannot open the GPU's device file:");
		info.errorDetail = node;
		return;
	}

	try {
		NV0000_CTRL_GPU_GET_ID_INFO_V2_PARAMS id {};
		id.gpuId = card.gpu_id;
		rm.Control(rm.Client().Get(), NV0000_CTRL_CMD_GPU_GET_ID_INFO_V2,
			&id, sizeof(id));

		NV0080_ALLOC_PARAMETERS deviceParams {};
		deviceParams.deviceId = id.deviceInstance;
		info.deviceInstance = id.deviceInstance;
		deviceParams.hClientShare = rm.Client().Get();
		NvRmObject device = rm.Client().Alloc(NV01_DEVICE_0, &deviceParams,
			sizeof(deviceParams));
		NV2080_ALLOC_PARAMETERS subdeviceParams {};
		subdeviceParams.subDeviceId = id.subDeviceInstance;
		NvRmObject subdevice = device.Alloc(NV20_SUBDEVICE_0,
			&subdeviceParams, sizeof(subdeviceParams));

		NV2080_CTRL_GPU_GET_NAME_STRING_PARAMS name {};
		name.gpuNameStringFlags = NV2080_CTRL_GPU_GET_NAME_STRING_FLAGS_TYPE_ASCII;
		try {
			subdevice.Control(NV2080_CTRL_CMD_GPU_GET_NAME_STRING, &name,
				sizeof(name));
			info.name.assign((const char *)name.gpuNameString.ascii,
				strnlen((const char *)name.gpuNameString.ascii,
					sizeof(name.gpuNameString.ascii)));
		} catch (const std::exception &) {
		}

		NV2080_CTRL_FB_GET_INFO_V2_PARAMS fb {};
		fb.fbInfoListSize = 2;
		fb.fbInfoList[0].index = NV2080_CTRL_FB_INFO_INDEX_TOTAL_RAM_SIZE;
		fb.fbInfoList[1].index = NV2080_CTRL_FB_INFO_INDEX_HEAP_FREE;
		try {
			subdevice.Control(NV2080_CTRL_CMD_FB_GET_INFO_V2, &fb, sizeof(fb));
			// Both in KiB.
			info.vramTotal = (uint64_t)fb.fbInfoList[0].data * 1024;
			info.vramFree = (uint64_t)fb.fbInfoList[1].data * 1024;
			if (info.vramFree > info.vramTotal)
				info.vramFree = info.vramTotal;
		} catch (const std::exception &) {
		}

		NV2080_CTRL_BUS_GET_INFO_V2_PARAMS bus {};
		bus.busInfoListSize = 3;
		bus.busInfoList[0].index = NV2080_CTRL_BUS_INFO_INDEX_PCIE_GPU_LINK_CAPS;
		bus.busInfoList[1].index = NV2080_CTRL_BUS_INFO_INDEX_PCIE_ROOT_LINK_CAPS;
		bus.busInfoList[2].index
			= NV2080_CTRL_BUS_INFO_INDEX_PCIE_GPU_LINK_CTRL_STATUS;
		try {
			subdevice.Control(NV2080_CTRL_CMD_BUS_GET_INFO_V2, &bus,
				sizeof(bus));
			info.pcie = DecodePcieLink(bus.busInfoList[0].data,
				bus.busInfoList[1].data, bus.busInfoList[2].data);
		} catch (const std::exception &) {
		}

		NV2080_CTRL_PERF_GET_CURRENT_PSTATE_PARAMS pstate {};
		try {
			subdevice.Control(NV2080_CTRL_CMD_PERF_GET_CURRENT_PSTATE,
				&pstate, sizeof(pstate));
			info.pstate = PstateNumber(pstate.currPstate);
		} catch (const std::exception &) {
		}

		// RM samples the engines' busy time about every 140 ms into a
		// 10-second ring; the newest 7 cover about a second. The
		// parameters are large (process names per sample), so not on the
		// stack.
		auto util = std::make_unique<
			NV2080_CTRL_PERF_GET_GPUMON_PERFMON_UTIL_SAMPLES_V2_PARAMS>();
		util->type = NV2080_CTRL_GPUMON_SAMPLE_TYPE_PERFMON_UTIL;
		util->bufSize = NV2080_CTRL_PERF_GPUMON_PERFMON_UTIL_BUFFER_SIZE;
		try {
			subdevice.Control(
				NV2080_CTRL_CMD_PERF_GET_GPUMON_PERFMON_UTIL_SAMPLES_V2,
				util.get(), sizeof(*util));
			const uint32_t size
				= NV2080_CTRL_PERF_GPUMON_SAMPLE_COUNT_PERFMON_UTIL;
			auto load = [&](auto engine) {
				// util is in units of 0.01 %.
				int64_t average = AverageNewest(size, util->count,
					util->tracker, 7, [&](uint32_t i) {
						return (uint64_t)engine(util->samples[i]).util;
					});
				return average < 0 ? -1
					: (int32_t)std::min<int64_t>(100, (average + 50) / 100);
			};
			info.graphicsLoad = load([](const auto &s) { return s.gr; });
			info.memoryLoad = load([](const auto &s) { return s.fb; });
			info.videoDecodeLoad = load([](const auto &s) { return s.nvdec; });
			if (info.graphicsLoad < 0) {
				info.loadDetail = "RM returned no utilization samples (count "
					+ std::to_string(util->count) + ", tracker "
					+ std::to_string(util->tracker) + ")";
			}
		} catch (const std::exception &e) {
			info.loadDetail = std::string("the utilization control failed: ")
				+ e.what();
		}
	} catch (const std::exception &e) {
		info.error = GP_MARK("The driver did not answer:");
		info.errorDetail = e.what();
	}
	close(fd);
}


GpuSummary
QueryGpus()
{
	GpuSummary summary;
	if (access("/dev/nvidiactl", F_OK) != 0) {
		summary.error = GP_MARK("The NVIDIA driver is not loaded.");
		return summary;
	}
	summary.driverLoaded = true;

	try {
		NvRmApi rm;

		NV0000_CTRL_SYSTEM_GET_BUILD_VERSION_V2_PARAMS version {};
		try {
			rm.Control(rm.Client().Get(),
				NV0000_CTRL_CMD_SYSTEM_GET_BUILD_VERSION_V2, &version,
				sizeof(version));
			summary.driverVersion.assign(version.driverVersionBuffer,
				strnlen(version.driverVersionBuffer,
					sizeof(version.driverVersionBuffer)));
		} catch (const std::exception &) {
		}

		nv_ioctl_card_info_t cards[kMaxGpus] {};
		rm.CardInfo(cards, kMaxGpus);
		for (const nv_ioctl_card_info_t &card : cards) {
			if (!card.valid)
				continue;
			summary.gpus.emplace_back();
			QueryOne(rm, card, summary.gpus.back());
		}
		if (summary.gpus.empty())
			summary.error = GP_MARK("No NVIDIA GPU was found.");
	} catch (const std::exception &e) {
		summary.error = GP_MARK("The driver did not answer:");
		summary.errorDetail = e.what();
	}
	return summary;
}
