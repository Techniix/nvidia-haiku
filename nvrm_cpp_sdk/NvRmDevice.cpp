#include "NvRmDevice.h"

#include <assert.h>

#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>

#ifdef __HAIKU__
#include "nv-haiku.h"
#endif

extern "C" {
#include "class/cl0080.h" // NV01_DEVICE_0
#include "class/cl2080.h" // NV20_SUBDEVICE_0

#include "ctrl/ctrl0000/ctrl0000gpu.h"
#include "ctrl/ctrl0000/ctrl0000unix.h"
#include "ctrl/ctrl2080/ctrl2080gpu.h"
}

#include "ErrorUtils.h"


// NV_ESC_CARD_INFO's array, as many as RM drives (NV_MAX_GPUS).
static const NvU32 kMaxCards = 32;


void NvRmMemoryMapping::Delete()
{
	// Called from the destructor and move assignment: must not throw.
#ifdef __HAIKU__
	delete_area(fArea);
	fArea = -1;
#else
	munmap(fAddress, fSize);
#endif
	try {
		fRm->UnmapMemory(fHDevice, fHMemory, fPLinearAddress, fFlags);
	} catch (...) {
	}
	fAddress = nullptr;
}


NvRmDevice::NvRmDevice(NvRmApi &rm, NvU32 deviceId):
	fDeviceId(deviceId)
{
	NV0080_ALLOC_PARAMETERS deviceParams = {
		.deviceId = deviceId,
		.hClientShare = rm.Client().Get()
	};
	fDevice = rm.Client().Alloc(NV01_DEVICE_0, &deviceParams);
	fSubdevice = fDevice.Alloc(NV20_SUBDEVICE_0, nullptr);

	NV2080_CTRL_GPU_GET_ID_PARAMS id {};
	fSubdevice.Control(NV2080_CTRL_CMD_GPU_GET_ID, &id, sizeof(id));
	fGpuId = id.gpuId;

	// The node is numbered by the driver, not by RM: NV_ESC_CARD_INFO
	// gives it as the card's minor number.
	nv_ioctl_card_info_t cards[kMaxCards] {};
	rm.CardInfo(cards, kMaxCards);
	for (const nv_ioctl_card_info_t &card : cards) {
		if (card.valid && card.gpu_id == fGpuId) {
			fDevFsIndex = card.minor_number;
			return;
		}
	}
	RaiseErrno(ENODEV);
}


NvU32 NvRmDevice::DeviceIdOfGpu(NvRmApi &rm, NvU32 gpuId)
{
	NV0000_CTRL_GPU_GET_ID_INFO_V2_PARAMS info {};
	info.gpuId = gpuId;
	rm.Control(rm.Client().Get(), NV0000_CTRL_CMD_GPU_GET_ID_INFO_V2, &info,
		sizeof(info));
	return info.deviceInstance;
}


NvRmMemoryMapping NvRmDevice::MapMemory(NvHandle hMemory, bool isSystemMemory, NvU64 offset, NvU64 length, NvU32 flags)
{
	NvRmApi &rm = *fDevice.Rm();

	void *pLinearAddress {};

	FileDesc memFd;
	if (isSystemMemory) {
		memFd = FileDesc(open("/dev/" NVIDIA_CONTROL_DEVICE_NAME, O_RDWR | O_CLOEXEC));
	} else {
		char fileName[256];
		sprintf(fileName, "/dev/" NVIDIA_DEVICE_NAME "%" PRIu32, DevFsIndex());
		memFd = FileDesc(open(fileName, O_RDWR | O_CLOEXEC));
	}
	if (!memFd.IsSet())
		RaiseErrno(errno);

	rm.MapMemory(fDevice.Get(), hMemory, offset, length, pLinearAddress, flags, memFd.Get());

#ifdef __HAIKU__
	nv_haiku_map_params mapParams {
		.name = "NVRM",
		.addressSpec = B_ANY_ADDRESS,
		.protection = B_READ_AREA | B_WRITE_AREA,
	};
	int ret = NvRmIoctl(memFd.Get(), NV_HAIKU_MAP, &mapParams, sizeof(mapParams));
	if (ret < 0) {
		// Don't leave the RM mapping behind; report the map error, not
		// whatever the unmap does to errno.
		int mapErrno = errno;
		try {
			rm.UnmapMemory(fDevice.Get(), hMemory, pLinearAddress, flags);
		} catch (const std::system_error&) {
		}
		RaiseErrno(mapErrno);
	}
	return NvRmMemoryMapping(rm, fDevice.Get(), hMemory, pLinearAddress, flags, mapParams.address, length, ret);
#else
	void *address = (void*)mmap(0, length, PROT_READ|PROT_WRITE, MAP_SHARED, memFd.Get(), 0);
	if (address == MAP_FAILED) {
		int mapErrno = errno;
		try {
			rm.UnmapMemory(fDevice.Get(), hMemory, pLinearAddress, flags);
		} catch (const std::system_error&) {
		}
		RaiseErrno(mapErrno);
	}
	return NvRmMemoryMapping(rm, fDevice.Get(), hMemory, pLinearAddress, flags, address, length);
#endif
}

FileDesc NvRmDevice::ExportObjectToFd(NvHandle hParent, NvHandle hObject)
{
	NvRmApi &rm = *fDevice.Rm();
	FileDesc outFd(open("/dev/" NVIDIA_CONTROL_DEVICE_NAME, O_RDWR | O_CLOEXEC));
	CheckErrno(outFd.Get());
	NV0000_CTRL_OS_UNIX_EXPORT_OBJECT_TO_FD_PARAMS params {
		.object = {
			.type = NV0000_CTRL_OS_UNIX_EXPORT_OBJECT_TYPE_RM,
			.data = {
				.rmObject = {
					.hDevice = fDevice.Get(),
					.hParent = hParent,
					.hObject = hObject,
				},
			},
		},
		.fd = outFd.Get()
	};
	rm.Client().Control(NV0000_CTRL_CMD_OS_UNIX_EXPORT_OBJECT_TO_FD, &params, sizeof(params));
	return outFd.Detach();
}

NvRmObject NvRmDevice::ImportObjectFromFd(NvHandle hParent, int inFd)
{
	NvRmApi &rm = *fDevice.Rm();
	NV0000_CTRL_OS_UNIX_IMPORT_OBJECT_FROM_FD_PARAMS params {
		.fd = inFd,
		.object = {
			.type = NV0000_CTRL_OS_UNIX_EXPORT_OBJECT_TYPE_RM,
			.data = {
				.rmObject = {
					.hDevice = fDevice.Get(),
					.hParent = hParent,
				},
			},
		},
	};
	rm.Client().Control(NV0000_CTRL_CMD_OS_UNIX_IMPORT_OBJECT_FROM_FD, &params, sizeof(params));
	return NvRmObject(rm, params.object.data.rmObject.hObject);
}
