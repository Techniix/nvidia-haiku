#pragma once

/*
 * Semaphore-surface fences for Renga's sync objects (R-18,
 * docs/gpu-fences.md): the NV_HAIKU_KMS_*FENCE* ops and DRM_IOCTL_SYNCOBJ_*
 * of an nvidia-modeset descriptor.
 */

#include <lock.h>
#include <util/DoublyLinkedList.h>


struct syncobj_file;
class FenceContext;


class NvHaikuKmsFences {
public:
	~NvHaikuKmsFences();

	// Answers the fence ops and the syncobj ioctls; B_DEV_INVALID_IOCTL
	// for anything else. Never called with the NVKMS lock held.
	status_t Control(uint32 op, void *data, size_t len);

private:
	status_t SyncobjFile(syncobj_file **_file);
	FenceContext *Lookup(uint32 handle);

	status_t GetCaps(void *data);
	status_t CreateContext(void *data);
	status_t DestroyContext(void *data);
	status_t CreateFence(void *data);
	status_t AttachFence(void *data);
	status_t Wait(void *data);

	// Serialises the ops of this descriptor; a context is destroyed only
	// with it held, so an op that found one may use it until it unlocks.
	mutex fLock = MUTEX_INITIALIZER("nvkms fences");
	DoublyLinkedList<FenceContext> fContexts;
	uint32 fNextHandle = 1;
	syncobj_file *fSyncobjFile {};
};


// At driver load and unload: Renga's syncobj module (optional), and the
// KAPI devices made for fences, which must go before nvKmsModuleUnload().
void nv_haiku_fences_init();
void nv_haiku_fences_fini();
