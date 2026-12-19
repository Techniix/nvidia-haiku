/*
 * GPU presentation on NVKMS; see NvPresent.h and headers/GpuPresent.h.
 *
 * Status: written against nvkms-api.h and NVIDIA's own NVKMS client
 * (src/nvidia-modeset/kapi, the code nvidia-drm uses on Linux), syntax-
 * checked for Haiku, not run. The parts that only the hardware can confirm
 * are marked "UNVERIFIED".
 */

#include "NvPresent.h"

#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/eventfd.h>	// libroot since Renga 0b53eaf9

#include <ErrorUtils.h>

#include "NvUtils.h"

extern "C" {
#include "nvkms-sync.h"
}
#include "nvkms-haiku.h"	// NVIDIA_MODESET_DEVICE_NAME
#ifdef NV_PRESENT_SYNCOBJ
#include <drm/drm_syncobj.h>	// Renga's syncobj module, Linux's layout
#endif
#include "class/cl0073.h"	// NV04_DISPLAY_COMMON
#include "ctrl/ctrl0073/ctrl0073system.h"	// GET_VBLANK_COUNTER


// Slots per layer, slot size and layout, as in NVIDIA's
// kapi/include/nvkms-kapi-notifiers.h: two notifiers per (head, layer), so
// the next flip never reuses the notifier of the flip still on screen.
static const uint32 kNotifiersPerLayer = 2;
static const uint32 kNotifierSize = 0x10;
static const uint32 kNotifierSurfaceSize = 0x1000;

static_assert(NVKMS_MAX_HEADS_PER_DISP * NVKMS_MAX_LAYERS_PER_HEAD
	* kNotifiersPerLayer * kNotifierSize <= kNotifierSurfaceSize,
	"notifier surface too small");

// DRM format modifiers for NVIDIA block-linear memory (drm_fourcc.h):
// vendor 0x03 in bits 56-63, 0x10 marks the 2D block-linear form, and the
// low four bits are log2 of the block height in GOBs.
static const uint64 kModVendorShift = 56;
static const uint64 kModVendorNvidia = 0x03;


static NvPresent *sPresent = nullptr;


static inline status_t ToStatus(const std::system_error &ex)
{
	if (ex.code().category() == std::generic_category())
		return ex.code().value();
	return B_ERROR;
}


NvPresent::NvPresent(const Context &context):
	fContext(context),
	fRepeatVblank(context.headCount, false),
	fSequence(context.headCount)
{
	try {
		fDispCommon = fContext.rmDev->Device().Alloc(NV04_DISPLAY_COMMON,
			nullptr);
		fHaveDispCommon = true;
	} catch (const std::system_error &ex) {
		// Events then carry sequence 0, as they did before.
		debug_printf("[!] NvPresent: no vblank counter (%s)\n", ex.what());
	}

	try {
		SetUpNotifiers();
	} catch (const std::system_error &ex) {
		// Flips still work without notifiers; only completion events are
		// lost, and Flip() refuses to queue a second flip while it cannot
		// tell the first has completed. Reported, not fatal.
		debug_printf("[!] NvPresent: no flip notifiers (%s)\n", ex.what());
		fHaveNotifiers = false;
	}

	NvKmsDeclareEventInterestParams params {};
	params.request.interestMask = (1U << NVKMS_EVENT_TYPE_FLIP_OCCURRED)
		| (1U << NVKMS_EVENT_TYPE_DPY_CHANGED)
		| (1U << NVKMS_EVENT_TYPE_DYNAMIC_DPY_CONNECTED)
		| (1U << NVKMS_EVENT_TYPE_DYNAMIC_DPY_DISCONNECTED);
	fEventsDeclared = fContext.kms->Control(NVKMS_IOCTL_DECLARE_EVENT_INTEREST,
		&params, sizeof(params)) >= 0;

#ifdef NV_PRESENT_SYNCOBJ
	// Flips' sync object points go through Renga's syncobj module. Without
	// it caps don't say B_GPU_PRESENT_SYNCOBJ.
	fSyncobjFd = open("/dev/syncobj", O_RDWR | O_CLOEXEC);
	if (fSyncobjFd < 0)
		debug_printf("[!] NvPresent: no /dev/syncobj (%s)\n", strerror(errno));
#endif

	fSignalFd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	fWakeFd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	if (fSignalFd < 0 || fWakeFd < 0) {
		debug_printf("[!] NvPresent: eventfd failed (%s); no event delivery\n",
			strerror(errno));
		return;
	}
	fThread = std::thread([this] { EventThread(); });
}


NvPresent::~NvPresent()
{
	if (sPresent == this)
		sPresent = nullptr;

	if (fThread.joinable()) {
		fQuit = true;
		Wake();
		fThread.join();
	}
	for (auto &it : fPlanes) {
		if (it.second.waitFd >= 0)
			close(it.second.waitFd);
		if (it.second.nextWaitFd >= 0)
			close(it.second.nextWaitFd);
	}
	for (const PendingVblank &pending : fPendingVblanks)
		close(pending.fd);
	if (fSignalFd >= 0)
		close(fSignalFd);
	if (fWakeFd >= 0)
		close(fWakeFd);
	// Closing it drops the handles of release points still held.
	if (fSyncobjFd >= 0)
		close(fSyncobjFd);

	// Surfaces unregister themselves (NvKmsSurface). Planes showing an
	// imported buffer are left as they are: the accelerant is going away,
	// and app_server sets a mode with its own framebuffer before it reuses
	// the display.
}


void
NvPresent::SetUpNotifiers()
{
	const NvKmsAllocDeviceReply &info = fContext.kmsDev->Info();

	// NVDisplay (Volta and newer) uses the four-word NVDisplay format; take
	// the newest format the device supports.
	static const NvKmsNIsoFormat kPreferred[] = {
		NVKMS_NISO_FORMAT_FOUR_WORD_NVDISPLAY,
		NVKMS_NISO_FORMAT_FOUR_WORD,
		NVKMS_NISO_FORMAT_LEGACY,
	};
	bool found = false;
	for (NvKmsNIsoFormat format : kPreferred) {
		if ((info.validNIsoFormatMask & (1 << format)) != 0) {
			fNotifierFormat = format;
			found = true;
			break;
		}
	}
	if (!found)
		RaiseErrno(ENOTSUP);

	NvU8 compressible = 0;
	nvKmsKapiAllocateVideoMemory(*fContext.rmDev, fNotifierMemory,
		NvKmsSurfaceMemoryLayoutPitch, kNotifierSurfaceSize,
		NVKMS_KAPI_ALLOCATION_TYPE_NOTIFIER, &compressible);

	fNotifierMapping = fContext.rmDev->MapMemory(fNotifierMemory.Get(), false,
		0, kNotifierSurfaceSize, 0);

	FileDesc memoryFd = fContext.rmDev->ExportObjectToFd(
		fContext.rmDev->Device().Get(), fNotifierMemory.Get());

	// Registered as NVIDIA's own client registers its notifier surface
	// (kapi/src/nvkms-kapi-notifiers.c, AllocateNisoSurface): one row of
	// I8 pixels, NISO.
	NvKmsRegisterSurfaceParams params {};
	params.request.deviceHandle = fContext.kmsDev->Get();
	params.request.useFd = true;
	params.request.planes[0].u.fd = memoryFd.Get();
	params.request.planes[0].pitch = kNotifierSurfaceSize;
	params.request.planes[0].rmObjectSizeInBytes = kNotifierSurfaceSize;
	params.request.widthInPixels = kNotifierSurfaceSize;
	params.request.heightInPixels = 1;
	params.request.layout = NvKmsSurfaceMemoryLayoutPitch;
	params.request.format = NvKmsSurfaceMemoryFormatI8;
	params.request.isoType = NVKMS_MEMORY_NISO;
	CheckErrno(fContext.kms->Control(NVKMS_IOCTL_REGISTER_SURFACE, &params,
		sizeof(params)));
	fNotifierSurface = NvKmsSurface(*fContext.kmsDev, params.reply.surfaceHandle);

	memset(fNotifierMapping.Address(), 0, kNotifierSurfaceSize);
	for (uint32 head = 0; head < fContext.headCount; head++) {
		for (uint32 layer = 0; layer < NVKMS_MAX_LAYERS_PER_HEAD; layer++) {
			for (uint32 i = 0; i < kNotifiersPerLayer; i++)
				ResetNotifier(head, layer, i);
		}
	}
	fHaveNotifiers = true;
}


