// The GPU presentation table (accelerant/NvPresent.cpp) against the fake
// kernel: cursor-test.cpp built with -DPRESENT_TEST and the real NvPresent
// instead of present-stub.cpp (run.sh). Version 2 of <GpuPresent.h> (Renga
// GPU item step 1) is tested when the headers have it; with version 1 only
// what version 1 does.
//
// The fake completes a flip when the test says so, as the display would:
// it writes NVIDIA's "finished" into the flip's completion notifier and
// queues NVKMS_EVENT_TYPE_FLIP_OCCURRED.

#include <poll.h>

#include "nvkms-sync.h"	// nvKmsSetNotifier()
#include "nvmisc.h"
#include "class/clc37d.h"	// NV_DISP_NOTIFIER (the NVDisplay format)

// TestMultiHeadMst refers to the stub's context; unused here.
NvPresent::Context gStubPresentContext {};

static const gpu_present_hooks *sPresent = nullptr;
static std::vector<NvHandle> sTestMemory;	// buffers the test made

// An exported RM memory object, as NVK's vkGetMemoryFdKHR gives one.
static int MakeBuffer(uint32 width, uint32 height)
{
	FakeKernel &k = sKernel;
	std::lock_guard<std::recursive_mutex> lock(k.lock);
	NvHandle handle = k.Handle();
	RmObject object {0, NV01_MEMORY_LOCAL_USER, {}};
	object.backing.assign((size_t)width * 4 * height, 0);
	k.objects[handle] = std::move(object);
	sTestMemory.push_back(handle);
	int fd = __real_open("/dev/null", O_RDWR | O_CLOEXEC);
	k.exportedFds[fd] = handle;
	return fd;
}

static uint32 ImportBuffer(uint32 width = 1920, uint32 height = 1080)
{
	gpu_buffer_desc desc {};
	desc.handle_type = B_GPU_BUFFER_FD;
	desc.handle = MakeBuffer(width, height);
	desc.width = width;
	desc.height = height;
	desc.bytes_per_row = width * 4;
	desc.format = B_RGB32;
	uint32 id = 0;
	status_t status = sPresent->import_buffer(&desc, &id);
	CHECK(status == B_OK && id != 0, "import_buffer: %#x", (unsigned)status);
	close(desc.handle);		// the caller's: NVKMS has what it needs
	return id;
}

static gpu_flip_params FlipParams(uint64 userData, uint32 flags = B_GPU_FLIP_VSYNC)
{
	gpu_flip_params params {};
	params.source.width = 1920;
	params.source.height = 1080;
	params.flags = flags;
	params.wait_fd = -1;
	params.acquire.buffer = -1;
	params.release.buffer = -1;
	params.user_data = userData;
#ifdef NV_PRESENT_V2
	params.acquire_syncobj = -1;
	params.release_syncobj = -1;
#endif
	return params;
}

static size_t FlipCount()
{
	std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
	return sKernel.layerFlips.size();
}

static size_t FlipCount(uint32 head)
{
	std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
	size_t count = 0;
	for (const auto &f : sKernel.layerFlips)
		count += f.head == head;
	return count;
}

// What a hardware head's layer shows; the main layer's is also what a
// mode set shows.
static NvKmsSurfaceHandle Shown(uint32 layer = NVKMS_MAIN_LAYER, uint32 head = 0)
{
	FakeKernel &k = sKernel;
	std::lock_guard<std::recursive_mutex> lock(k.lock);
	if (layer != NVKMS_MAIN_LAYER)
		return k.layerShown[head][layer];
	if (head == 0)
		return k.scanout;
	return k.layerShown[head][layer] != 0 ? k.layerShown[head][layer]
		: k.headFrameBuffer[head];
}

