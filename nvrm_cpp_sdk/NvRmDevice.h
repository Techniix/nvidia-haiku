#pragma once

#include "NvRmApi.h"
#ifdef __HAIKU__
#include <OS.h>
#endif


class NvRmMemoryMapping {
private:
	NvRmApi *fRm;
	NvU32 fHDevice;
	NvU32 fHMemory;
	void *fPLinearAddress;
	NvU32 fFlags;
	void *fAddress;
	NvU64 fSize;
#ifdef __HAIKU__
	area_id fArea;
#endif

	void Delete();

public:
	inline NvRmMemoryMapping();
	inline NvRmMemoryMapping(NvRmApi &rm, NvU32 hDevice, NvU32 hMemory, void *pLinearAddress, NvU32 flags, void *address, NvU64 size
#ifdef __HAIKU__
		, area_id area
#endif
	);
	inline NvRmMemoryMapping(NvRmMemoryMapping &&other);
	inline ~NvRmMemoryMapping();

	inline NvRmMemoryMapping(const NvRmMemoryMapping &other) = delete;
	inline NvRmMemoryMapping &operator=(const NvRmMemoryMapping &other) = delete;

	inline NvRmMemoryMapping &operator=(NvRmMemoryMapping &&other);

	inline bool IsSet() const;
	inline void *Address() const;
};


class NvRmDevice {
private:
	NvRmObject fDevice;
	NvRmObject fSubdevice;
	NvU32 fDeviceId;
	NvU32 fGpuId;
	NvU32 fDevFsIndex;

public:
	// deviceId is RM's device instance (NV0000_CTRL_GPU_GET_ID_INFO_V2's
	// deviceInstance), which NVKMS also calls the device id.
	NvRmDevice(NvRmApi &rm, NvU32 deviceId);

	// The device instance of the GPU whose gpu_id this is.
	static NvU32 DeviceIdOfGpu(NvRmApi &rm, NvU32 gpuId);

	const NvRmObject &Device() const {return fDevice;}
	const NvRmObject &Subdevice() const {return fSubdevice;}

	NvU32 DeviceId() const {return fDeviceId;}
	// N of /dev/graphics/nvidia<N>, through which its video memory is mapped.
	NvU32 DevFsIndex() const {return fDevFsIndex;}
	NvU32 GpuId() const {return fGpuId;}

	NvRmMemoryMapping MapMemory(NvHandle hMemory, bool isSystemMemory, NvU64 offset, NvU64 length, NvU32 flags);
	FileDesc ExportObjectToFd(NvHandle hParent, NvHandle hObject);
	NvRmObject ImportObjectFromFd(NvHandle hParent, int fd);
};


NvRmMemoryMapping::NvRmMemoryMapping():
	fRm(nullptr),
	fHDevice(0),
	fHMemory(0),
	fPLinearAddress(nullptr),
	fFlags(0),
	fAddress(nullptr),
	fSize(0)
#ifdef __HAIKU__
	, fArea(-1)
#endif
{
}

NvRmMemoryMapping::NvRmMemoryMapping(NvRmApi &rm, NvU32 hDevice, NvU32 hMemory, void *pLinearAddress, NvU32 flags, void *address, NvU64 size
#ifdef __HAIKU__
	, area_id area
#endif
):
	fRm(&rm),
	fHDevice(hDevice),
	fHMemory(hMemory),
	fPLinearAddress(pLinearAddress),
	fFlags(flags),
	fAddress(address),
	fSize(size)
#ifdef __HAIKU__
	, fArea(area)
#endif
{
}

NvRmMemoryMapping::NvRmMemoryMapping(NvRmMemoryMapping &&other):
	fRm(other.fRm),
	fHDevice(other.fHDevice),
	fHMemory(other.fHMemory),
	fPLinearAddress(other.fPLinearAddress),
	fFlags(other.fFlags),
	fAddress(other.fAddress),
	fSize(other.fSize)
#ifdef __HAIKU__
	, fArea(other.fArea)
#endif
{
	other.fAddress = nullptr;
#ifdef __HAIKU__
	other.fArea = -1;
#endif
}

NvRmMemoryMapping::~NvRmMemoryMapping()
{
	if (IsSet()) {
		Delete();
	}
}

NvRmMemoryMapping &NvRmMemoryMapping::operator=(NvRmMemoryMapping &&other)
{
	if (this == &other) {
		return *this;
	}
	if (IsSet()) {
		Delete();
	}
	fRm = other.fRm;
	fHDevice = other.fHDevice;
	fHMemory = other.fHMemory;
	fPLinearAddress = other.fPLinearAddress;
	fFlags = other.fFlags;
	fAddress = other.fAddress;
	fSize = other.fSize;
#ifdef __HAIKU__
	// Without this the area of a moved-in mapping was never deleted (and
	// this object kept the id of the area it had just deleted).
	fArea = other.fArea;
	other.fArea = -1;
#endif

	other.fAddress = nullptr;
	return *this;
}

bool NvRmMemoryMapping::IsSet() const
{
	return fAddress != nullptr;
}

void *NvRmMemoryMapping::Address() const
{
	return fAddress;
}
