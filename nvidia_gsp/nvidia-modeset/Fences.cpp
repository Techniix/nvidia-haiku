/*
 * Semaphore-surface fences for Renga's sync objects (R-18): Quasar's
 * counterpart of nvidia-drm's semsurf fence contexts
 * (kernel-open/nvidia-drm/nvidia-drm-fence.c, MIT), with Renga's syncobj
 * module (generic/syncobj/v1) in place of dma_fence. Design and ABI:
 * docs/gpu-fences.md and nvrm_sdk/nvkms-haiku.h.
 *
 * NVK submits from user space, so the kernel never sees a submission. User
 * space names a slot of an RM semaphore surface and a value; the kernel
 * watches the slot through NVKMS-KAPI and signals the fence when the GPU
 * gets there.
 *
 * One fence context per (surface, slot), with a kernel thread of its own
 * (nvidia-drm has a work thread per context too). The thread alone talks to
 * KAPI and signals fences, so the single semaphore callback a context keeps
 * registered, for its lowest pending value, needs none of nvidia-drm's
 * registration races. KAPI's callback and the syncobj callbacks only queue
 * work and release the thread's semaphore: they may run in interrupt
 * context or with the syncobj module's lock held.
 *
 * Fences time out (B_TIMED_OUT) after at most 5 s, as nvidia-drm's
 * (-ETIMEDOUT), so a hung channel cannot leave a compositor waiting; when a
 * context is destroyed its pending fences signal with B_CANCELED.
 */

extern "C" {
#include <nvidia-modeset-os-interface.h>
#include <nvkms.h>
#include <nvkms-kapi.h>
#include <nvkms-kapi-private.h>
#include <nv-gpu-info.h>
#include <nvUnixVersion.h>
}

#include <new>
#include <stdlib.h>

#include <KernelExport.h>
#include <kernel.h>

#include <AutoDeleter.h>
#include <util/AutoLock.h>
#include <util/DoublyLinkedList.h>

#include <syncobj_module.h>

#include "nvkms-haiku.h"
#include "FenceQueue.h"
#include "Fences.h"


#define FENCE_TRACE(x...) dprintf("nvidia-modeset: fences: " x)

static const char* const kDriverName = "nvidia";
static const char* const kTimelineName = "nvidia.semaphore_surface";

// When registering the semaphore callback failed: how soon to try again.
static const bigtime_t kRetryDelay = 10000;


// #pragma mark - KAPI devices


/*
 * One KAPI device per GPU, made on first use and kept until the driver is
 * unloaded: the semaphore surfaces are duplicated into its RM client.
 */
struct FenceDevice {
	NvU32						gpuId;
	struct NvKmsKapiDevice*		device;
	NvU64						stride;
	NvU64						maxSubmittedOffset;
};

static syncobj_module_info* sSyncobj;
static struct NvKmsKapiFunctionsTable sKapi;
static bool sKapiReady;
// Guards sKapi's setup and sDevices; never held while NVKMS's lock is.
static mutex sDeviceLock = MUTEX_INITIALIZER("nvkms fence devices");
static FenceDevice sDevices[NV_MAX_GPUS];
static uint32 sDeviceCount;


// KAPI requires an event callback. The display events it reports belong to
// the accelerant's NVKMS client, not to this one, which only does fences.
static void
fence_device_event(const struct NvKmsKapiEvent*)
{
}