// The display finished the last flip on (hardware head, layer).
static void CompleteFlip(uint32 layer = NVKMS_MAIN_LAYER, uint32 head = 0)
{
	FakeKernel &k = sKernel;
	std::lock_guard<std::recursive_mutex> lock(k.lock);
	for (auto it = k.layerFlips.rbegin(); it != k.layerFlips.rend(); ++it) {
		if (it->head != head || it->layer != layer || !it->notifier)
			continue;
		const Surface &notifier = k.surfaces[it->notifierSurface];
		uint8 *base = k.objects[notifier.hMemory].backing.data();
		// The display marks it begun with a time stamp, then finished.
		CHECK(it->notifierFormat == NVKMS_NISO_FORMAT_FOUR_WORD_NVDISPLAY,
			"notifier format %d", (int)it->notifierFormat);
		nvKmsSetNotifier(it->notifierFormat, layer != NVKMS_MAIN_LAYER,
			it->notifierOffsetInWords * 4 / 16, base, 1);
		NvU32 *words = (NvU32*)base + it->notifierOffsetInWords;
		words[NV_DISP_NOTIFIER__0] = FLD_SET_DRF(_DISP, _NOTIFIER__0, _STATUS,
			_FINISHED, words[NV_DISP_NOTIFIER__0]);
		NvKmsEvent event {};
		event.eventType = NVKMS_EVENT_TYPE_FLIP_OCCURRED;
		event.u.flipOccurred.head = head;
		event.u.flipOccurred.layer = layer;
		k.kmsEvents.push_back(event);
		if (k.kmsEventFd >= 0)
			eventfd_write(k.kmsEventFd, 1);
		return;
	}
	CHECK(false, "no flip with a notifier on head %u layer %u to complete",
		head, layer);
}

// The next event within `timeout`, or type 0.
static gpu_present_event NextEvent(bigtime_t timeout = 1000000)
{
	gpu_present_event event {};
	bigtime_t end = system_time() + timeout;
	for (;;) {
		if (sPresent->next_event(&event) == B_OK)
			return event;
		bigtime_t left = end - system_time();
		if (left <= 0)
			return gpu_present_event {};
		struct pollfd poller = { sPresent->event_fd(), POLLIN, 0 };
		poll(&poller, 1, (int)(left / 1000) + 1);
	}
}

static void ExpectEvent(uint32 type, uint64 userData, uint32 buffer,
	const char *what)
{
	gpu_present_event event = NextEvent();
	bool ok = event.type == type && event.user_data == userData;
#ifdef NV_PRESENT_V2
	if (type == B_GPU_EVENT_BUFFER_RELEASED || type == B_GPU_EVENT_DISCARDED)
		ok = ok && event.buffer == buffer;
#else
	(void)buffer;
#endif
	CHECK(ok, "%s: event type %u user_data %llu (want type %u user_data %llu)",
		what, event.type, (unsigned long long)event.user_data, type,
		(unsigned long long)userData);
}

static void ExpectEventOn(uint32 head, uint32 type, uint64 userData,
	uint32 buffer, const char *what)
{
	gpu_present_event event = NextEvent();
	bool ok = event.type == type && event.user_data == userData
		&& event.head == head;
#ifdef NV_PRESENT_V2
	if (type == B_GPU_EVENT_BUFFER_RELEASED || type == B_GPU_EVENT_DISCARDED)
		ok = ok && event.buffer == buffer;
#else
	(void)buffer;
#endif
	CHECK(ok, "%s: event head %u type %u user_data %llu (want head %u type %u"
		" user_data %llu)", what, event.head, event.type,
		(unsigned long long)event.user_data, head, type,
		(unsigned long long)userData);
}

static void ExpectNoEvent(const char *what)
{
	gpu_present_event event = NextEvent(100000);
	CHECK(event.type == 0, "%s: unexpected event type %u user_data %llu", what,
		event.type, (unsigned long long)event.user_data);
}

static NvKmsSurfaceHandle SurfaceOf(uint32 flipIndex)
{
	std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
	return sKernel.layerFlips[flipIndex].surface;
}