static inline uint32
NotifierIndex(uint32 head, uint32 plane, uint32 index)
{
	return (head * NVKMS_MAX_LAYERS_PER_HEAD + plane) * kNotifiersPerLayer
		+ index;
}


uint32
NvPresent::NotifierOffsetInWords(uint32 head, uint32 plane, uint32 index) const
{
	return NotifierIndex(head, plane, index) * kNotifierSize / 4;
}


void
NvPresent::ResetNotifier(uint32 head, uint32 plane, uint32 index)
{
	nvKmsResetNotifier(fNotifierFormat, plane != NVKMS_MAIN_LAYER,
		NotifierIndex(head, plane, index), fNotifierMapping.Address());
}


bool
NvPresent::NotifierDone(uint32 head, uint32 plane, uint32 index) const
{
	nvKmsParsedNotifier parsed {};
	nvKmsParseNotifier(fNotifierFormat, plane != NVKMS_MAIN_LAYER,
		NotifierIndex(head, plane, index), fNotifierMapping.Address(), &parsed);
	return parsed.status == NVKMS_NOTIFIER_STATUS_FINISHED;
}


NvPresent::PlaneState *
NvPresent::Plane(uint32 head, uint32 plane)
{
	if (head >= fContext.headCount
		|| plane >= fContext.kmsDev->Info().numLayers[head])
		return nullptr;
	return &fPlanes[{head, plane}];
}


void
NvPresent::DropBufferUse(uint32 id)
{
	auto it = fBuffers.find(id);
	if (it == fBuffers.end())
		return;
	if (it->second.useCount > 0)
		it->second.useCount--;
	if (it->second.useCount == 0 && it->second.released)
		fBuffers.erase(it);
}


status_t
NvPresent::GetCaps(uint32 head, gpu_present_caps *caps)
{
	if (head >= fContext.headCount || caps == nullptr)
		return B_BAD_VALUE;

	const NvKmsAllocDeviceReply &info = fContext.kmsDev->Info();
	*caps = {};
	caps->planes_per_head = info.numLayers[head];
	caps->max_width = info.maxWidthInPixels;
	caps->max_height = info.maxHeightInPixels;
	// Scaling (and placing) layers other than the main one needs NVKMS
	// "window mode" (NVDisplay). Renga's header has no separate flag for
	// placing an overlay plane: a plane that takes a destination rectangle
	// is assumed to be placeable. VRR depends on the monitor and the mode;
	// the flag says the driver can ask for it.
	// UNVERIFIED on the RTX 5070: the layer count and window mode support.
	caps->flags = B_GPU_PRESENT_VRR | B_GPU_PRESENT_ASYNC_FLIP;
	// Semaphores are NISO surfaces in the same format as the completion
	// notifiers, so they are there whenever the notifiers are.
	if (fHaveNotifiers)
		caps->flags |= B_GPU_PRESENT_SEMAPHORES;
#ifdef NV_PRESENT_V2
	// Version 2: release and discard events and mailbox flips. Not
	// B_GPU_PRESENT_COPY: copy_buffer() needs R-26 or R-5.
	caps->flags |= B_GPU_PRESENT_RELEASE_EVENTS;
#endif
#ifdef NV_PRESENT_SYNCOBJ
	if (fSyncobjFd >= 0)
		caps->flags |= B_GPU_PRESENT_SYNCOBJ;
#endif
	for (uint32 layer = 1; layer < caps->planes_per_head; layer++) {
		if (info.layerCaps[layer].supportsWindowMode) {
			caps->flags |= B_GPU_PRESENT_SCALING;
			break;
		}
	}
	return B_OK;
}


status_t
NvPresent::ImportBuffer(const gpu_buffer_desc *desc, uint32 *_id)
{
#ifdef NV_PRESENT_V2
	// An area (app_server's own buffers, Renga GPU item step 3b): RM can
	// scan out system memory only once it can pin the pages (R-5), so
	// these are composited. B_NOT_SUPPORTED, as the reference table says.
	if (desc != nullptr && desc->handle_type == B_GPU_BUFFER_AREA)
		return B_NOT_SUPPORTED;
#endif
	if (desc == nullptr || _id == nullptr
		|| desc->handle_type != B_GPU_BUFFER_FD || desc->handle < 0
		|| desc->width == 0 || desc->height == 0
		|| desc->width > 0xffff || desc->height > 0xffff)
		return B_BAD_VALUE;
	{
		std::lock_guard<std::mutex> lock(fLock);
		if (fDeviceLost)
			return B_DEV_NOT_READY;
	}
	if (desc->format == B_NO_COLOR_SPACE)
		return ImportSemaphoreBuffer(desc, _id);

	NvKmsSurfaceMemoryFormat format;
	switch (desc->format) {
		case B_RGB32:  format = NvKmsSurfaceMemoryFormatX8R8G8B8; break;
		case B_RGBA32: format = NvKmsSurfaceMemoryFormatA8R8G8B8; break;
		default: return B_BAD_VALUE;
	}

	NvKmsRegisterSurfaceParams params {};
	params.request.deviceHandle = fContext.kmsDev->Get();
	// The descriptor is an nvidiactl descriptor carrying an exported RM
	// object (NV0000_CTRL_CMD_OS_UNIX_EXPORT_OBJECT_TO_FD), which is what NVK
	// returns from vkGetMemoryFdKHR. NVKMS imports it in the kernel; the
	// accelerant's own framebuffer is registered the same way
	// (NvKmsBitmap.cpp).
	params.request.useFd = true;
	params.request.planes[0].u.fd = desc->handle;
	params.request.planes[0].offset = desc->offset;
	params.request.widthInPixels = desc->width;
	params.request.heightInPixels = desc->height;
	params.request.format = format;

	// gpu_buffer_desc has no size of the memory object (Renga dropped it
	// from the proposal). NVKMS needs one: it checks that the plane fits,
	// and uses it as the limit of the display's context DMA. Pass what the
	// layout needs. If the object is smaller than that, RM refuses the
	// context DMA and the import fails, so a bad descriptor can't make the
	// display read past the allocation.
	const uint64 bytesPerPixel = 4;
	uint64 pitchBytes;
	uint64 lines = desc->height;
	if (desc->modifier == 0) {
		// Linear.
		pitchBytes = desc->bytes_per_row;
		if (pitchBytes == 0 || pitchBytes % 256 != 0)
			return B_BAD_VALUE;	// NVKMS requires a 256-byte aligned pitch
		params.request.layout = NvKmsSurfaceMemoryLayoutPitch;
		params.request.planes[0].pitch = pitchBytes;
	} else if ((desc->modifier >> kModVendorShift) == kModVendorNvidia
		&& (desc->modifier & 0x10) != 0) {
		// Block-linear. NVKMS wants the pitch in 64-byte GOB columns.
		// Renga's header says bytes_per_row is 0 for non-linear buffers; then
		// the pitch is the width in bytes rounded up to whole GOBs, which is
		// how NVK lays out a single-sample 2D image with one GOB per block
		// in X. A non-zero value is taken as the pitch in bytes.
		// UNVERIFIED: NVK's pitch for every image it may export.
		const uint32 log2GobsY = (uint32)(desc->modifier & 0xf);
		pitchBytes = desc->bytes_per_row != 0 ? desc->bytes_per_row
			: (desc->width * bytesPerPixel + 63) / 64 * 64;
		if (pitchBytes % 64 != 0)
			return B_BAD_VALUE;
		params.request.layout = NvKmsSurfaceMemoryLayoutBlockLinear;
		params.request.log2GobsPerBlockY = log2GobsY;
		params.request.planes[0].pitch = pitchBytes / 64;
		// The last row of blocks is whole even when the image ends inside
		// it: a block is 8 << log2GobsY lines of GOBs.
		const uint64 blockLines = 8ull << log2GobsY;
		lines = (lines + blockLines - 1) / blockLines * blockLines;
	} else {
		return B_BAD_VALUE;
	}
	if (desc->width * bytesPerPixel > pitchBytes)
		return B_BAD_VALUE;
	params.request.planes[0].rmObjectSizeInBytes = desc->offset
		+ lines * pitchBytes;

	std::lock_guard<std::mutex> lock(fLock);
	if (fContext.kms->Control(NVKMS_IOCTL_REGISTER_SURFACE, &params,
			sizeof(params)) < 0)
		return B_ERROR;

	uint32 id = fNextId++;
	if (fNextId == 0)
		fNextId = 1;
	Buffer &buffer = fBuffers[id];
	buffer.surface = NvKmsSurface(*fContext.kmsDev, params.reply.surfaceHandle);
	buffer.desc = *desc;
	buffer.desc.handle = -1;	// not kept: the caller owns it
	*_id = id;
	return B_OK;
}


