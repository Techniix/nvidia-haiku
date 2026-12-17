#include "NvKmsDevice.h"

#include <assert.h>

#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>

#include <string.h>

#include <string>
#include <system_error>

#include "ErrorUtils.h"

extern "C" {
#include "nvUnixVersion.h"
}

#include "NvKmsApi.h"


NvKmsDevice::NvKmsDevice(NvKmsApi &nvKmsApi, NvU32 rmDeviceId):
	fNvKmsApi(nvKmsApi)
{
	NvKmsAllocDeviceParams params {};
	strcpy(params.request.versionString, NV_VERSION_STRING);
#if 1
	params.request.deviceId = rmDeviceId;
#else
	params.request.deviceId.rmDeviceId = rmDeviceId;
#endif
	CheckErrno(fNvKmsApi.Control(NVKMS_IOCTL_ALLOC_DEVICE, &params, sizeof(params)));
	// NVKMS answers a refused device with a status, not an error: a kernel
	// module of another release (an update not yet rebooted into), no GPU,
	// or a display engine it could not start.
	switch (params.reply.status) {
		case NVKMS_ALLOC_DEVICE_STATUS_SUCCESS:
			break;
		case NVKMS_ALLOC_DEVICE_STATUS_VERSION_MISMATCH:
			throw std::system_error(EPROTO, std::generic_category(),
				"NVKMS: the kernel module is not release " NV_VERSION_STRING
				" (reboot after an update?)");
		case NVKMS_ALLOC_DEVICE_STATUS_NO_HARDWARE_AVAILABLE:
			throw std::system_error(ENODEV, std::generic_category(),
				"NVKMS: no such GPU");
		default:
			throw std::system_error(EIO, std::generic_category(),
				"NVKMS: device allocation failed, status "
					+ std::to_string((int)params.reply.status));
	}
	memcpy(&fInfo, &params.reply, sizeof(fInfo));
}

NvKmsDevice::~NvKmsDevice()
{
	NvKmsFreeDeviceParams params {};
	params.request.deviceHandle = fInfo.deviceHandle;
	int res = fNvKmsApi.Control(NVKMS_IOCTL_FREE_DEVICE, &params, sizeof(params));
	assert(res >= 0);
	(void)res;
}