static void TestFlips()
{
	gpu_present_caps caps {};
	CHECK(sPresent->get_caps(0, &caps) == B_OK, "get_caps");
	CHECK(caps.planes_per_head == 2, "planes per head %u", caps.planes_per_head);
	CHECK((caps.flags & B_GPU_PRESENT_SEMAPHORES) != 0, "no notifiers: %#x",
		caps.flags);
#ifdef NV_PRESENT_V2
	CHECK((caps.flags & B_GPU_PRESENT_RELEASE_EVENTS) != 0,
		"version 2 without release events: %#x", caps.flags);
	CHECK((caps.flags & B_GPU_PRESENT_COPY) == 0, "copy offered before R-26");

	// app_server's area buffers: composited, never flipped (R-5).
	gpu_buffer_desc area {};
	area.handle_type = B_GPU_BUFFER_AREA;
	area.handle = 1;
	area.width = 64;
	area.height = 64;
	area.bytes_per_row = 256;
	area.format = B_RGB32;
	uint32 areaId = 0;
	status_t areaStatus = sPresent->import_buffer(&area, &areaId);
#ifdef CURSOR_TEST_HOST
	// On a Linux host the accelerant and the test see different errno
	// values behind B_NOT_SUPPORTED (glibc's and Haiku's); any refusal.
	CHECK(areaStatus != B_OK, "an area buffer was imported");
#else
	CHECK(areaStatus == B_NOT_SUPPORTED,
		"an area buffer: %#x, not B_NOT_SUPPORTED", (unsigned)areaStatus);
#endif
#endif

	const uint32 a = ImportBuffer(), b = ImportBuffer();
	const NvKmsSurfaceHandle frameBuffer = Shown();
	CHECK(frameBuffer != 0, "no frame buffer on screen before flipping");

	// A flip completes when the display says so.
	size_t flips = FlipCount();
	gpu_flip_params params = FlipParams(1);
	CHECK(sPresent->flip(0, 0, a, &params) == B_OK, "flip a");
	CHECK(FlipCount() == flips + 1, "flip a did not reach NVKMS");
	const NvKmsSurfaceHandle surfaceA = SurfaceOf(flips);
	ExpectNoEvent("flip a before the display finished it");

	// One flip in flight per plane.
	params = FlipParams(2);
	CHECK(sPresent->flip(0, 0, b, &params) == B_BUSY,
		"a second flip while one is in flight was not B_BUSY");

	CompleteFlip();
	ExpectEvent(B_GPU_EVENT_FLIP_COMPLETE, 1, 0, "flip a completed");
	ExpectNoEvent("after flip a: nothing to release (the frame buffer)");

	params = FlipParams(2);
	CHECK(sPresent->flip(0, 0, b, &params) == B_OK, "flip b");
	CompleteFlip();
	ExpectEvent(B_GPU_EVENT_FLIP_COMPLETE, 2, 0, "flip b completed");
#ifdef NV_PRESENT_V2
	ExpectEvent(B_GPU_EVENT_BUFFER_RELEASED, 1, a, "a released by flip b");
#endif

#ifdef NV_PRESENT_V2
	// Mailbox: c goes to NVKMS; d waits behind it; e replaces d.
	const uint32 c = ImportBuffer(), d = ImportBuffer(), e = ImportBuffer();
	flips = FlipCount();
	params = FlipParams(3, B_GPU_FLIP_VSYNC | B_GPU_FLIP_MAILBOX);
	CHECK(sPresent->flip(0, 0, c, &params) == B_OK, "mailbox flip c");
	params = FlipParams(4, B_GPU_FLIP_VSYNC | B_GPU_FLIP_MAILBOX);
	CHECK(sPresent->flip(0, 0, d, &params) == B_OK,
		"mailbox flip d behind c");
	CHECK(FlipCount() == flips + 1,
		"d reached NVKMS while c was still with it");
	ExpectNoEvent("d waiting");
	params = FlipParams(5, B_GPU_FLIP_VSYNC | B_GPU_FLIP_MAILBOX);
	CHECK(sPresent->flip(0, 0, e, &params) == B_OK, "mailbox flip e");
	ExpectEvent(B_GPU_EVENT_DISCARDED, 4, d, "d replaced by e");
	CompleteFlip();
	ExpectEvent(B_GPU_EVENT_FLIP_COMPLETE, 3, 0, "c completed");
	ExpectEvent(B_GPU_EVENT_BUFFER_RELEASED, 2, b, "b released by c");
	CHECK(FlipCount() == flips + 2, "e was not flipped after c completed");
	CompleteFlip();
	ExpectEvent(B_GPU_EVENT_FLIP_COMPLETE, 5, 0, "e completed");
	ExpectEvent(B_GPU_EVENT_BUFFER_RELEASED, 3, c, "c released by e");

	// A flip waiting for rendering is replaced by a mailbox flip at once.
	int rendering = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	flips = FlipCount();
	params = FlipParams(6);
	params.wait_fd = rendering;
	CHECK(sPresent->flip(0, 0, a, &params) == B_OK, "flip a waiting");
	CHECK(FlipCount() == flips, "a reached NVKMS before rendering finished");
	params = FlipParams(7, B_GPU_FLIP_VSYNC | B_GPU_FLIP_MAILBOX);
	CHECK(sPresent->flip(0, 0, b, &params) == B_OK,
		"mailbox flip b over a waiting a");
	ExpectEvent(B_GPU_EVENT_DISCARDED, 6, a, "waiting a replaced by b");
	CHECK(FlipCount() == flips + 1, "b did not reach NVKMS");
	eventfd_write(rendering, 1);	// a's rendering ends: nothing happens
	CompleteFlip();
	ExpectEvent(B_GPU_EVENT_FLIP_COMPLETE, 7, 0, "b completed");
	ExpectEvent(B_GPU_EVENT_BUFFER_RELEASED, 5, e, "e released by b");
	ExpectNoEvent("after b");
	CHECK(FlipCount() == flips + 1, "the discarded a was flipped");
	close(rendering);

	// The same buffer again: no release until it leaves the screen.
	params = FlipParams(8);
	CHECK(sPresent->flip(0, 0, b, &params) == B_OK, "b again");
	CompleteFlip();
	ExpectEvent(B_GPU_EVENT_FLIP_COMPLETE, 8, 0, "b again completed");
	ExpectNoEvent("b flipped onto itself");
	sPresent->release_buffer(c);
	sPresent->release_buffer(d);
	sPresent->release_buffer(e);
#endif

	// A flip waiting for its wait_fd goes to NVKMS once it is readable.
	int rendering2 = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	flips = FlipCount();
	params = FlipParams(9);
	params.wait_fd = rendering2;
	CHECK(sPresent->flip(0, 0, a, &params) == B_OK, "flip a after rendering");
	usleep(50000);
	CHECK(FlipCount() == flips, "a flipped before its rendering finished");
	eventfd_write(rendering2, 1);
	for (int i = 0; i < 200 && FlipCount() == flips; i++)
		usleep(5000);
	CHECK(FlipCount() == flips + 1, "a not flipped once rendering finished");
	close(rendering2);
	CompleteFlip();
	ExpectEvent(B_GPU_EVENT_FLIP_COMPLETE, 9, 0, "a after rendering completed");
#ifdef NV_PRESENT_V2
	ExpectEvent(B_GPU_EVENT_BUFFER_RELEASED, 8, b, "b released by a");
#endif
	CHECK(Shown() == surfaceA, "a is not on screen");

	// Released while shown: unregistered once it leaves the screen.
	size_t surfaces;
	{
		std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
		surfaces = sKernel.surfaces.size();
	}
	CHECK(sPresent->release_buffer(a) == B_OK, "release a while shown");
	{
		std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
		CHECK(sKernel.surfaces.size() == surfaces,
			"a unregistered while still on screen");
	}

	// disable_plane() of the main layer: app_server's frame buffer again
	// (Renga's step 3b ends a full-screen scanout this way).
	CHECK(sPresent->disable_plane(0, 0) == B_OK, "disable_plane of the main layer");
	CHECK(Shown() == frameBuffer, "the frame buffer is not back on screen");
#ifdef NV_PRESENT_V2
	ExpectEvent(B_GPU_EVENT_BUFFER_RELEASED, 9, a, "a released by disable_plane");
#endif
	{
		std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
		CHECK(sKernel.surfaces.size() == surfaces - 1,
			"released a not unregistered after leaving the screen");
	}
	CHECK(sPresent->disable_plane(0, 0) == B_OK,
		"disable_plane with the frame buffer already shown");
	sPresent->release_buffer(b);
}