static status_t
get_fence_device(NvU32 gpuId, FenceDevice** _device)
{
	MutexLocker _(&sDeviceLock);

	if (!sKapiReady) {
		sKapi.versionString = NV_VERSION_STRING;
		if (!nvKmsKapiGetFunctionsTableInternal(&sKapi)) {
			FENCE_TRACE("NVKMS-KAPI %s refused\n", NV_VERSION_STRING);
			return B_ERROR;
		}
		sKapiReady = true;
	}

	for (uint32 i = 0; i < sDeviceCount; i++) {
		if (sDevices[i].gpuId == gpuId) {
			*_device = &sDevices[i];
			return B_OK;
		}
	}
	if (sDeviceCount == NV_MAX_GPUS)
		return B_NO_MEMORY;

	struct NvKmsKapiAllocateDeviceParams params = {};
	params.gpuId = gpuId;
	params.eventCallback = fence_device_event;
	struct NvKmsKapiDevice* device = sKapi.allocateDevice(&params);
	if (device == NULL)
		return B_BAD_VALUE;

	MemoryDeleter info(calloc(1, sizeof(struct NvKmsKapiDeviceResourcesInfo)));
	if (!info.IsSet()) {
		sKapi.freeDevice(device);
		return B_NO_MEMORY;
	}
	auto resources = (struct NvKmsKapiDeviceResourcesInfo*)info.Get();
	if (!sKapi.getDeviceResourcesInfo(device, resources)) {
		FENCE_TRACE("no resource info for GPU %#" B_PRIx32 "\n", gpuId);
		sKapi.freeDevice(device);
		return B_ERROR;
	}

	FenceDevice& entry = sDevices[sDeviceCount++];
	entry.gpuId = gpuId;
	entry.device = device;
	entry.stride = resources->caps.semsurf.stride;
	entry.maxSubmittedOffset = resources->caps.semsurf.maxSubmittedOffset;
	FENCE_TRACE("GPU %#" B_PRIx32 ": semaphore surface stride %" B_PRIu64
		", max submitted at %" B_PRIu64 "\n", gpuId, (uint64)entry.stride,
		(uint64)entry.maxSubmittedOffset);
	*_device = &entry;
	return B_OK;
}


void
nv_haiku_fences_init()
{
	// Optional: without it the fence ops and syncobj ioctls answer
	// B_NOT_SUPPORTED, as the RM device's do (BaseDevice.cpp).
	if (get_module(B_SYNCOBJ_MODULE_NAME, (module_info**)&sSyncobj) < B_OK) {
		FENCE_TRACE("%s not available; no GPU fences\n",
			B_SYNCOBJ_MODULE_NAME);
		sSyncobj = NULL;
	}
}


void
nv_haiku_fences_fini()
{
	// Every descriptor is closed by now, so no context uses these.
	MutexLocker _(&sDeviceLock);
	for (uint32 i = 0; i < sDeviceCount; i++)
		sKapi.freeDevice(sDevices[i].device);
	sDeviceCount = 0;
	_.Unlock();

	if (sSyncobj != NULL) {
		put_module(B_SYNCOBJ_MODULE_NAME);
		sSyncobj = NULL;
	}
}


// #pragma mark - FenceContext


/*
 * A FENCE_WAIT: when its fence signals, KAPI is asked to set the slot to
 * postValue once it reaches preValue. Lives in the context's armed list
 * until the fence's callback moves it to the ready list, for the thread.
 */
struct FenceWait: DoublyLinkedListLinkImpl<FenceWait> {
	enum State {kArmed, kReady, kOrphaned};

	FenceContext*			context;
	syncobj_fence*			fence;		// a reference
	syncobj_fence_callback	callback;
	NvU64					preValue;
	NvU64					postValue;
	State					state;
};


class FenceContext: public DoublyLinkedListLinkImpl<FenceContext> {
public:
	static status_t Create(FenceDevice* device, NvU64 index,
		NvU64 paramsUser, NvU64 paramsSize, FenceContext** _context);
	// Stops the thread, frees the surface and deletes the context.
	void Destroy();

	uint32 Handle() const {return fHandle;}
	void SetHandle(uint32 handle) {fHandle = handle;}

	// A new fence, with a reference for the caller.
	status_t CreateFence(NvU64 waitValue, uint32 timeoutMs,
		syncobj_fence** _fence);
	// Takes over the caller's reference to fence.
	status_t AddWait(syncobj_fence* fence, NvU64 preValue, NvU64 postValue);

	FenceContext() = default;
	~FenceContext() = default;

private:
	static status_t ThreadEntry(void* self);
	static void SemaphoreCallback(void* self);
	static void WaitCallback(syncobj_fence* fence,
		syncobj_fence_callback* callback);

	void Run();
	bigtime_t Process();
	NvU64 Value() const;
	void Signal(FenceQueueEntry* entries, status_t status);
	void FreeWaits(DoublyLinkedList<FenceWait>& waits);

	FenceDevice*			fDevice {};
	uint32					fHandle {};
	NvU64					fIndex {};
	struct NvKmsKapiSemaphoreSurface* fSurface {};
	volatile uint8*			fSlot {};
	volatile const uint64_t* fMaxSubmitted {};

	sem_id					fWake = -1;
	thread_id				fThread = -1;

