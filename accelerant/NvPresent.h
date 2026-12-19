#pragma once

/*
 * The driver half of GPU presentation (headers/GpuPresent.h, proposal R-1 in
 * docs/RENGA-REQUESTS.md) on top of NVKMS.
 *
 * Buffers come from a client (a Vulkan WSI) as RM memory exported to a file
 * descriptor, the form NVK's vkGetMemoryFdKHR produces. They are registered
 * with NVKMS as surfaces and flipped onto a head's layers. Flip completion is
 * reported through NVKMS completion notifiers with "awaken", which makes
 * NVKMS queue NVKMS_EVENT_TYPE_FLIP_OCCURRED on this client's event queue;
 * the queue is readable on the modeset device's descriptor, which Quasar's
 * kernel side already supports select() on (KmsDevice.cpp).
 *
 * Vblank events use NVKMS_IOCTL_NOTIFY_VBLANK, which is one-shot and signals
 * a separate "unicast event" open of the modeset device; that descriptor
 * stays readable after it fires. Each request therefore gets its own
 * descriptor, closed once seen.
 *
 * A helper thread waits on the modeset descriptor and the pending vblank
 * descriptors, turns what it sees into gpu_present_events, and signals one
 * eventfd. event_fd() returns that eventfd, so app_server
 * waits on a single descriptor for both kinds of event, in epoll with its
 * other sources.
 */

#include <map>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>
#include <atomic>

#include <NvRmApi.h>
#include <NvRmDevice.h>
#include <NvKmsApi.h>
#include <NvKmsDevice.h>
#include <NvKmsSurface.h>

#include <add-ons/graphics/GpuPresent.h>

#include "VblankSequence.h"


// GpuPresent version 2 (Renga's GPU item step 1): release and discard
// events, mailbox flips, device lost. Built against a version 1 header,
// none of it exists and the table says version 1.
#if B_GPU_PRESENT_VERSION >= 2
#define NV_PRESENT_V2 1
// Sync object points in flips (B_GPU_PRESENT_SYNCOBJ), through Renga's
// syncobj module on /dev/syncobj.
#if __has_include(<drm/drm_syncobj.h>)
#define NV_PRESENT_SYNCOBJ 1
#endif
#endif


class NvPresent {
public:
	// What the presenter needs from the accelerant. scanoutMemory returns
	// the RM handle and size of the memory shown on a head's primary layer,
	// or 0 when none is.
	struct Context {
		NvRmDevice *rmDev;
		NvKmsApi *kms;
		NvKmsDevice *kmsDev;
		NvKmsDispHandle disp;
		NvU32 headCount;
		// head: a hardware head.
		NvHandle (*scanoutMemory)(NvU32 head, gpu_buffer_desc *desc);
		// The NVKMS surface of the frame buffer app_server draws into on a
		// hardware head, and its size; 0 when the head has none.
		// disable_plane() of the main layer flips back to it.
		NvKmsSurfaceHandle (*frameBufferSurface)(NvU32 head, uint32 *width,
			uint32 *height);
		// <GpuPresent.h>'s head arguments are display outputs (MultiHead.h
		// numbering); NVKMS's are hardware heads. ~0u: no such output, or
		// it is off / the head drives no output.
		uint32 (*hwHeadOf)(uint32 output);
		uint32 (*outputOf)(uint32 hwHead);
		// NVKMS reported a display change (hot-plug, EDID). Called from the
		// event thread with NvPresent's lock held: it must only signal.
		void (*hotplug)();
	};

	// For the hook table: hardware head of an output, ~0u if none.
	uint32 HwHeadOf(uint32 output) const {return fContext.hwHeadOf(output);}

	explicit NvPresent(const Context &context);
	~NvPresent();

	NvPresent(const NvPresent &) = delete;
	NvPresent &operator=(const NvPresent &) = delete;

	static const gpu_present_hooks *Hooks();
	static void SetInstance(NvPresent *present);

	status_t GetCaps(uint32 head, gpu_present_caps *caps);
	status_t ImportBuffer(const gpu_buffer_desc *desc, uint32 *_id);
	status_t ReleaseBuffer(uint32 id);
	status_t Flip(uint32 head, uint32 plane, uint32 id,
		const gpu_flip_params *params);
	status_t DisablePlane(uint32 head, uint32 plane);
	status_t RequestVblank(uint32 head, bool repeat);
	int32 EventFd();
	status_t NextEvent(gpu_present_event *event);
	status_t ExportScanout(uint32 head, gpu_buffer_desc *desc);

private:
	struct Buffer {
		NvKmsSurface surface;
		gpu_buffer_desc desc;
		uint32 useCount = 0;	// flips that may still show it
		bool released = false;
		// Semaphore memory (desc.format B_NO_COLOR_SPACE): registered with
		// NVKMS as NISO memory for the display engine to read and write, and
		// never scanned out. size is its usable length in bytes.
		bool semaphore = false;
		uint64 size = 0;
	};

	// A flip's release point: signalled when its buffer is released or the
	// flip is discarded. handle 0: none.
	struct ReleasePoint {
		uint32 handle = 0;	// on fSyncobjFd
		uint64 point = 0;	// 0: the binary fence
	};

