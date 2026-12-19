#include "Driver.h"
#include "RenderNode.h"

#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

#include <AutoDeleter.h>

#include "nv-include.h"
#include "nv-haiku.h"
#include "nv-haiku-kernel.h"

#include "ControlDevice.h"
#include "Device.h"
#include "Syncobj.h"
#include "os-haiku-misc.h"


#define CHECK_RET(err) {status_t _err = (err); if (_err < B_OK) return _err;}


NvHaikuDriver NvHaikuDriver::sInstance;


static bool ParseUint32(const char *str, char *&strEnd, uint32 &res)
{
	// do not allow leading spaces or zeroes
	if (!(strcmp(str, "0") == 0 || (str[0] >= '1' && str[0] <= '9'))) {
		return false;
	}
	long val = strtol(str, &strEnd, 10);
	if (strEnd == str) {
		return false;
	}
	if ((val == LONG_MIN || val == LONG_MAX) && errno == ERANGE) {
		return false;
	}
	if (val < 0 || val > UINT32_MAX) {
		return false;
	}
	res = val;
	return true;
}

static bool ParseDeviceName(const char *name, uint32 &index)
{
	const char *deviceNamePrefix = NVIDIA_DEVIVE_NAME;
	size_t deviceNamePrefixLen = strlen(deviceNamePrefix);
	if (strncmp(deviceNamePrefix, name, deviceNamePrefixLen) != 0) {
		return false;
	}

	char *strEnd {};
	if (!ParseUint32(name + deviceNamePrefixLen, strEnd, index)) {
		return false;
	}
	if (*strEnd != '\0') {
		return false;
	}
	return true;
}


NvHaikuDriver::~NvHaikuDriver()
{
	NV_HAIKU_TRACE("-NvHaikuDriver\n");

	// Descriptors RM released last: closing them is RM work on devices
	// that still exist.
	fReleaseQueue.Shutdown();

	// Let queued RM work finish while its GPUs still exist.
	fWorkQueue.Flush(true);

	for (int32 i = 0; i < fRenderNodes.Count(); i++) {
		delete fRenderNodes[i];
	}

	for (int32 i = 0; i < fDevices.Count(); i++) {
		delete fDevices[i];
	}

	if (fControlDevice != nullptr) {
		delete fControlDevice;
	}

	// Drains anything queued during device teardown, then stops the thread.
	fWorkQueue.Shutdown();

	if (fInitRmDone) {
		rm_shutdown_rm(nullptr);
	}

	fIntrSafePool.ReclaimAll();

	if (fSyncobj != nullptr) {
		put_module(B_SYNCOBJ_MODULE_NAME);
	}

	if (fPCI != nullptr) {
		put_module(B_PCI_MODULE_NAME);
	}
}