	// The thread's: the registered semaphore callback, if any.
	struct NvKmsKapiSemaphoreSurfaceCallback* fCallback {};
	NvU64					fCallbackValue {};
	bool					fTimeoutLogged = false;
	bool					fRetryLogged = false;

	// Guards everything below. Taken with interrupts off: the syncobj
	// callbacks take it with the module's lock held.
	spinlock				fLock = B_SPINLOCK_INITIALIZER;
	bool					fQuit = false;
	FenceQueue				fQueue;
	DoublyLinkedList<FenceWait> fArmed;
	DoublyLinkedList<FenceWait> fReady;
};


// Whether [address, address + size) lies within one mapped area. KAPI maps
// the size user space claims for the surface; checking the result rather
// than that claim is immune to the claim changing between two reads.
static bool
is_mapped(volatile const void* address, size_t size)
{
	area_info info;
	area_id area = area_for((void*)address);
	if (area < B_OK || get_area_info(area, &info) != B_OK)
		return false;
	addr_t start = (addr_t)info.address;
	addr_t at = (addr_t)address;
	return at >= start && at - start <= info.size
		&& size <= info.size - (at - start);
}


status_t
FenceContext::Create(FenceDevice* device, NvU64 index, NvU64 paramsUser,
	NvU64 paramsSize, FenceContext** _context)
{
	if (device->stride == 0)
		return B_NOT_SUPPORTED;
	if (paramsSize != sizeof(struct NvKmsKapiPrivImportSemaphoreSurfaceParams)
		|| !IS_USER_ADDRESS(paramsUser) || index > UINT32_MAX)
		return B_BAD_VALUE;

	ObjectDeleter<FenceContext> context(new(std::nothrow) FenceContext);
	if (!context.IsSet())
		return B_NO_MEMORY;
	context->fDevice = device;
	context->fIndex = index;

	void* semaphores = NULL;
	void* maxSubmitted = NULL;
	context->fSurface = sKapi.importSemaphoreSurface(device->device,
		paramsUser, paramsSize, &semaphores, &maxSubmitted);
	if (context->fSurface == NULL)
		return B_BAD_VALUE;

	status_t status = B_OK;
	context->fSlot = (volatile uint8*)semaphores + index * device->stride;
	if (!is_mapped(context->fSlot, maxSubmitted != NULL
			? sizeof(uint32) : sizeof(uint64)))
		status = B_BAD_INDEX;
	if (status == B_OK && maxSubmitted != NULL) {
		context->fMaxSubmitted = (volatile const uint64_t*)
			((volatile uint8*)maxSubmitted + index * device->stride
				+ device->maxSubmittedOffset);
		if (!is_mapped(context->fMaxSubmitted, sizeof(uint64)))
			status = B_BAD_INDEX;
	}
	if (status == B_OK) {
		context->fWake = create_sem(0, "nvkms fence context");
		if (context->fWake < B_OK)
			status = context->fWake;
	}
	if (status == B_OK) {
		context->fThread = spawn_kernel_thread(&ThreadEntry,
			"nvkms fence context", B_URGENT_DISPLAY_PRIORITY, context.Get());
		if (context->fThread < B_OK)
			status = context->fThread;
	}
	if (status != B_OK) {
		if (context->fWake >= B_OK)
			delete_sem(context->fWake);
		sKapi.freeSemaphoreSurface(device->device, context->fSurface);
		return status;
	}

	resume_thread(context->fThread);
	*_context = context.Detach();
	return B_OK;
}