// Memory for flip semaphores (R-1 amendment): a buffer described with
// format B_NO_COLOR_SPACE is plain memory, width bytes per row, height
// rows, at offset in the object; bytes_per_row 0 means width. It is
// registered as NISO memory (8-bit "pixels", pitch layout), the kind NVKMS
// requires for anything the display engine reads or writes besides images,
// as the completion notifiers are. Such a buffer can only be named in
// gpu_flip_params::acquire and ::release, never flipped.
status_t
NvPresent::ImportSemaphoreBuffer(const gpu_buffer_desc *desc, uint32 *_id)
{
	if (!fHaveNotifiers)
		return B_NOT_SUPPORTED;	// no NISO format; caps say no semaphores
	if (desc->modifier != 0)
		return B_BAD_VALUE;
	const uint64 rowBytes = desc->bytes_per_row != 0
		? desc->bytes_per_row : desc->width;
	if (rowBytes < desc->width)
		return B_BAD_VALUE;
	// NVKMS wants a pitch of whole 256-byte units, as for images; the
	// object must be at least that big, or RM refuses the context DMA.
	const uint64 pitch = (rowBytes + 255) / 256 * 256;

	NvKmsRegisterSurfaceParams params {};
	params.request.deviceHandle = fContext.kmsDev->Get();
	params.request.useFd = true;
	params.request.planes[0].u.fd = desc->handle;
	params.request.planes[0].offset = desc->offset;
	params.request.planes[0].pitch = pitch;
	params.request.planes[0].rmObjectSizeInBytes = desc->offset
		+ pitch * desc->height;
	params.request.widthInPixels = desc->width;
	params.request.heightInPixels = desc->height;
	params.request.layout = NvKmsSurfaceMemoryLayoutPitch;
	params.request.format = NvKmsSurfaceMemoryFormatI8;
	params.request.isoType = NVKMS_MEMORY_NISO;

	std::lock_guard<std::mutex> lock(fLock);
	if (fContext.kms->Control(NVKMS_IOCTL_REGISTER_SURFACE, &params,
			sizeof(params)) < 0)
		return B_ERROR;

	uint32 id = fNextId++;
	if (fNextId == 0)
		fNextId = 1;
	Buffer &buffer = fBuffers[id];
	buffer.surface = NvKmsSurface(*fContext.kmsDev, params.reply.surfaceHandle);
	buffer.desc = *desc;
	buffer.desc.handle = -1;	// not kept: the caller owns it
	buffer.semaphore = true;
	buffer.size = (uint64)desc->width * desc->height;
	*_id = id;
	return B_OK;
}


// A semaphore NVKMS can use: a semaphore buffer of ours, the 16-byte slot
// inside it (NVKMS's four-word formats address semaphores in 32-bit words
// with a 16-bit index). fLock held.
status_t
NvPresent::CheckSemaphore(const gpu_semaphore &semaphore) const
{
	if (semaphore.buffer < 0)
		return B_OK;
	auto it = fBuffers.find((uint32)semaphore.buffer);
	if (it == fBuffers.end() || it->second.released || !it->second.semaphore)
		return B_BAD_VALUE;
	if (semaphore.offset % 16 != 0 || semaphore.offset / 4 > 0xffff
		|| (uint64)semaphore.offset + 16 > it->second.size)
		return B_BAD_VALUE;
	return B_OK;
}


// Keep a flip's semaphore buffers while the display may use them. fLock held.
void
NvPresent::TakeSemaphores(uint32 (&ids)[2], const gpu_flip_params &params)
{
	const gpu_semaphore *semaphores[2] = { &params.acquire, &params.release };
	for (int i = 0; i < 2; i++) {
		ids[i] = 0;
		if (semaphores[i]->buffer >= 0) {
			uint32 id = (uint32)semaphores[i]->buffer;
			fBuffers[id].useCount++;
			ids[i] = id;
		}
	}
}


void
NvPresent::DropSemaphores(uint32 (&ids)[2])
{
	for (uint32 &id : ids) {
		if (id != 0)
			DropBufferUse(id);
		id = 0;
	}
}


// The pending flip is on screen: its buffer and semaphores become the shown
// ones, and the previous ones are no longer read (version 2:
// B_GPU_EVENT_BUFFER_RELEASED). A mailbox flip waiting behind it goes next.
// The caller has queued the flip's B_GPU_EVENT_FLIP_COMPLETE. fLock held.
void
NvPresent::PromoteFlip(uint32 head, uint32 plane, PlaneState &state)
{
	if (state.shown != 0) {
#ifdef NV_PRESENT_V2
		if (state.shown != state.pending) {
			PushBufferEvent(B_GPU_EVENT_BUFFER_RELEASED, head, plane,
				state.shown, state.shownUserData);
		}
#endif
		DropBufferUse(state.shown);
	}
	// The earlier flip's release point: its buffer has left the screen, or
	// (the same buffer flipped again) is now the newer flip's to release.
	SignalRelease(state.shownRelease);
	state.shownRelease = state.pendingRelease;
	state.pendingRelease = {};
	state.shown = state.pending;
	state.shownUserData = state.pendingUserData;
	state.pending = 0;
	DropSemaphores(state.shownSemaphores);
	for (int i = 0; i < 2; i++) {
		state.shownSemaphores[i] = state.pendingSemaphores[i];
		state.pendingSemaphores[i] = 0;
	}
	StartNext(head, plane, state);
}


// An event about one buffer of a plane: version 2's BUFFER_RELEASED and
// DISCARDED. fLock held; the caller signals.
void
NvPresent::PushBufferEvent(uint32 type, uint32 head, uint32 plane,
	uint32 buffer, uint64 userData)
{
	gpu_present_event event {};
	event.type = type;
	event.head = fContext.outputOf(head);
	event.plane = plane;
	event.user_data = userData;
	event.time = system_time();
	event.sequence = Sequence(head);
#ifdef NV_PRESENT_V2
	event.buffer = buffer;
#else
	(void)buffer;
#endif
	fEvents.push_back(event);
}