#ifdef NV_PRESENT_SYNCOBJ
static int MakeSyncobj(int id)
{
	int fd = __real_open("/dev/null", O_RDWR | O_CLOEXEC);
	std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
	sKernel.syncobjFiles[fd] = id;
	return fd;
}

// The test's "GPU" signals point `point` of sync object `id`.
static void SignalSyncobj(int id, NvU64 point)
{
	std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
	for (auto it = sKernel.syncobjWaits.begin(); it != sKernel.syncobjWaits.end();) {
		if (it->id == id && it->point <= point) {
			eventfd_write(it->fd, 1);
			close(it->fd);
			it = sKernel.syncobjWaits.erase(it);
		} else
			++it;
	}
}

static bool Signalled(int id, NvU64 point)
{
	std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
	for (const auto &it : sKernel.syncobjSignals) {
		if (it.first == id && it.second == point)
			return true;
	}
	return false;
}

static void TestSyncobjPoints()
{
	gpu_present_caps caps {};
	sPresent->get_caps(0, &caps);
	CHECK((caps.flags & B_GPU_PRESENT_SYNCOBJ) != 0,
		"/dev/syncobj opened but no B_GPU_PRESENT_SYNCOBJ: %#x", caps.flags);

	const uint32 a = ImportBuffer(), b = ImportBuffer(), c = ImportBuffer();
	const int acquire = MakeSyncobj(1), release = MakeSyncobj(2);

	// a waits for point 5 of the acquire timeline; its release is point 7.
	size_t flips = FlipCount();
	gpu_flip_params params = FlipParams(20);
	params.acquire_syncobj = acquire;
	params.acquire_point = 5;
	params.release_syncobj = release;
	params.release_point = 7;
	CHECK(sPresent->flip(0, 0, a, &params) == B_OK, "flip a on sync objects");
	usleep(50000);
	CHECK(FlipCount() == flips, "a flipped before its acquire point");
	SignalSyncobj(1, 4);
	usleep(50000);
	CHECK(FlipCount() == flips, "a flipped at an earlier point");
	SignalSyncobj(1, 5);
	for (int i = 0; i < 200 && FlipCount() == flips; i++)
		usleep(5000);
	CHECK(FlipCount() == flips + 1, "a not flipped at its acquire point");
	CompleteFlip();
	ExpectEvent(B_GPU_EVENT_FLIP_COMPLETE, 20, 0, "a completed");
	CHECK(!Signalled(2, 7), "a's release point signalled while a is shown");

	// b replaces a: a's release point (7) is signalled.
	params = FlipParams(21);
	params.release_syncobj = release;
	params.release_point = 8;
	CHECK(sPresent->flip(0, 0, b, &params) == B_OK, "flip b");
	CompleteFlip();
	ExpectEvent(B_GPU_EVENT_FLIP_COMPLETE, 21, 0, "b completed");
	ExpectEvent(B_GPU_EVENT_BUFFER_RELEASED, 20, a, "a released");
	CHECK(Signalled(2, 7), "a's release point not signalled when a left the screen");

	// A mailbox flip waiting behind one with NVKMS, replaced: its release
	// point is signalled too, so its client never waits forever.
	params = FlipParams(22);
	CHECK(sPresent->flip(0, 0, a, &params) == B_OK, "flip a again");
	params = FlipParams(23, B_GPU_FLIP_VSYNC | B_GPU_FLIP_MAILBOX);
	params.release_syncobj = release;
	params.release_point = 9;
	CHECK(sPresent->flip(0, 0, c, &params) == B_OK, "mailbox c behind a");
	params = FlipParams(24, B_GPU_FLIP_VSYNC | B_GPU_FLIP_MAILBOX);
	CHECK(sPresent->flip(0, 0, b, &params) == B_OK, "mailbox b replacing c");
	ExpectEvent(B_GPU_EVENT_DISCARDED, 23, c, "c discarded");
	CHECK(Signalled(2, 9), "discarded c's release point not signalled");
	CompleteFlip();
	ExpectEvent(B_GPU_EVENT_FLIP_COMPLETE, 22, 0, "a completed");
	ExpectEvent(B_GPU_EVENT_BUFFER_RELEASED, 21, b, "b released by a");
	CHECK(Signalled(2, 8), "b's release point not signalled");
	CompleteFlip();
	ExpectEvent(B_GPU_EVENT_FLIP_COMPLETE, 24, 0, "b completed");
	ExpectEvent(B_GPU_EVENT_BUFFER_RELEASED, 22, a, "a released by b");

	// Two ways of waiting: refused.
	int rendering = eventfd(0, EFD_CLOEXEC);
	params = FlipParams(25);
	params.wait_fd = rendering;
	params.acquire_syncobj = acquire;
	CHECK(sPresent->flip(0, 0, a, &params) == B_BAD_VALUE,
		"wait_fd and acquire_syncobj together were accepted");
	close(rendering);

	CHECK(sPresent->disable_plane(0, 0) == B_OK, "disable_plane");
	ExpectEvent(B_GPU_EVENT_BUFFER_RELEASED, 24, b, "b released by disable_plane");
	sPresent->release_buffer(a);
	sPresent->release_buffer(b);
	sPresent->release_buffer(c);
	{
		std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
		CHECK(sKernel.syncobjHandles.empty(), "%zu sync object handles left",
			sKernel.syncobjHandles.size());
		sKernel.syncobjFiles.clear();
	}
	__real_close(acquire);
	__real_close(release);
}
#endif