void
FenceContext::Destroy()
{
	{
		InterruptsSpinLocker _(fLock);
		fQuit = true;
	}
	release_sem(fWake);
	status_t result;
	wait_for_thread(fThread, &result);

	// Disarm the waits. remove_fence_callback() fails only when the
	// callback has run (with fQuit set it only marks the wait orphaned).
	for (;;) {
		FenceWait* wait;
		{
			InterruptsSpinLocker _(fLock);
			wait = fArmed.Head();
		}
		if (wait == NULL)
			break;
		if (sSyncobj->remove_fence_callback(wait->fence, &wait->callback)) {
			InterruptsSpinLocker _(fLock);
			fArmed.Remove(wait);
		} else {
			for (;;) {
				{
					InterruptsSpinLocker _(fLock);
					if (wait->state != FenceWait::kArmed)
						break;
				}
				snooze(100);
			}
		}
		sSyncobj->release_fence(wait->fence);
		delete wait;
	}

	// As nvidia-drm: unregister the pending callback, so NVKMS frees its
	// record, then free the surface, which idles RM's callbacks. After
	// that no callback can reach this context.
	if (fCallback != NULL) {
		sKapi.unregisterSemaphoreSurfaceCallback(fDevice->device, fSurface,
			fIndex, fCallbackValue, fCallback);
	}
	// What the GPU finished before the end still signals as done.
	NvU64 value = Value();
	sKapi.freeSemaphoreSurface(fDevice->device, fSurface);

	FenceQueueEntry* done = NULL;
	FenceQueueEntry* rest = NULL;
	fQueue.Collect(value, 0, &done, &rest);
	Signal(done, B_OK);
	Signal(fQueue.TakeAll(), B_CANCELED);
	FreeWaits(fReady);

	delete_sem(fWake);
	delete this;
}


status_t
FenceContext::CreateFence(NvU64 waitValue, uint32 timeoutMs,
	syncobj_fence** _fence)
{
	if (timeoutMs == 0 || timeoutMs > NV_HAIKU_KMS_FENCE_MAX_TIMEOUT_MS)
		timeoutMs = NV_HAIKU_KMS_FENCE_MAX_TIMEOUT_MS;

	auto entry = (FenceQueueEntry*)malloc(sizeof(FenceQueueEntry));
	if (entry == NULL)
		return B_NO_MEMORY;
	syncobj_fence* fence = sSyncobj->create_fence(kDriverName, kTimelineName);
	if (fence == NULL) {
		free(entry);
		return B_NO_MEMORY;
	}
	// One reference for the caller, one for the queue.
	sSyncobj->acquire_fence(fence);
	entry->next = NULL;
	entry->waitValue = waitValue;
	entry->deadline = system_time() + (bigtime_t)timeoutMs * 1000;
	entry->fence = fence;
	{
		InterruptsSpinLocker _(fLock);
		fQueue.Insert(entry);
	}
	release_sem(fWake);

	*_fence = fence;
	return B_OK;
}


status_t
FenceContext::AddWait(syncobj_fence* fence, NvU64 preValue, NvU64 postValue)
{
	FenceWait* wait = new(std::nothrow) FenceWait;
	if (wait == NULL) {
		sSyncobj->release_fence(fence);
		return B_NO_MEMORY;
	}
	wait->context = this;
	wait->fence = fence;
	wait->preValue = preValue;
	wait->postValue = postValue;
	wait->state = FenceWait::kArmed;

	// Listed first: the callback may run on another CPU at once.
	{
		InterruptsSpinLocker _(fLock);
		fArmed.Add(wait);
	}
	status_t status = sSyncobj->add_fence_callback(fence, &wait->callback,
		&WaitCallback, wait);
	if (status == B_OK)
		return B_OK;

	InterruptsSpinLocker locker(fLock);
	fArmed.Remove(wait);
	if (status == B_NOT_ALLOWED) {
		// Signalled already.
		wait->state = FenceWait::kReady;
		fReady.Add(wait);
		locker.Unlock();
		release_sem(fWake);
		return B_OK;
	}
	locker.Unlock();
	sSyncobj->release_fence(fence);
	delete wait;
	return status;
}


status_t
FenceContext::ThreadEntry(void* self)
{
	((FenceContext*)self)->Run();
	return B_OK;
}


// KAPI's callback: maybe interrupt context, maybe RM's locks held.
void
FenceContext::SemaphoreCallback(void* self)
{
	release_sem_etc(((FenceContext*)self)->fWake, 1, B_DO_NOT_RESCHEDULE);
}


// The syncobj module's callback: its lock is held; must not block.
void
FenceContext::WaitCallback(syncobj_fence*, syncobj_fence_callback* callback)
{
	FenceWait* wait = (FenceWait*)callback->data;
	FenceContext* context = wait->context;

	InterruptsSpinLocker _(context->fLock);
	context->fArmed.Remove(wait);
	if (context->fQuit) {
		// Destroy() is waiting for this, and frees the wait.
		wait->state = FenceWait::kOrphaned;
		return;
	}
	wait->state = FenceWait::kReady;
	context->fReady.Add(wait);
	release_sem_etc(context->fWake, 1, B_DO_NOT_RESCHEDULE);
}