// Drop the pending flip before it is shown: one still waiting for its
// wait_fd, or (DisablePlane) one NVKMS has. Version 2 reports it
// discarded; version 1 drops it silently, as before. fLock held.
void
NvPresent::DiscardPending(uint32 head, uint32 plane, PlaneState &state)
{
	if (state.pending == 0)
		return;
	if (state.waitFd >= 0) {
		// The helper thread may be polling it; it re-checks the plane under
		// fLock before using what it polled.
		close(state.waitFd);
		state.waitFd = -1;
		Wake();
	}
#ifdef NV_PRESENT_V2
	PushBufferEvent(B_GPU_EVENT_DISCARDED, head, plane, state.pending,
		state.pendingUserData);
#else
	(void)head;
	(void)plane;
#endif
	DropBufferUse(state.pending);
	state.pending = 0;
	DropSemaphores(state.pendingSemaphores);
	SignalRelease(state.pendingRelease);
}


// Drop the mailbox flip waiting behind the pending one. fLock held.
void
NvPresent::DiscardNext(uint32 head, uint32 plane, PlaneState &state)
{
	if (state.next == 0)
		return;
	if (state.nextWaitFd >= 0) {
		close(state.nextWaitFd);	// never polled: only waitFd is
		state.nextWaitFd = -1;
	}
#ifdef NV_PRESENT_V2
	PushBufferEvent(B_GPU_EVENT_DISCARDED, head, plane, state.next,
		state.nextUserData);
#else
	(void)head;
	(void)plane;
#endif
	DropBufferUse(state.next);
	state.next = 0;
	DropSemaphores(state.nextSemaphores);
	SignalRelease(state.nextRelease);
}


// The pending flip completed: the mailbox flip behind it becomes pending,
// waiting for its wait_fd in the helper thread or going to NVKMS now. One
// that NVKMS refuses is discarded. fLock held.
void
NvPresent::StartNext(uint32 head, uint32 plane, PlaneState &state)
{
	if (state.next == 0 || state.pending != 0)
		return;
	state.pending = state.next;
	state.pendingUserData = state.nextUserData;
	for (int i = 0; i < 2; i++) {
		state.pendingSemaphores[i] = state.nextSemaphores[i];
		state.nextSemaphores[i] = 0;
	}
	state.next = 0;
	state.pendingRelease = state.nextRelease;
	state.nextRelease = {};
	gpu_flip_params params = state.nextParams;
	if (state.nextWaitFd >= 0) {
		state.waitFd = state.nextWaitFd;
		state.nextWaitFd = -1;
		state.waitParams = params;
		Wake();
		return;
	}
	if (StartFlip(head, plane, state, params) != B_OK) {
		debug_printf("[!] NvPresent: mailbox flip on head %" B_PRIu32
			" plane %" B_PRIu32 " failed\n", head, plane);
		DiscardPending(head, plane, state);
	}
}


// The GPU is gone: every flip, pending or waiting, is discarded and every
// buffer id stops being valid (version 2: B_GPU_EVENT_DEVICE_LOST).
// UNVERIFIED on hardware: what Quasar's kernel reports on the modeset
// descriptor when RM loses the GPU. fLock held.
void
NvPresent::DeviceLost(status_t error)
{
	if (fDeviceLost)
		return;
	fDeviceLost = true;
	debug_printf("[!] NvPresent: device lost (%s)\n", strerror(error));
#ifdef NV_PRESENT_V2
	gpu_present_event event {};
	event.type = B_GPU_EVENT_DEVICE_LOST;
	event.time = system_time();
	event.error = error;
	fEvents.push_back(event);
#endif
	for (auto &it : fPlanes) {
		PlaneState &state = it.second;
		if (state.waitFd >= 0)
			close(state.waitFd);
		if (state.nextWaitFd >= 0)
			close(state.nextWaitFd);
		// Nothing will read these buffers again.
		SignalRelease(state.shownRelease);
		SignalRelease(state.pendingRelease);
		SignalRelease(state.nextRelease);
		state = PlaneState {};
	}
	// The buffers stay registered (unregistering them now would talk to a
	// device that is gone); none is in use any more, so release_buffer()
	// frees each, and the destructor the rest.
	for (auto &it : fBuffers)
		it.second.useCount = 0;
	if (fSignalFd >= 0)
		Signal();
}


// A descriptor readable once `point` of the sync object `syncobj` (a
// descriptor of the caller's) has signalled: an eventfd the syncobj module
// writes (DRM_IOCTL_SYNCOBJ_EVENTFD), which the flip then waits on like a
// wait_fd. Point 0 is the binary fence. A point without a fence yet is
// waited for until one is attached and signals, as on Linux. fLock held.
status_t
NvPresent::AcquireFd(int syncobj, uint64 point, int *_fd)
{
#ifdef NV_PRESENT_SYNCOBJ
	if (fSyncobjFd < 0)
		return B_NOT_SUPPORTED;
	drm_syncobj_handle handle {};
	handle.fd = syncobj;
	if (ioctl(fSyncobjFd, DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE, &handle,
			sizeof(handle)) != 0)
		return errno;
	int fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	status_t status = fd >= 0 ? B_OK : errno;
	if (status == B_OK) {
		drm_syncobj_eventfd wait {};
		wait.handle = handle.handle;
		wait.point = point;
		wait.fd = fd;
		if (ioctl(fSyncobjFd, DRM_IOCTL_SYNCOBJ_EVENTFD, &wait,
				sizeof(wait)) != 0) {
			status = errno;
			close(fd);
		}
	}
	// The registration holds the sync object, as on Linux (UNVERIFIED in
	// Renga's module: its test registers and destroys the same way).
	drm_syncobj_destroy destroy {};
	destroy.handle = handle.handle;
	ioctl(fSyncobjFd, DRM_IOCTL_SYNCOBJ_DESTROY, &destroy, sizeof(destroy));
	if (status == B_OK)
		*_fd = fd;
	return status;
#else
	(void)syncobj;
	(void)point;
	(void)_fd;
	return B_NOT_SUPPORTED;
#endif
}


// Keep a handle to a flip's release sync object until SignalRelease().
status_t
NvPresent::TakeRelease(int syncobj, uint64 point, ReleasePoint &release)
{
#ifdef NV_PRESENT_SYNCOBJ
	if (fSyncobjFd < 0)
		return B_NOT_SUPPORTED;
	drm_syncobj_handle handle {};
	handle.fd = syncobj;
	if (ioctl(fSyncobjFd, DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE, &handle,
			sizeof(handle)) != 0)
		return errno;
	release.handle = handle.handle;
	release.point = point;
	return B_OK;
#else
	(void)syncobj;
	(void)point;
	(void)release;
	return B_NOT_SUPPORTED;
#endif
}


// Signal a flip's release point (its buffer is no longer read, or the flip
// was never shown) and drop the handle. fLock held.
void
NvPresent::SignalRelease(ReleasePoint &release)
{
#ifdef NV_PRESENT_SYNCOBJ
	if (release.handle == 0)
		return;
	uint32_t handle = release.handle;
	uint64_t point = release.point;
	int result;
	if (point == 0) {
		drm_syncobj_array signal {};
		signal.handles = (uint64_t)(uintptr_t)&handle;
		signal.count_handles = 1;
		result = ioctl(fSyncobjFd, DRM_IOCTL_SYNCOBJ_SIGNAL, &signal,
			sizeof(signal));
	} else {
		drm_syncobj_timeline_array signal {};
		signal.handles = (uint64_t)(uintptr_t)&handle;
		signal.points = (uint64_t)(uintptr_t)&point;
		signal.count_handles = 1;
		result = ioctl(fSyncobjFd, DRM_IOCTL_SYNCOBJ_TIMELINE_SIGNAL, &signal,
			sizeof(signal));
	}
	if (result != 0) {
		debug_printf("[!] NvPresent: release point %" B_PRIu64 " not "
			"signalled (%s)\n", point, strerror(errno));
	}
	drm_syncobj_destroy destroy {};
	destroy.handle = handle;
	ioctl(fSyncobjFd, DRM_IOCTL_SYNCOBJ_DESTROY, &destroy, sizeof(destroy));
#endif
	release = {};
}