	struct PlaneState {
		uint32 shown = 0;		// buffer id on screen, 0 = none
		uint32 pending = 0;		// buffer id of a flip not yet complete
		uint64 pendingUserData = 0;
		uint32 nextNotifier = 0;
		// A flip waiting for its wait_fd: pending is set, the flip is not
		// yet submitted to NVKMS. waitFd is our duplicate of the caller's
		// descriptor, closed by the helper thread or DisablePlane().
		int waitFd = -1;
		gpu_flip_params waitParams {};
		// Semaphore buffers (acquire, release) of the pending and of the
		// shown flip, kept alive while the display may use them: the
		// release semaphore is written when the shown buffer is replaced,
		// so it lives until the flip after it completes. 0 = none.
		uint32 pendingSemaphores[2] = {};
		uint32 shownSemaphores[2] = {};
		uint64 shownUserData = 0;	// of the flip that showed shown
		ReleasePoint pendingRelease;
		ReleasePoint shownRelease;
		ReleasePoint nextRelease;
		// Version 2 mailbox: a flip waiting behind one NVKMS already has.
		// A later mailbox flip replaces it (B_GPU_EVENT_DISCARDED); it
		// becomes pending when the pending flip completes. next = 0: none.
		uint32 next = 0;
		uint64 nextUserData = 0;
		gpu_flip_params nextParams {};
		int nextWaitFd = -1;		// our duplicate of its wait_fd
		uint32 nextSemaphores[2] = {};
	};

	void SetUpNotifiers();
	void EventThread();
	void DrainKmsEvents();	// fLock held
	void Signal();
	void Wake();
	uint32 NotifierOffsetInWords(uint32 head, uint32 plane, uint32 index) const;
	bool NotifierDone(uint32 head, uint32 plane, uint32 index) const;
	void ResetNotifier(uint32 head, uint32 plane, uint32 index);
	void DropBufferUse(uint32 id);
	PlaneState *Plane(uint32 head, uint32 plane);
	status_t SubmitFlip(uint32 head, uint32 plane, NvKmsSurfaceHandle surface,
		const gpu_flip_params *params, bool withNotifier, uint32 notifier);
	status_t StartFlip(uint32 head, uint32 plane, PlaneState &state,
		const gpu_flip_params &params);	// fLock held
	void CompleteFlipNow(uint32 head, uint32 plane, PlaneState &state,
		uint64 userData);	// fLock held
	status_t ImportSemaphoreBuffer(const gpu_buffer_desc *desc, uint32 *_id);
	status_t CheckSemaphore(const gpu_semaphore &semaphore) const;	// fLock held
	void TakeSemaphores(uint32 (&ids)[2], const gpu_flip_params &params);
	void DropSemaphores(uint32 (&ids)[2]);			// fLock held
	void PromoteFlip(uint32 head, uint32 plane, PlaneState &state);
		// fLock held
	void PushBufferEvent(uint32 type, uint32 head, uint32 plane,
		uint32 buffer, uint64 userData);			// fLock held
	void DiscardPending(uint32 head, uint32 plane, PlaneState &state);
	void DiscardNext(uint32 head, uint32 plane, PlaneState &state);
	void StartNext(uint32 head, uint32 plane, PlaneState &state);
	void DeviceLost(status_t error);				// fLock held
	status_t AcquireFd(int syncobj, uint64 point, int *_fd);	// fLock held
	status_t TakeRelease(int syncobj, uint64 point, ReleasePoint &release);
	void SignalRelease(ReleasePoint &release);		// fLock held
	uint64 Sequence(uint32 head);					// fLock held
	status_t ArmVblank(uint32 head, bool repeat);	// fLock held

	Context fContext;
	std::mutex fLock;

	std::map<uint32, Buffer> fBuffers;
	uint32 fNextId = 1;
	std::map<std::pair<uint32, uint32>, PlaneState> fPlanes;
	std::deque<gpu_present_event> fEvents;

	// Completion notifiers: NVKMS writes flip completion into a small NISO
	// surface; slot layout as in NVIDIA's nvkms-kapi-notifiers.
	NvRmObject fNotifierMemory;
	NvRmMemoryMapping fNotifierMapping;
	NvKmsSurface fNotifierSurface;
	enum NvKmsNIsoFormat fNotifierFormat {};
	bool fHaveNotifiers = false;
	bool fEventsDeclared = false;
	bool fDeviceLost = false;	// fLock; every flip fails from then on
	int fSyncobjFd = -1;		// /dev/syncobj, -1 when it isn't there

	// Event delivery.
	int fSignalFd = -1;		// eventfd returned by event_fd()
	int fWakeFd = -1;		// eventfd that wakes the helper thread
	struct PendingVblank {
		int fd;
		uint32 head;
		bool repeating;	// NVKMS keeps notifying fd at every vblank
	};
	std::vector<PendingVblank> fPendingVblanks;	// fLock
	std::vector<bool> fRepeatVblank;	// per head, fLock

	// The events' sequence: the head's vblank counter in RM
	// (NV0073_CTRL_CMD_SYSTEM_GET_VBLANK_COUNTER on an NV04_DISPLAY_COMMON
	// object of our own), widened to 64 bits and repaired across idle
	// stretches (VblankSequence.h). Without the object, events carry 0, as
	// before.
	NvRmObject fDispCommon;
	bool fHaveDispCommon = false;
	std::vector<VblankSequence> fSequence;	// per head, fLock
	std::thread fThread;
	std::atomic<bool> fQuit {false};
};