void
FenceContext::Run()
{
	bigtime_t deadline = B_INFINITE_TIMEOUT;
	for (;;) {
		if (deadline == B_INFINITE_TIMEOUT)
			acquire_sem(fWake);
		else
			acquire_sem_etc(fWake, 1, B_ABSOLUTE_TIMEOUT, deadline);
		{
			InterruptsSpinLocker _(fLock);
			if (fQuit)
				return;
		}
		deadline = Process();
	}
}


// Signals what is done or timed out, carries out ready waits and keeps one
// semaphore callback registered for the lowest pending value. Returns when
// to look again without a wakeup.
bigtime_t
FenceContext::Process()
{
	for (;;) {
		NvU64 value = Value();
		// A callback for a value the slot has reached has fired or is about
		// to; KAPI frees it after calling it, so it must not be
		// unregistered. A later wakeup from it is harmless.
		if (fCallback != NULL && value >= fCallbackValue)
			fCallback = NULL;

		FenceQueueEntry* done = NULL;
		FenceQueueEntry* timedOut = NULL;
		DoublyLinkedList<FenceWait> ready;
		NvU64 next;
		int64_t deadline;
		{
			InterruptsSpinLocker _(fLock);
			fQueue.Collect(value, system_time(), &done, &timedOut);
			ready.TakeFrom(&fReady);
			next = fQueue.NextWaitValue();
			deadline = fQueue.NextDeadline();
		}

		Signal(done, B_OK);
		if (timedOut != NULL && !fTimeoutLogged) {
			fTimeoutLogged = true;
			FENCE_TRACE("fence for value %" B_PRIu64 " timed out at %"
				B_PRIu64 " (slot %" B_PRIu64 "); later timeouts of this "
				"context are not logged\n", (uint64)timedOut->waitValue,
				(uint64)value, (uint64)fIndex);
		}
		Signal(timedOut, B_TIMED_OUT);

		// As nvidia-drm's FENCE_WAIT work: KAPI sets the value at once if
		// the slot is already there.
		while (FenceWait* wait = ready.RemoveHead()) {
			NvKmsKapiRegisterWaiterResult result
				= sKapi.registerSemaphoreSurfaceCallback(fDevice->device,
					fSurface, NULL, NULL, fIndex, wait->preValue,
					wait->postValue, NULL);
			if (result != NVKMS_KAPI_REG_WAITER_SUCCESS) {
				FENCE_TRACE("could not set slot %" B_PRIu64 " to %" B_PRIu64
					" after %" B_PRIu64 "\n", (uint64)fIndex,
					(uint64)wait->postValue, (uint64)wait->preValue);
			}
			sSyncobj->release_fence(wait->fence);
			delete wait;
		}

		bigtime_t wakeup = deadline == FenceQueue::kNoDeadline
			? B_INFINITE_TIMEOUT : (bigtime_t)deadline;
		if (next == 0)
			return wakeup;

		if (fCallback != NULL && fCallbackValue != next) {
			// A lower value came in, or the registered one timed out.
			// False means it is running: it frees itself.
			sKapi.unregisterSemaphoreSurfaceCallback(fDevice->device,
				fSurface, fIndex, fCallbackValue, fCallback);
			fCallback = NULL;
		}
		if (fCallback != NULL)
			return wakeup;

		struct NvKmsKapiSemaphoreSurfaceCallback* callback = NULL;
		NvKmsKapiRegisterWaiterResult result
			= sKapi.registerSemaphoreSurfaceCallback(fDevice->device,
				fSurface, &SemaphoreCallback, this, fIndex, next, 0,
				&callback);
		if (result == NVKMS_KAPI_REG_WAITER_SUCCESS) {
			fCallback = callback;
			fCallbackValue = next;
			return wakeup;
		}
		if (result == NVKMS_KAPI_REG_WAITER_ALREADY_SIGNALLED)
			continue;

		// The timeout still bounds the wait; meanwhile, try again soon.
		if (!fRetryLogged) {
			fRetryLogged = true;
			FENCE_TRACE("could not register a callback for %" B_PRIu64
				" on slot %" B_PRIu64 "; retrying\n", (uint64)next,
				(uint64)fIndex);
		}
		bigtime_t retry = system_time() + kRetryDelay;
		return wakeup == B_INFINITE_TIMEOUT || retry < wakeup ? retry : wakeup;
	}
}