status_t
NvPresent::ReleaseBuffer(uint32 id)
{
	std::lock_guard<std::mutex> lock(fLock);
	auto it = fBuffers.find(id);
	if (it == fBuffers.end())
		return B_BAD_VALUE;
	// A buffer still on screen, or in a pending flip, is unregistered once
	// the display stops reading it (DropBufferUse).
	it->second.released = true;
	if (it->second.useCount == 0)
		fBuffers.erase(it);
	return B_OK;
}


status_t
NvPresent::SubmitFlip(uint32 head, uint32 plane, NvKmsSurfaceHandle surface,
	const gpu_flip_params *params, bool withNotifier, uint32 notifier)
{
	NvKmsFlipRequestOneHead one {};
	one.sd = 0;
	one.head = head;
	auto &layer = one.flip.layer[plane];
	layer.surface.handle[0] = surface;
	layer.surface.specified = true;

	if (surface != 0 && params != nullptr) {
		const Buffer *buffer = nullptr;
		for (const auto &it : fBuffers) {
			if (it.second.surface.Get() == surface)
				buffer = &it.second;
		}
		uint32 srcWidth = params->source.width;
		uint32 srcHeight = params->source.height;
		if ((srcWidth == 0 || srcHeight == 0) && buffer != nullptr) {
			srcWidth = buffer->desc.width;
			srcHeight = buffer->desc.height;
		}
		layer.sizeIn.val = {.width = (NvU16)srcWidth, .height = (NvU16)srcHeight};
		layer.sizeIn.specified = true;

		if (plane != NVKMS_MAIN_LAYER) {
			uint32 dstWidth = params->destination.width;
			uint32 dstHeight = params->destination.height;
			if (dstWidth == 0 || dstHeight == 0) {
				dstWidth = srcWidth;
				dstHeight = srcHeight;
			}
			layer.sizeOut.val = {.width = (NvU16)dstWidth, .height = (NvU16)dstHeight};
			layer.outputPosition.val = {
				.x = (NvS16)params->destination.x,
				.y = (NvS16)params->destination.y,
			};
			layer.outputPosition.specified = true;
		} else {
			layer.sizeOut.val = layer.sizeIn.val;
		}
		layer.sizeOut.specified = true;

		layer.tearing = (params->flags & B_GPU_FLIP_ASYNC) != 0;
		// 0 lets a flip take effect at the next vblank without waiting for
		// a further one; 1 is the FIFO behaviour of a swap interval of 1.
		layer.minPresentInterval = layer.tearing ? 0 : 1;
		one.flip.allowVrr = (params->flags & B_GPU_FLIP_VRR) != 0;
	}

	if (params != nullptr
		&& (params->acquire.buffer >= 0 || params->release.buffer >= 0)) {
		// The display engine waits for the acquire value before the flip
		// takes effect, and writes the release value once this flip's
		// buffer is replaced on screen. Flip() checked both
		// (CheckSemaphore()).
		const gpu_semaphore *semaphores[2] = { &params->acquire,
			&params->release };
		struct NvKmsSemaphore *targets[2] = {
			&layer.syncObjects.val.u.semaphores.acquire,
			&layer.syncObjects.val.u.semaphores.release };
		for (int i = 0; i < 2; i++) {
			if (semaphores[i]->buffer < 0)
				continue;
			targets[i]->surface.surfaceHandle
				= fBuffers[(uint32)semaphores[i]->buffer].surface.Get();
			targets[i]->surface.format = fNotifierFormat;
			targets[i]->surface.offsetInWords
				= (NvU16)(semaphores[i]->offset / 4);
			targets[i]->value = semaphores[i]->value;
		}
		layer.syncObjects.val.useSyncpt = false;
		layer.syncObjects.specified = true;
	}

	if (withNotifier) {
		layer.completionNotifier.val.surface.surfaceHandle = fNotifierSurface.Get();
		layer.completionNotifier.val.surface.format = fNotifierFormat;
		layer.completionNotifier.val.surface.offsetInWords
			= (NvU16)NotifierOffsetInWords(head, plane, notifier);
		layer.completionNotifier.val.awaken = true;
		layer.completionNotifier.specified = true;
	}

	NvKmsFlipParams flip {};
	flip.request.deviceHandle = fContext.kmsDev->Get();
	flip.request.pFlipHead = (NvU64)(uintptr_t)&one;
	flip.request.numFlipHeads = 1;
	flip.request.commit = true;
	if (fContext.kms->Control(NVKMS_IOCTL_FLIP, &flip, sizeof(flip)) < 0)
		return B_ERROR;
	return B_OK;
}


status_t
NvPresent::Flip(uint32 head, uint32 plane, uint32 id,
	const gpu_flip_params *params)
{
	if (params == nullptr || params->wait_fd < -1)
		return B_BAD_VALUE;
	uint32 knownFlags = B_GPU_FLIP_VSYNC | B_GPU_FLIP_ASYNC | B_GPU_FLIP_VRR;
#ifdef NV_PRESENT_V2
	knownFlags |= B_GPU_FLIP_MAILBOX;
	if (params->acquire_syncobj < -1 || params->release_syncobj < -1)
		return B_BAD_VALUE;
	// Sync object points only when caps say B_GPU_PRESENT_SYNCOBJ.
	if ((params->acquire_syncobj >= 0 || params->release_syncobj >= 0)
		&& fSyncobjFd < 0)
		return B_BAD_VALUE;
	// One way of waiting (GpuPresent.h).
	if (params->acquire_syncobj >= 0
		&& (params->wait_fd >= 0 || params->acquire.buffer >= 0))
		return B_BAD_VALUE;
#endif
	if ((params->flags & ~knownFlags) != 0
		|| ((params->flags & B_GPU_FLIP_VSYNC) != 0
			&& (params->flags & B_GPU_FLIP_ASYNC) != 0))
		return B_BAD_VALUE;
	if (params->source.width > 0xffff || params->source.height > 0xffff
		|| params->destination.width > 0xffff
		|| params->destination.height > 0xffff
		|| params->destination.x < INT16_MIN || params->destination.x > INT16_MAX
		|| params->destination.y < INT16_MIN || params->destination.y > INT16_MAX)
		return B_BAD_VALUE;	// NVKMS sizes are 16-bit
	if (params->source.x != 0 || params->source.y != 0)
		return B_BAD_VALUE;	// NVKMS layers sample from the image origin
	if (params->wait_fd >= 0 && params->acquire.buffer >= 0)
		return B_BAD_VALUE;	// one way of waiting, not both (GpuPresent.h)

	std::lock_guard<std::mutex> lock(fLock);
	if (fDeviceLost)
		return B_DEV_NOT_READY;
	PlaneState *state = Plane(head, plane);
	if (state == nullptr)
		return B_BAD_VALUE;
	auto it = fBuffers.find(id);
	if (it == fBuffers.end() || it->second.released || it->second.semaphore)
		return B_BAD_VALUE;
	if (CheckSemaphore(params->acquire) != B_OK
		|| CheckSemaphore(params->release) != B_OK)
		return B_BAD_VALUE;
	// Some display engines take acquire and release from one surface only.
	if (params->acquire.buffer >= 0 && params->release.buffer >= 0
		&& params->acquire.buffer != params->release.buffer
		&& !fContext.kmsDev->Info().supportsIndependentAcqRelSemaphore)
		return B_BAD_VALUE;
	bool mailbox = false;
#ifdef NV_PRESENT_V2
	mailbox = (params->flags & B_GPU_FLIP_MAILBOX) != 0;
#endif
	if (state->pending != 0 && !mailbox)
		return B_BUSY;	// one flip in flight per plane, as with KMS

	// What the flip waits for, as a descriptor of ours: the caller's
	// wait_fd duplicated (ours stays valid however the caller uses its
	// own), or (version 2) an eventfd for the acquire point. And the
	// release point's handle.
	int waitFd = -1;
	ReleasePoint release;
	if (params->wait_fd >= 0) {
		waitFd = fcntl(params->wait_fd, F_DUPFD_CLOEXEC, 0);
		if (waitFd < 0)
			return errno;
	}
#ifdef NV_PRESENT_V2
	if (params->acquire_syncobj >= 0) {
		status_t status = AcquireFd(params->acquire_syncobj,
			params->acquire_point, &waitFd);
		if (status != B_OK)
			return status;
	}
	if (params->release_syncobj >= 0) {
		status_t status = TakeRelease(params->release_syncobj,
			params->release_point, release);
		if (status != B_OK) {
			if (waitFd >= 0)
				close(waitFd);
			return status;
		}
	}
#endif
	if (waitFd >= 0 && !fThread.joinable()) {
		close(waitFd);
		SignalRelease(release);
		return B_NO_INIT;
	}

	if (state->pending != 0) {
		if (state->waitFd >= 0) {
			// Still waiting for rendering, so not with NVKMS: replace it.
			DiscardPending(head, plane, *state);
			Signal();
		} else {
			// NVKMS has it and cannot take it back: this one waits behind
			// it, replacing any flip already waiting there.
			DiscardNext(head, plane, *state);
			it->second.useCount++;
			state->next = id;
			state->nextUserData = params->user_data;
			state->nextParams = *params;
			state->nextParams.wait_fd = -1;
			state->nextWaitFd = waitFd;
			state->nextRelease = release;
			TakeSemaphores(state->nextSemaphores, *params);
			Signal();	// for the DISCARDED event, if there was one
			return B_OK;
		}
	}
	if (waitFd >= 0) {
		// Wait for rendering in the helper thread, not here: app_server
		// calls flip() from its own event loop and must not block. NVKMS
		// cannot wait on a descriptor itself (its flips take semaphores in
		// GPU memory, not files), so the flip goes to NVKMS once the
		// descriptor is readable. That costs one helper-thread wakeup of
		// latency, and is the open point "flips waiting on wait_fd" of
		// R-1: to be measured on the RTX 5070.
		it->second.useCount++;
		state->pending = id;
		state->pendingUserData = params->user_data;
		state->pendingRelease = release;
		TakeSemaphores(state->pendingSemaphores, *params);
		state->waitFd = waitFd;
		state->waitParams = *params;
		state->waitParams.wait_fd = -1;
		Wake();
		return B_OK;
	}

	it->second.useCount++;
	state->pending = id;
	state->pendingUserData = params->user_data;
	state->pendingRelease = release;
	TakeSemaphores(state->pendingSemaphores, *params);
	status_t status = StartFlip(head, plane, *state, *params);
	if (status != B_OK && state->pending == id) {
		// Refused: the caller gets the error; its release point is
		// signalled so nothing waits on it.
		state->pending = 0;
		DropBufferUse(id);
		DropSemaphores(state->pendingSemaphores);
		SignalRelease(state->pendingRelease);
	}
	return status;
}


