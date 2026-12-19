/*
 * The DRM render node of a GPU; see RenderNode.h.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include "RenderNode.h"

#include <errno.h>
#include <string.h>

#include <KernelExport.h>

#include <AutoDeleter.h>
#include <kernel.h>
#include <util/AutoLock.h>

#include "Device.h"
#include "Driver.h"
#include "DrmRenderNode.h"
#include "Syncobj.h"


const device_hooks gNvHaikuRenderNodeClass
	= GetDevfsNodeClass<NvHaikuDriver, NvHaikuRenderNode, NvHaikuRenderNodeHandle>();


// Renguin and Renga's syncobj module encode the requests as Linux does; so
// does DrmRenderNode.h (tests/drm-render-node checks it against Linux's
// DRM_IOCTL_SYNCOBJ_CREATE).


status_t
NvHaikuRenderNode::Open(uint32 flags, DevfsNodeHandle &handle)
{
	ObjectDeleter<NvHaikuRenderNodeHandle> handleImpl(
		new(std::nothrow) NvHaikuRenderNodeHandle(this));
	if (!handleImpl.IsSet())
		return B_NO_MEMORY;
	handle = DevfsNodeHandle(nullptr, handleImpl.Detach());
	return B_OK;
}


NvHaikuRenderNodeHandle::NvHaikuRenderNodeHandle(NvHaikuRenderNode *node)
	:
	fNode(node)
{
}


NvHaikuRenderNodeHandle::~NvHaikuRenderNodeHandle()
{
	if (fSyncobjFile != nullptr)
		NvHaikuDriver::Instance().Syncobj()->close_file(fSyncobjFile);
	mutex_destroy(&fSyncobjLock);
}


status_t
NvHaikuRenderNodeHandle::Close()
{
	return B_OK;
}


// Renguin calls from the kernel, programs from user space: copy from
// either, and refuse a user address that is not one.
static bool
CopyFromCaller(void *to, const void *from, size_t length)
{
	if (IS_USER_ADDRESS(from))
		return user_memcpy(to, from, length) == B_OK;
	if (!IS_KERNEL_ADDRESS(from))
		return false;
	memcpy(to, from, length);
	return true;
}


static bool
CopyToCaller(void *to, const void *from, size_t length)
{
	if (IS_USER_ADDRESS(to))
		return user_memcpy(to, from, length) == B_OK;
	if (!IS_KERNEL_ADDRESS(to))
		return false;
	memcpy(to, from, length);
	return true;
}


status_t
NvHaikuRenderNodeHandle::Control(uint32 op, void *data, size_t length)
{
	// Only DRM's requests, with Linux's numbers, reach a render node.
	if (drm::IocType(op) != drm::kDrmType)
		return B_DEV_INVALID_IOCTL;

	const nv_state_t *nv = fNode->Device()->Nv();
	drm::NodeIdentity identity = {};
	identity.domain = nv->pci_info.domain;
	identity.bus = nv->pci_info.bus;
	identity.slot = nv->pci_info.slot;
	identity.function = nv->pci_info.function;
	syncobj_module_info *module = NvHaikuDriver::Instance().Syncobj();
	identity.syncobj = module != nullptr;
	identity.prime = false;

	static const drm::Copier copier = {CopyFromCaller, CopyToCaller};
	switch (drm::HandleIoctl(identity, op, data, copier)) {
		case drm::Error::None:
			return B_OK;
		case drm::Error::Fault:
			return B_BAD_ADDRESS;
		case drm::Error::Invalid:
			return B_BAD_VALUE;
		case drm::Error::NotHandled:
			break;
	}

	if (module != nullptr && module->is_syncobj_ioctl(op)) {
		syncobj_file *file;
		{
			MutexLocker locker(fSyncobjLock);
			if (fSyncobjFile == nullptr) {
				status_t status = module->open_file(&fSyncobjFile);
				if (status < B_OK) {
					fSyncobjFile = nullptr;
					return status;
				}
			}
			file = fSyncobjFile;
		}
		return module->ioctl(file, op, data, length);
	}

	// nvidia-drm's own requests and the rest of DRM: not yet.
	return ENOTTY;
}