NvU64
FenceContext::Value() const
{
	return semaphore_surface_value(fSlot, fMaxSubmitted);
}


void
FenceContext::Signal(FenceQueueEntry* entries, status_t status)
{
	while (entries != NULL) {
		FenceQueueEntry* entry = entries;
		entries = entry->next;
		auto fence = (syncobj_fence*)entry->fence;
		sSyncobj->signal_fence(fence, status);
		sSyncobj->release_fence(fence);
		free(entry);
	}
}


void
FenceContext::FreeWaits(DoublyLinkedList<FenceWait>& waits)
{
	while (FenceWait* wait = waits.RemoveHead()) {
		sSyncobj->release_fence(wait->fence);
		delete wait;
	}
}


// #pragma mark - NvHaikuKmsFences


template<typename T>
static status_t
copy_in(T& out, const void* data)
{
	if (!IS_USER_ADDRESS(data))
		return B_BAD_ADDRESS;
	return user_memcpy(&out, data, sizeof(T)) == B_OK ? B_OK : B_BAD_ADDRESS;
}


template<typename T>
static status_t
copy_out(void* data, const T& in)
{
	return user_memcpy(data, &in, sizeof(T)) == B_OK ? B_OK : B_BAD_ADDRESS;
}


NvHaikuKmsFences::~NvHaikuKmsFences()
{
	// The free hook: no op can be running on this descriptor.
	while (FenceContext* context = fContexts.RemoveHead())
		context->Destroy();
	if (fSyncobjFile != NULL)
		sSyncobj->close_file(fSyncobjFile);
	mutex_destroy(&fLock);
}


status_t
NvHaikuKmsFences::Control(uint32 op, void* data, size_t len)
{
	if (sSyncobj == NULL) {
		if (op >= NV_HAIKU_KMS_GET_FENCE_CAPS && op <= NV_HAIKU_KMS_FENCE_WAIT)
			return B_NOT_SUPPORTED;
		return B_DEV_INVALID_IOCTL;
	}

	// DRM_IOCTL_SYNCOBJ_* carry their size in op (Linux's encoding), far
	// above NV_HAIKU_KMS_BASE + NVKMS_IOCTL_*.
	if (sSyncobj->is_syncobj_ioctl(op)) {
		syncobj_file* file;
		MutexLocker _(&fLock);
		status_t status = SyncobjFile(&file);
		if (status != B_OK)
			return status;
		_.Unlock();
		return sSyncobj->ioctl(file, op, data, len);
	}

	switch (op) {
		case NV_HAIKU_KMS_GET_FENCE_CAPS:
			return GetCaps(data);
		case NV_HAIKU_KMS_FENCE_CTX_CREATE:
			return CreateContext(data);
		case NV_HAIKU_KMS_FENCE_CTX_DESTROY:
			return DestroyContext(data);
		case NV_HAIKU_KMS_FENCE_CREATE:
			return CreateFence(data);
		case NV_HAIKU_KMS_FENCE_ATTACH:
			return AttachFence(data);
		case NV_HAIKU_KMS_FENCE_WAIT:
			return Wait(data);
	}
	return B_DEV_INVALID_IOCTL;
}


// fLock held. Made on first use, as on the RM device.
status_t
NvHaikuKmsFences::SyncobjFile(syncobj_file** _file)
{
	if (fSyncobjFile == NULL) {
		status_t status = sSyncobj->open_file(&fSyncobjFile);
		if (status != B_OK) {
			fSyncobjFile = NULL;
			return status;
		}
	}
	*_file = fSyncobjFile;
	return B_OK;
}


// fLock held.
FenceContext*
NvHaikuKmsFences::Lookup(uint32 handle)
{
	for (FenceContext* context = fContexts.First(); context != NULL;
			context = fContexts.GetNext(context)) {
		if (context->Handle() == handle)
			return context;
	}
	return NULL;
}


status_t
NvHaikuKmsFences::GetCaps(void* data)
{
	nv_haiku_kms_fence_caps caps;
	status_t status = copy_in(caps, data);
	if (status != B_OK)
		return status;

	FenceDevice* device;
	status = get_fence_device(caps.gpuId, &device);
	if (status != B_OK)
		return status;
	caps.supported = device->stride != 0 ? 1 : 0;
	caps.stride = device->stride;
	caps.maxSubmittedOffset = device->maxSubmittedOffset;
	return copy_out(data, caps);
}