// Submit the flip of state.pending to NVKMS. If its completion can't be
// tracked, report it complete now. fLock held.
status_t
NvPresent::StartFlip(uint32 head, uint32 plane, PlaneState &state,
	const gpu_flip_params &params)
{
	auto it = fBuffers.find(state.pending);
	if (it == fBuffers.end())
		return B_BAD_VALUE;

	uint32 notifier = state.nextNotifier;
	if (fHaveNotifiers)
		ResetNotifier(head, plane, notifier);

	status_t status = SubmitFlip(head, plane, it->second.surface.Get(),
		&params, fHaveNotifiers, notifier);
	if (status != B_OK)
		return status;
	state.nextNotifier = (notifier + 1) % kNotifiersPerLayer;

	if (!fHaveNotifiers || !fEventsDeclared) {
		// Without notifiers the flip cannot be tracked: report it as
		// complete now, so the caller does not wait forever. It may tear.
		CompleteFlipNow(head, plane, state, params.user_data);
	}
	return B_OK;
}


// Report the pending flip of a plane as complete, and make its buffer the
// shown one. fLock held.
void
NvPresent::CompleteFlipNow(uint32 head, uint32 plane, PlaneState &state,
	uint64 userData)
{
	gpu_present_event event {};
	event.type = B_GPU_EVENT_FLIP_COMPLETE;
	event.head = fContext.outputOf(head);
	event.plane = plane;
	event.user_data = userData;
	event.time = system_time();
	event.sequence = Sequence(head);
	fEvents.push_back(event);
	PromoteFlip(head, plane, state);
	if (fSignalFd >= 0)
		Signal();
}


status_t
NvPresent::DisablePlane(uint32 head, uint32 plane)
{
	std::lock_guard<std::mutex> lock(fLock);
	PlaneState *state = Plane(head, plane);
	if (state == nullptr)
		return B_BAD_VALUE;
	status_t status;
	if (plane == NVKMS_MAIN_LAYER) {
		// The main layer always shows something: app_server's frame buffer
		// again, which is how app_server ends a full-screen scanout
		// (Renga GPU item step 3b). Without tearing; NVKMS takes it at the
		// next vblank, after any flip of ours still queued.
		uint32 width = 0, height = 0;
		NvKmsSurfaceHandle frameBuffer = fContext.frameBufferSurface != nullptr
			? fContext.frameBufferSurface(head, &width, &height) : 0;
		if (frameBuffer == 0)
			return B_BAD_VALUE;
		if (state->shown == 0 && state->pending == 0 && state->next == 0)
			return B_OK;	// the frame buffer is what it shows
		gpu_flip_params params {};
		params.source.width = width;
		params.source.height = height;
		params.wait_fd = -1;
		params.acquire.buffer = -1;
		params.release.buffer = -1;
		status = SubmitFlip(head, plane, frameBuffer, &params, false, 0);
	} else
		status = SubmitFlip(head, plane, 0, nullptr, false, 0);
	if (status != B_OK)
		return status;
	// A NULL surface flip completes at the next vblank. The display may read
	// the old buffer until then; NVKMS keeps a reference to the registered
	// surface while it is in use, so unregistering now is safe.
	// UNVERIFIED on hardware.
	// Flips not shown yet are dropped (version 2: DISCARDED; version 1
	// without an event, as the caller disabled the plane); a completion
	// NVKMS still reports for one finds no pending flip and is ignored.
	DiscardNext(head, plane, *state);
	DiscardPending(head, plane, *state);
	if (state->shown != 0) {
#ifdef NV_PRESENT_V2
		PushBufferEvent(B_GPU_EVENT_BUFFER_RELEASED, head, plane,
			state->shown, state->shownUserData);
#endif
		DropBufferUse(state->shown);
	}
	SignalRelease(state->shownRelease);
	state->shown = 0;
	DropSemaphores(state->shownSemaphores);
	Signal();
	return B_OK;
}


// repeat true: a B_GPU_EVENT_VBLANK at every vblank of the head from now on.
// repeat false: one at the next vblank, and stop repeating. Renga's header
// does not spell out how repeating stops; this is the reading proposed in
// docs/RENGA-REQUESTS.md (R-1).
status_t
NvPresent::RequestVblank(uint32 head, bool repeat)
{
	if (head >= fContext.headCount)
		return B_BAD_VALUE;
	if (!fThread.joinable())
		return B_NO_INIT;

	std::lock_guard<std::mutex> lock(fLock);
	fRepeatVblank[head] = repeat;
	for (const PendingVblank &it : fPendingVblanks) {
		if (it.head == head)
			return B_OK;	// the next one is already requested
	}
	status_t status = ArmVblank(head, repeat);
	if (status == B_OK)
		Wake();
	return status;
}