status_t NvHaikuDriver::Init()
{
	NV_HAIKU_TRACE("+NvHaikuDriver\n");

	CHECK_RET(get_module(B_PCI_MODULE_NAME, (module_info**)&fPCI));

	// Renga's DRM sync objects (R-18). Every open descriptor of our devices
	// gets its own handle table from the module, so Mesa's DRM syncobj code
	// works on the descriptor NVK already has, and the submit path can
	// attach GPU fences to the handles the program passes in. Without the
	// module the syncobj ioctls are simply not answered.
	if (get_module(B_SYNCOBJ_MODULE_NAME, (module_info**)&fSyncobj) < B_OK) {
		dprintf("nvidia_gsp: %s not found, DRM sync objects unavailable\n",
			B_SYNCOBJ_MODULE_NAME);
		fSyncobj = nullptr;
	}

	fIntrSafePool.Maintain();

	// RM may queue work items (deferred timer callbacks, error recovery)
	// from the moment it initializes.
	CHECK_RET(fWorkQueue.Init("nvidia work queue", B_URGENT_DISPLAY_PRIORITY));
	CHECK_RET(fReleaseQueue.Init("nvidia file release", B_NORMAL_PRIORITY));

	if (!rm_init_rm(nullptr)) {
		return B_ERROR;
	}
	fInitRmDone = true;

	fControlDevice = new(std::nothrow) NvHaikuControlDevice();
	if (fControlDevice == nullptr) {
		return B_NO_MEMORY;
	}

	dprintf("nvidia_gsp: NVIDIA PCI devices:\n");
	pci_info pciInfo {};
	for (uint32 i = 0; fPCI->get_nth_pci_info(i, &pciInfo) >= B_OK; i++) {
		ObjectDeleter<NvHaikuDevice> device;
		if (NvHaikuDevice::Probe(device, pciInfo) < B_OK)
			continue;

		uint32 deviceIndex = fDevices.Count();
		CHECK_RET(fDevices.Add(device.Get()));
		device->SetDeviceIndex(deviceIndex);
		device.Detach();
	}

	// A DRM render node for each GPU (GPU item step 2, RenderNode.h).
	for (int32 i = 0; i < fDevices.Count(); i++) {
		NvHaikuRenderNode *node = new(std::nothrow) NvHaikuRenderNode(fDevices[i]);
		if (node == nullptr)
			return B_NO_MEMORY;
		if (fRenderNodes.Add(node) != B_OK) {
			delete node;
			return B_NO_MEMORY;
		}
	}

	CHECK_RET(fDeviceNamesArray.Init(1 + 2 * fDevices.Count()));
	fDeviceNamesArray.SetName(0, NVIDIA_CONTROL_DEVIVE_NAME);
	for (int32 i = 0; i < fDevices.Count(); i++) {
		char name[128];
		sprintf(name, NVIDIA_DEVIVE_NAME "%" B_PRId32, i);
		fDeviceNamesArray.SetName(1 + i, name);
		sprintf(name, NV_RENDER_NODE_NAME "%" B_PRIu32,
			kNvRenderNodeFirstMinor + (uint32)i);
		fDeviceNamesArray.SetName(1 + fDevices.Count() + i, name);
	}

	return B_OK;
}

status_t NvHaikuDriver::InitDriver()
{
	NV_HAIKU_TRACE("InitDriver\n");
	module_info *moduleInfo;
	return get_module(NV_HAIKU_MODULE_NAME, &moduleInfo);
}

void NvHaikuDriver::UninitDriver()
{
	NV_HAIKU_TRACE("UninitDriver\n");
	put_module(NV_HAIKU_MODULE_NAME);
}

const char **NvHaikuDriver::PublishDevices()
{
	return Instance().fDeviceNamesArray.Names();
}

DevfsNodeInstance NvHaikuDriver::FindDevice(const char *name)
{
	if (strcmp(name, NVIDIA_CONTROL_DEVIVE_NAME) == 0) {
		return DevfsNodeInstance(&gNvHaikuControlDeviceClass, Instance().fControlDevice);
	}
	uint32 index;
	if (ParseDeviceName(name, index)) {
		if (index >= (uint32)Instance().fDevices.Count()) {
			return DevfsNodeInstance();
		}
		return DevfsNodeInstance(&gNvHaikuDeviceClass, Instance().fDevices[index]);
	}
	const size_t renderPrefixLength = strlen(NV_RENDER_NODE_NAME);
	if (strncmp(name, NV_RENDER_NODE_NAME, renderPrefixLength) == 0) {
		char *end {};
		uint32 minor;
		if (!ParseUint32(name + renderPrefixLength, end, minor) || *end != '\0'
			|| minor < kNvRenderNodeFirstMinor
			|| minor - kNvRenderNodeFirstMinor
				>= (uint32)Instance().fRenderNodes.Count())
			return DevfsNodeInstance();
		return DevfsNodeInstance(&gNvHaikuRenderNodeClass,
			Instance().fRenderNodes[minor - kNvRenderNodeFirstMinor]);
	}
	return DevfsNodeInstance();
}


DRIVER_ENTRY_POINTS(NvHaikuDriver)