status_t
NvHaikuKmsFences::CreateContext(void* data)
{
	nv_haiku_kms_fence_ctx_create params;
	status_t status = copy_in(params, data);
	if (status != B_OK)
		return status;

	FenceDevice* device;
	status = get_fence_device(params.gpuId, &device);
	if (status != B_OK)
		return status;

	FenceContext* context;
	status = FenceContext::Create(device, params.index, params.nvkmsParams,
		params.nvkmsParamsSize, &context);
	if (status != B_OK)
		return status;

	MutexLocker _(&fLock);
	uint32 handle = fNextHandle++;
	if (handle == 0)
		handle = fNextHandle++;
	context->SetHandle(handle);
	params.handle = handle;
	status = copy_out(data, params);
	if (status != B_OK) {
		_.Unlock();
		context->Destroy();
		return status;
	}
	fContexts.Add(context);
	return B_OK;
}


status_t
NvHaikuKmsFences::DestroyContext(void* data)
{
	nv_haiku_kms_fence_ctx_destroy params;
	status_t status = copy_in(params, data);
	if (status != B_OK)
		return status;

	MutexLocker _(&fLock);
	FenceContext* context = Lookup(params.handle);
	if (context == NULL)
		return B_BAD_VALUE;
	fContexts.Remove(context);
	// Still under fLock: no other op of this descriptor can hold it.
	context->Destroy();
	return B_OK;
}


status_t
NvHaikuKmsFences::CreateFence(void* data)
{
	nv_haiku_kms_fence_create params;
	status_t status = copy_in(params, data);
	if (status != B_OK)
		return status;

	MutexLocker _(&fLock);
	FenceContext* context = Lookup(params.context);
	if (context == NULL)
		return B_BAD_VALUE;
	syncobj_fence* fence;
	status = context->CreateFence(params.waitValue, params.timeoutMs, &fence);
	if (status != B_OK)
		return status;
	_.Unlock();

	int fd = sSyncobj->create_sync_file(fence, kTimelineName, true);
	sSyncobj->release_fence(fence);
	if (fd < 0)
		return fd;
	params.fd = fd;
	// Like a failed DRM ioctl's, a descriptor already made stays open if
	// the copy back fails; the program cannot know it, as on Linux.
	return copy_out(data, params);
}


status_t
NvHaikuKmsFences::AttachFence(void* data)
{
	nv_haiku_kms_fence_attach params;
	status_t status = copy_in(params, data);
	if (status != B_OK)
		return status;

	MutexLocker _(&fLock);
	FenceContext* context = Lookup(params.context);
	if (context == NULL)
		return B_BAD_VALUE;
	syncobj_file* file;
	status = SyncobjFile(&file);
	if (status != B_OK)
		return status;
	syncobj_fence* fence;
	status = context->CreateFence(params.waitValue, params.timeoutMs, &fence);
	if (status != B_OK)
		return status;
	_.Unlock();

	// A bad handle leaves the fence only in the context's queue, where it
	// signals and goes away like any other.
	status = sSyncobj->replace_fence(file, params.syncobj, params.point, fence);
	sSyncobj->release_fence(fence);
	return status;
}


status_t
NvHaikuKmsFences::Wait(void* data)
{
	nv_haiku_kms_fence_wait params;
	status_t status = copy_in(params, data);
	if (status != B_OK)
		return status;
	if (params.postWaitValue == 0)
		return B_BAD_VALUE;

	MutexLocker _(&fLock);
	FenceContext* context = Lookup(params.context);
	if (context == NULL)
		return B_BAD_VALUE;

	syncobj_fence* fence;
	if (params.fd >= 0) {
		status = sSyncobj->get_sync_file_fence(params.fd, &fence);
	} else {
		syncobj_file* file;
		status = SyncobjFile(&file);
		if (status == B_OK) {
			// No fence for the point yet is an error, as for nvidia-drm's
			// drm_syncobj_find_fence() without WAIT_FOR_SUBMIT.
			status = sSyncobj->find_fence(file, params.syncobj, params.point,
				0, 0, &fence);
		}
	}
	if (status != B_OK)
		return status;

	return context->AddWait(fence, params.preWaitValue, params.postWaitValue);
}