// Ask NVKMS for vblank events on a head: one, or (repeat) one at every
// vblank until the descriptor is closed, through Quasar's NVKMS extension
// NvKmsNotifyVblankRequest::repeat. A repeating head costs one descriptor
// for as long as it repeats, instead of an open() and an ioctl per frame.
// fLock held.
status_t
NvPresent::ArmVblank(uint32 head, bool repeat)
{
	// A fresh open of the modeset device, used only as the event's target.
	// It must be opened by this team: the kernel resolves it in the caller's
	// descriptor table (nvkms_get_per_open_data, KmsDevice.cpp).
	int fd = open("/dev/" NVIDIA_MODESET_DEVICE_NAME, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return errno;

	NvKmsNotifyVblankParams params {};
	params.request.deviceHandle = fContext.kmsDev->Get();
	params.request.dispHandle = fContext.disp;
	params.request.head = head;
	params.request.unicastEvent.fd = fd;
	params.request.repeat = repeat;
	if (fContext.kms->Control(NVKMS_IOCTL_NOTIFY_VBLANK, &params,
			sizeof(params)) < 0) {
		close(fd);
		return B_ERROR;
	}
	fPendingVblanks.push_back({fd, head, repeat});
	return B_OK;
}


int32
NvPresent::EventFd()
{
	return fSignalFd;
}


void
NvPresent::Signal()
{
	eventfd_write(fSignalFd, 1);
}


void
NvPresent::Wake()
{
	if (fWakeFd >= 0)
		eventfd_write(fWakeFd, 1);
}


// Waits on the modeset descriptor, the wake eventfd and every pending vblank
// descriptor; moves what arrives into fEvents and signals fSignalFd.
void
NvPresent::EventThread()
{
	struct WaitingFlip {
		int fd;
		uint32 head;
		uint32 plane;
	};
	std::vector<pollfd> fds;
	std::vector<PendingVblank> pending;
	std::vector<WaitingFlip> waiting;
	while (!fQuit) {
		{
			std::lock_guard<std::mutex> lock(fLock);
			pending = fPendingVblanks;
			waiting.clear();
			for (const auto &it : fPlanes) {
				if (it.second.waitFd >= 0) {
					waiting.push_back({it.second.waitFd, it.first.first,
						it.first.second});
				}
			}
		}
		fds.clear();
		fds.push_back({fContext.kms->Fd(), POLLIN, 0});
		fds.push_back({fWakeFd, POLLIN, 0});
		for (const PendingVblank &it : pending)
			fds.push_back({it.fd, POLLIN, 0});
		for (const WaitingFlip &it : waiting)
			fds.push_back({it.fd, POLLIN, 0});

		if (poll(fds.data(), fds.size(), -1) < 0) {
			if (errno == EINTR)
				continue;
			debug_printf("[!] NvPresent: poll failed (%s)\n", strerror(errno));
			return;
		}

		if ((fds[1].revents & POLLIN) != 0) {
			eventfd_t value;
			eventfd_read(fWakeFd, &value);
		}

		bool signal = false;
		std::lock_guard<std::mutex> lock(fLock);
		if ((fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0
			&& (fds[0].revents & POLLIN) == 0) {
			// The modeset descriptor broke: the GPU is gone. Stop here,
			// since polling it again would only spin.
			DeviceLost(B_DEV_NOT_READY);
			return;
		}
		if ((fds[0].revents & POLLIN) != 0) {
			size_t before = fEvents.size();
			DrainKmsEvents();
			signal |= fEvents.size() != before;
		}
		for (size_t i = 0; i < pending.size(); i++) {
			if ((fds[i + 2].revents & (POLLIN | POLLERR | POLLHUP)) == 0)
				continue;
			// The kernel counts notifications and records when the newest
			// arrived (NV_HAIKU_KMS_TAKE_UNICAST_EVENTS), which also makes
			// the descriptor not readable until the next one. One event per
			// wakeup: if vblanks went by while this thread was late, the
			// client gets the newest, as a vblank event means "a vblank has
			// happened", not a count.
			nv_haiku_kms_unicast_events taken {};
			if (ioctl(pending[i].fd, NV_HAIKU_KMS_TAKE_UNICAST_EVENTS, &taken,
					sizeof(taken)) != 0) {
				// The descriptor is broken (POLLERR or POLLHUP): drop it.
				taken.count = 0;
			}
			const uint32 head = pending[i].head;
			if (taken.count > 0) {
				gpu_present_event event {};
				event.type = B_GPU_EVENT_VBLANK;
				event.head = fContext.outputOf(head);
				event.time = taken.time;
				event.sequence = Sequence(head);
				fEvents.push_back(event);
				signal = true;
			}
			// A repeating descriptor stays while the head repeats. A one-shot
			// one is finished (NVKMS unregistered it), and so is a repeating
			// one the client stopped: request_vblank(head, false) asks for
			// one more event, which this was.
			const bool keep = taken.count > 0 && pending[i].repeating
				&& fRepeatVblank[head];
			if (!keep) {
				close(pending[i].fd);
				for (auto it = fPendingVblanks.begin();
						it != fPendingVblanks.end(); ++it) {
					if (it->fd == pending[i].fd) {
						fPendingVblanks.erase(it);
						break;
					}
				}
				// The head was switched to repeating while a one-shot
				// request was outstanding.
				if (fRepeatVblank[head] && ArmVblank(head, true) != B_OK) {
					debug_printf("[!] NvPresent: could not request vblank "
						"events on head %" B_PRIu32 "\n", head);
					fRepeatVblank[head] = false;
				}
			}
		}
		const size_t waitBase = 2 + pending.size();
		for (size_t i = 0; i < waiting.size(); i++) {
			// POLLERR and POLLHUP count as "rendering done": a fence
			// descriptor that errors will never become readable, and holding
			// the flip forever would hang the plane. POLLNVAL means
			// DisablePlane() closed it.
			if ((fds[waitBase + i].revents & (POLLIN | POLLERR | POLLHUP))
					== 0)
				continue;
			PlaneState *state = Plane(waiting[i].head, waiting[i].plane);
			if (state == nullptr || state->waitFd != waiting[i].fd)
				continue;	// cancelled since the poll began
			close(state->waitFd);
			state->waitFd = -1;
			if (StartFlip(waiting[i].head, waiting[i].plane, *state,
					state->waitParams) != B_OK) {
				// Report it complete so the caller does not wait forever;
				// the previous buffer stays on screen.
				debug_printf("[!] NvPresent: deferred flip on head %" B_PRIu32
					" plane %" B_PRIu32 " failed\n", waiting[i].head,
					waiting[i].plane);
#ifdef NV_PRESENT_V2
				// Version 2 has an event for a flip that was never shown.
				DiscardPending(waiting[i].head, waiting[i].plane, *state);
				StartNext(waiting[i].head, waiting[i].plane, *state);
				signal = true;
				continue;
#endif
				gpu_present_event done {};
				done.type = B_GPU_EVENT_FLIP_COMPLETE;
				done.head = fContext.outputOf(waiting[i].head);
				done.plane = waiting[i].plane;
				done.user_data = state->waitParams.user_data;
				done.time = system_time();
				done.sequence = Sequence(waiting[i].head);
				fEvents.push_back(done);
				signal = true;
				uint32 id = state->pending;
				state->pending = 0;
				DropBufferUse(id);
				DropSemaphores(state->pendingSemaphores);
			}
		}
		if (signal)
			Signal();
	}
}


// Move NVKMS's queued events into fEvents. A FLIP_OCCURRED event says that
// some flip on (head, layer) with "awaken" completed; the notifier of the
// pending flip says whether it was ours. Display changes (hot-plug, EDID)
// go to the multi-head table through context.hotplug. Other event types are
// dropped; the accelerant does not otherwise read this queue, which is the
// accelerant's only NVKMS client in app_server.
void
NvPresent::DrainKmsEvents()
{
	for (;;) {
		NvKmsGetNextEventParams params {};
		if (fContext.kms->Control(NVKMS_IOCTL_GET_NEXT_EVENT, &params,
				sizeof(params)) < 0 || !params.reply.valid)
			break;
		switch (params.reply.event.eventType) {
			case NVKMS_EVENT_TYPE_FLIP_OCCURRED:
				break;
			case NVKMS_EVENT_TYPE_DPY_CHANGED:
			case NVKMS_EVENT_TYPE_DYNAMIC_DPY_CONNECTED:
			case NVKMS_EVENT_TYPE_DYNAMIC_DPY_DISCONNECTED:
				if (fContext.hotplug != nullptr)
					fContext.hotplug();
				continue;
			default:
				continue;
		}

		uint32 head = params.reply.event.u.flipOccurred.head;
		uint32 plane = params.reply.event.u.flipOccurred.layer;
		PlaneState *state = Plane(head, plane);
		if (state == nullptr || state->pending == 0 || state->waitFd >= 0)
			continue;	// nothing of ours on this plane is with NVKMS
		uint32 notifier = (state->nextNotifier + kNotifiersPerLayer - 1)
			% kNotifiersPerLayer;
		if (fHaveNotifiers && !NotifierDone(head, plane, notifier))
			continue;

		gpu_present_event done {};
		done.type = B_GPU_EVENT_FLIP_COMPLETE;
		done.head = fContext.outputOf(head);
		done.plane = plane;
		done.user_data = state->pendingUserData;
		done.time = system_time();
		done.sequence = Sequence(head);
		fEvents.push_back(done);

		PromoteFlip(head, plane, *state);
	}
}


// The vblank count of a hardware head for an event's sequence, read when
// the event is made: RM's counter, made 64 bits wide and repaired across
// idle stretches, in which RM stops counting (VblankSequence.h). The head
// is NVKMS's, which is RM's head except with two heads on one output (8K),
// not used yet. fLock held.
uint64
NvPresent::Sequence(uint32 head)
{
	if (!fHaveDispCommon || head >= fSequence.size())
		return 0;
	NV0073_CTRL_SYSTEM_GET_VBLANK_COUNTER_PARAMS params {};
	params.subDeviceInstance = 0;
	params.head = head;
	try {
		fDispCommon.Control(NV0073_CTRL_CMD_SYSTEM_GET_VBLANK_COUNTER,
			&params, sizeof(params));
	} catch (const std::system_error &) {
		return fSequence[head].Last();	// unchanged: never backwards
	}
	return fSequence[head].Advance(params.verticalBlankCounter,
		system_time());
}


status_t
NvPresent::NextEvent(gpu_present_event *event)
{
	if (event == nullptr)
		return B_BAD_VALUE;

	std::lock_guard<std::mutex> lock(fLock);
	if (fEvents.empty()) {
		// Clear the eventfd only when the queue is empty, under the lock the
		// helper pushes under, so a signal is never lost: anything pushed
		// after this point signals again.
		eventfd_t value;
		eventfd_read(fSignalFd, &value);
		return B_WOULD_BLOCK;
	}
	*event = fEvents.front();
	fEvents.pop_front();
	return B_OK;
}


status_t
NvPresent::ExportScanout(uint32 head, gpu_buffer_desc *desc)
{
	if (desc == nullptr || head >= fContext.headCount)
		return B_BAD_VALUE;

	std::lock_guard<std::mutex> lock(fLock);
	PlaneState *state = Plane(head, NVKMS_MAIN_LAYER);
	if (state != nullptr && state->shown != 0) {
		// The main layer shows a client's buffer (fullscreen direct
		// scanout). Its descriptor was not kept, so there is nothing to
		// hand out; the capture client has to ask the presenting client.
		// UNVERIFIED design point, see R-2.
		return B_NOT_ALLOWED;
	}

	NvHandle memory = fContext.scanoutMemory(head, desc);
	if (memory == 0)
		return B_ERROR;
	try {
		FileDesc fd = fContext.rmDev->ExportObjectToFd(
			fContext.rmDev->Device().Get(), memory);
		desc->handle_type = B_GPU_BUFFER_FD;
		desc->handle = fd.Detach();
	} catch (const std::system_error &ex) {
		return ToStatus(ex);
	}
	return B_OK;
}


// #pragma mark - hook table


void
NvPresent::SetInstance(NvPresent *present)
{
	sPresent = present;
}


// <GpuPresent.h>'s head arguments are display outputs; NvPresent works in
// hardware heads. An output that is off has no head: B_BAD_VALUE.
#define PRESENT_HEAD(output) \
	uint32 hwHead = sPresent != nullptr ? sPresent->HwHeadOf(output) : ~0u; \
	if (sPresent != nullptr && hwHead == ~0u) \
		return B_BAD_VALUE

#define PRESENT_CALL(expr) \
	do { \
		if (sPresent == nullptr) \
			return B_NO_INIT; \
		try { \
			return expr; \
		} catch (const std::system_error &ex) { \
			return ToStatus(ex); \
		} catch (...) { \
			return B_ERROR; \
		} \
	} while (0)


static status_t
hook_get_caps(uint32 head, gpu_present_caps *caps)
{
	PRESENT_HEAD(head);
	PRESENT_CALL(sPresent->GetCaps(hwHead, caps));
}

static status_t
hook_import_buffer(const gpu_buffer_desc *desc, uint32 *id)
{
	PRESENT_CALL(sPresent->ImportBuffer(desc, id));
}

static status_t
hook_release_buffer(uint32 id)
{
	PRESENT_CALL(sPresent->ReleaseBuffer(id));
}

static status_t
hook_flip(uint32 head, uint32 plane, uint32 id, const gpu_flip_params *params)
{
	PRESENT_HEAD(head);
	PRESENT_CALL(sPresent->Flip(hwHead, plane, id, params));
}

static status_t
hook_disable_plane(uint32 head, uint32 plane)
{
	PRESENT_HEAD(head);
	PRESENT_CALL(sPresent->DisablePlane(hwHead, plane));
}

static status_t
hook_request_vblank(uint32 head, bool repeat)
{
	PRESENT_HEAD(head);
	PRESENT_CALL(sPresent->RequestVblank(hwHead, repeat));
}

static int
hook_event_fd()
{
	return sPresent != nullptr ? sPresent->EventFd() : -1;
}

static status_t
hook_next_event(gpu_present_event *event)
{
	PRESENT_CALL(sPresent->NextEvent(event));
}

static status_t
hook_export_scanout(uint32 head, gpu_buffer_desc *desc)
{
	PRESENT_HEAD(head);
	PRESENT_CALL(sPresent->ExportScanout(hwHead, desc));
}


#ifdef NV_PRESENT_V2
// The GPU writes into an area of app_server's only with R-5's pinning; R-26
// asks for a target the driver allocates. Until then caps never say
// B_GPU_PRESENT_COPY.
static status_t
hook_copy_buffer(uint32, uint32, const gpu_copy_params *)
{
	return B_NOT_SUPPORTED;
}
#endif


const gpu_present_hooks *
NvPresent::Hooks()
{
	static gpu_present_hooks sHooks {};
	if (sPresent == nullptr)
		return nullptr;
	sHooks = {
		.version = B_GPU_PRESENT_VERSION,
		.get_caps = hook_get_caps,
		.import_buffer = hook_import_buffer,
		.release_buffer = hook_release_buffer,
		.flip = hook_flip,
		.disable_plane = hook_disable_plane,
		.request_vblank = hook_request_vblank,
		.event_fd = hook_event_fd,
		.next_event = hook_next_event,
		.export_scanout = hook_export_scanout,
#ifdef NV_PRESENT_V2
		.copy_buffer = hook_copy_buffer,
#endif
	};
	return &sHooks;
}