// Renga's step 3c: app_server flips each output's own surface, with the
// output number as the head; one output's flips, completions and
// disable_plane() must leave the other's alone.
static void TestTwoOutputs()
{
	auto mh = (const multi_head_hooks*)get_accelerant_hook(B_MULTI_HEAD_HOOKS,
		nullptr);
	CHECK(mh != nullptr && mh->count_outputs() == 2, "two outputs");
	if (mh == nullptr || mh->count_outputs() != 2)
		return;
	display_mode modes[8];
	CHECK(mh->mode_count(1) >= 1 && mh->mode_count(1) <= 8
		&& mh->get_mode_list(1, modes) == B_OK, "output 1's modes");
	CHECK(mh->set_output_mode(1, &modes[0]) == B_OK, "output 1 on");
	const NvKmsSurfaceHandle fb1 = Shown(NVKMS_MAIN_LAYER, 1);
	CHECK(fb1 != 0, "output 1 shows no frame buffer");
	const NvKmsSurfaceHandle fb0 = Shown(NVKMS_MAIN_LAYER, 0);

	gpu_present_caps caps {};
	CHECK(sPresent->get_caps(1, &caps) == B_OK, "caps of output 1");
	CHECK(sPresent->get_caps(2, &caps) == B_BAD_VALUE, "caps of output 2");

	const uint32 a = ImportBuffer(), b = ImportBuffer(), c = ImportBuffer();
	gpu_flip_params params = FlipParams(50);
	CHECK(sPresent->flip(0, 0, a, &params) == B_OK, "flip a on output 0");
	params = FlipParams(51);
	CHECK(sPresent->flip(1, 0, b, &params) == B_OK,
		"flip b on output 1 behind output 0's flip");
	CHECK(FlipCount(1) == 1, "output 1's flip not on hardware head 1");
	params = FlipParams(52);
	CHECK(sPresent->flip(2, 0, c, &params) == B_BAD_VALUE, "flip on output 2");

	// Head 1 finishes first; its event names output 1 and head 0's flip
	// stays pending.
	CompleteFlip(NVKMS_MAIN_LAYER, 1);
	ExpectEventOn(1, B_GPU_EVENT_FLIP_COMPLETE, 51, 0, "b completed");
	ExpectNoEvent("output 0's flip completed with output 1's");
	params = FlipParams(53);
	CHECK(sPresent->flip(0, 0, c, &params) == B_BUSY,
		"output 0 took a second flip while its first was pending");
	CompleteFlip(NVKMS_MAIN_LAYER, 0);
	ExpectEventOn(0, B_GPU_EVENT_FLIP_COMPLETE, 50, 0, "a completed");
	CHECK(Shown(NVKMS_MAIN_LAYER, 0) != fb0 && Shown(NVKMS_MAIN_LAYER, 1) != fb1
		&& Shown(NVKMS_MAIN_LAYER, 0) != Shown(NVKMS_MAIN_LAYER, 1),
		"a and b not each on their own output");

	// Output 1 back to its frame buffer; output 0 keeps a.
	const NvKmsSurfaceHandle shown0 = Shown(NVKMS_MAIN_LAYER, 0);
	const size_t flips0 = FlipCount(0);
	CHECK(sPresent->disable_plane(1, 0) == B_OK, "disable_plane on output 1");
	CHECK(Shown(NVKMS_MAIN_LAYER, 1) == fb1, "output 1 not back on its frame buffer");
	CHECK(Shown(NVKMS_MAIN_LAYER, 0) == shown0 && FlipCount(0) == flips0,
		"disable_plane on output 1 touched output 0");
#ifdef NV_PRESENT_V2
	ExpectEventOn(1, B_GPU_EVENT_BUFFER_RELEASED, 51, b, "b released");
#endif
	ExpectNoEvent("an event for output 0 after output 1's disable_plane");

	// Output 1 off: no head, and output 0 untouched.
	CHECK(mh->set_output_mode(1, nullptr) == B_OK, "output 1 off");
	params = FlipParams(54);
	CHECK(sPresent->flip(1, 0, b, &params) == B_BAD_VALUE, "flip on an output that is off");
	CHECK(Shown(NVKMS_MAIN_LAYER, 0) == shown0, "output 1 off changed output 0");

	CHECK(sPresent->disable_plane(0, 0) == B_OK, "disable_plane on output 0");
	CHECK(Shown(NVKMS_MAIN_LAYER, 0) == fb0, "output 0 not back on its frame buffer");
#ifdef NV_PRESENT_V2
	ExpectEventOn(0, B_GPU_EVENT_BUFFER_RELEASED, 50, a, "a released");
#endif
	for (uint32 id : {a, b, c})
		CHECK(sPresent->release_buffer(id) == B_OK, "release %u", id);
	ExpectNoEvent("after the two-output test");
}


