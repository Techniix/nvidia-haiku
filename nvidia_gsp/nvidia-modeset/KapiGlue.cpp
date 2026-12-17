/*
 * NVKMS kernel-API (KAPI) clients on Haiku/Renga: the OS side of
 * nvkms_open_from_kapi(), nvkms_close_from_kapi() and
 * nvkms_ioctl_from_kapi(), as kernel-open/nvidia-modeset/nvidia-modeset-linux.c
 * provides them on Linux (MIT).
 *
 * KAPI is NVKMS's interface for other kernel code: nvidia-drm uses it on
 * Linux. Quasar uses it for semaphore-surface fences (docs/gpu-fences.md,
 * Renga request R-18). A KAPI device is an NVKMS client of type
 * NVKMS_CLIENT_KERNEL_SPACE whose event queue is drained by
 * nvKmsKapiHandleEventQueueChange(), which issues NVKMS ioctls itself, so
 * it must run in a thread of its own without the NVKMS lock: here a DPC
 * queue, as Linux uses its nvkms kthread queue. The timer queue would not
 * do, since its callbacks hold the NVKMS lock.
 */

extern "C" {
#include <nvidia-modeset-os-interface.h>
#include <nvkms.h>
}

#include <new>

#include <KernelExport.h>
#include <DPC.h>
#include <team.h>

#include <AutoDeleter.h>
#include <util/AutoLock.h>
#include <util/DoublyLinkedList.h>

#include "ContainerOf.h"
#include "KapiGlue.h"
#include "KmsDriver.h"


struct nvkms_per_open final: public DPCCallback {
	// DPCCallback is itself a list element (of its queue), so the list of
	// KAPI clients uses a member link.
	DoublyLinkedListLink<nvkms_per_open> fLink;
	struct NvKmsKapiDevice *fDevice;
	void *fData {};	// nvKmsOpen()'s cookie

	explicit nvkms_per_open(struct NvKmsKapiDevice *device): fDevice(device) {}

	void DoDPC(DPCQueue *) final
	{
		nvKmsKapiHandleEventQueueChange(fDevice);
	}
};


// Guards sKapiOpens and the lazy start of sEventQueue. Never held while
// calling into NVKMS.
static mutex sKapiLock = MUTEX_INITIALIZER("nvkms kapi");
static DoublyLinkedList<nvkms_per_open,
	DoublyLinkedListMemberGetLink<nvkms_per_open, &nvkms_per_open::fLink> >
	sKapiOpens;
static DPCQueue sEventQueue;
static bool sEventQueueReady = false;


static status_t
start_event_queue()
{
	MutexLocker _(&sKapiLock);
	if (sEventQueueReady)
		return B_OK;
	status_t status = sEventQueue.Init("nvkms kapi events",
		B_URGENT_DISPLAY_PRIORITY, 4);
	if (status != B_OK)
		return status;
	sEventQueueReady = true;
	return B_OK;
}


// Waits until every event callback queued so far has run.
static void
flush_event_queue()
{
	sem_id done = create_sem(0, "nvkms kapi flush");
	if (done < B_OK)
		return;
	if (sEventQueue.Add([](void *sem) {
			release_sem_etc((sem_id)(addr_t)sem, 1, B_DO_NOT_RESCHEDULE);
		}, (void*)(addr_t)done) == B_OK) {
		acquire_sem(done);
	}
	delete_sem(done);
}


bool
nv_haiku_kapi_event_queue_changed(nvkms_per_open_handle_t *pOpenKernel,
	NvBool eventsAvailable)
{
	auto popen = (nvkms_per_open*)pOpenKernel;
	MutexLocker _(&sKapiLock);
	// Is this a KAPI client? User clients are NvHaikuKmsDeviceHandles.
	bool found = false;
	for (auto it = sKapiOpens.GetIterator(); it.HasNext();) {
		if (it.Next() == popen) {
			found = true;
			break;
		}
	}
	if (!found)
		return false;
	// One queued callback per client at a time, as Linux's kthread queue
	// item: Add() refuses a callback that is already queued, and the
	// callback drains the whole event queue.
	if (eventsAvailable)
		sEventQueue.Add(popen);
	return true;
}


void
nv_haiku_kapi_fini()
{
	MutexLocker _(&sKapiLock);
	if (sEventQueueReady) {
		sEventQueueReady = false;
		_.Unlock();
		sEventQueue.Close(true);
	}
}


extern "C" {

struct nvkms_per_open *
nvkms_open_from_kapi(struct NvKmsKapiDevice *device)
{
	if (start_event_queue() != B_OK)
		return NULL;

	ObjectDeleter<nvkms_per_open> popen(new(std::nothrow) nvkms_per_open(device));
	if (!popen.IsSet())
		return NULL;

	// Listed before nvKmsOpen(), which may already queue events for it.
	{
		MutexLocker _(&sKapiLock);
		sKapiOpens.Add(popen.Get());
	}
	{
		MutexLocker lock(&NvHaikuKmsDriver::Instance().Locker());
		popen->fData = nvKmsOpen(team_get_kernel_team_id(),
			NVKMS_CLIENT_KERNEL_SPACE, (nvkms_per_open_handle_t*)popen.Get());
	}
	if (popen->fData == NULL) {
		MutexLocker _(&sKapiLock);
		sKapiOpens.Remove(popen.Get());
		_.Unlock();
		sEventQueue.Cancel(popen.Get());
		flush_event_queue();
		return NULL;
	}
	return popen.Detach();
}


void
nvkms_close_from_kapi(struct nvkms_per_open *popen)
{
	{
		MutexLocker lock(&NvHaikuKmsDriver::Instance().Locker());
		nvKmsClose(popen->fData);
		popen->fData = NULL;
	}
	{
		MutexLocker _(&sKapiLock);
		sKapiOpens.Remove(popen);
	}
	// As Linux flushes the client's kthread queue item: no event callback
	// may run after this returns.
	sEventQueue.Cancel(popen);
	flush_event_queue();
	delete popen;
}


NvBool
nvkms_ioctl_from_kapi(struct nvkms_per_open *popen, NvU32 cmd,
	void *params_address, const size_t params_size)
{
	MutexLocker lock(&NvHaikuKmsDriver::Instance().Locker());
	return nvKmsIoctl(popen->fData, cmd, (NvU64)(addr_t)params_address,
		params_size);
}


// Linux returns NV_FALSE here only while suspend holds its power-management
// lock. This port has no suspend yet (Renga F-37), so it never refuses.
NvBool
nvkms_ioctl_from_kapi_try_pmlock(struct nvkms_per_open *popen, NvU32 cmd,
	void *params_address, const size_t params_size)
{
	return nvkms_ioctl_from_kapi(popen, cmd, params_address, params_size);
}

}	// extern "C"