#ifdef NV_PRESENT_V2
// The modeset descriptor breaks (the GPU is gone): a pipe whose writer is
// closed reports POLLHUP without POLLIN. UNVERIFIED that Quasar's kernel
// reports a lost GPU this way; this checks what NvPresent does then.
static void TestDeviceLost()
{
	const uint32 a = ImportBuffer();
	gpu_flip_params params = FlipParams(30);
	CHECK(sPresent->flip(0, 0, a, &params) == B_OK, "flip a before the loss");
	CompleteFlip();
	ExpectEvent(B_GPU_EVENT_FLIP_COMPLETE, 30, 0, "a completed");

	int ends[2];
	CHECK(pipe(ends) == 0, "pipe");
	{
		std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
		CHECK(dup2(ends[0], sKernel.kmsEventFd) >= 0, "dup2 over the modeset fd");
	}
	__real_close(ends[0]);
	__real_close(ends[1]);
	// The event thread is in poll() on the old descriptor, which replacing
	// it does not wake (on hardware the kernel wakes it). A vblank request
	// wakes the thread, and its next poll() sees the broken descriptor.
	sPresent->request_vblank(0, false);

	gpu_present_event event = NextEvent();
	CHECK(event.type == B_GPU_EVENT_DEVICE_LOST, "event type %u, not device lost",
		event.type);
	params = FlipParams(31);
	CHECK(sPresent->flip(0, 0, a, &params) != B_OK, "a flip after the loss worked");
	gpu_buffer_desc desc {};
	desc.handle_type = B_GPU_BUFFER_FD;
	desc.handle = MakeBuffer(1920, 1080);
	desc.width = 1920;
	desc.height = 1080;
	desc.bytes_per_row = 1920 * 4;
	desc.format = B_RGB32;
	uint32 id = 0;
	CHECK(sPresent->import_buffer(&desc, &id) != B_OK,
		"an import after the loss worked");
	close(desc.handle);
	CHECK(sPresent->release_buffer(a) == B_OK, "release_buffer after the loss");
}
#endif


int main()
{
	FakeKernel &k = sKernel;
	k.presentMode = true;
	// A second display (output 1) for TestTwoOutputs().
	k.mst = true;
	k.mstDpys = {0x10};
	k.mstAddress[0x10] = "1.1";
	Hooks h;
	h.Load();
	int devFd = open("/dev/null", O_RDWR);
	if (h.init(devFd) != B_OK) {
		fprintf(stderr, "FAIL: init_accelerant\n");
		return 1;
	}
	SetDisplayMode(h);
	sPresent = (const gpu_present_hooks*)get_accelerant_hook(
		B_GPU_PRESENT_HOOKS, nullptr);
	CHECK(sPresent != nullptr, "no GPU presentation table");
	if (sPresent == nullptr)
		return 1;
	printf("GpuPresent version %u (%s)\n", (unsigned)sPresent->version,
#ifdef NV_PRESENT_SYNCOBJ
		"with sync objects"
#else
		"no sync objects"
#endif
		);

	TestFlips();
#ifdef NV_PRESENT_SYNCOBJ
	TestSyncobjPoints();
#endif
	TestTwoOutputs();
#ifdef NV_PRESENT_V2
	TestDeviceLost();
#endif

	h.uninit();
	close(devFd);
	{
		std::lock_guard<std::recursive_mutex> lock(k.lock);
		for (NvHandle handle : sTestMemory)
			k.objects.erase(handle);
		for (auto &[fd, handle] : k.exportedFds)
			CHECK(false, "exported descriptor %d left open", fd);
	}
	CHECK(k.surfaces.empty(), "%zu NVKMS surfaces left after uninit", k.surfaces.size());
	CHECK(k.mappings.empty(), "%zu RM mappings left after uninit", k.mappings.size());
	CHECK(k.objects.empty(), "%zu RM objects left after uninit", k.objects.size());

	if (sFailures != 0) {
		fprintf(stderr, "%d check(s) failed\n", sFailures);
		return 1;
	}
	printf("all checks passed\n");
	return 0;
}
