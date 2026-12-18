#pragma once

/*
 * The vertical retrace semaphore (B_ACCELERANT_RETRACE_SEMAPHORE) on NVKMS.
 *
 * Haiku's drivers release their retrace semaphore from the vblank interrupt,
 * once per waiting thread, so a wait ends at the next retrace and nothing
 * accumulates while nobody waits. app_server waits on it for
 * BScreen::WaitForRetrace(), and Renga's tear-free drawing (M-30, the frame
 * pacer in src/servers/app/drawing/FramePacer.cpp) waits on it with a
 * one-frame timeout before copying a finished frame to the screen, so the
 * copy runs ahead of the scanout.
 *
 * NVKMS has no kernel semaphore; it reports vblanks through
 * NVKMS_IOCTL_NOTIFY_VBLANK on a descriptor of the modeset device, which
 * Quasar's NVKMS can repeat at every vblank (NvKmsNotifyVblankRequest::
 * repeat) and its kernel side counts (NV_HAIKU_KMS_TAKE_UNICAST_EVENTS), as
 * NvPresent uses them. A thread here waits on that descriptor and releases
 * the semaphore once per waiter at each vblank.
 *
 * Idle cost: a repeating request wakes the thread at every vblank, 60 to 240
 * times a second. So the request is made only while someone waits: without
 * one, the thread looks at the semaphore's waiters every kIdlePoll and makes
 * no request; it drops the request once nobody has waited for kIdleAfter. A
 * wait that starts while there is no request ends by its own timeout, as on
 * a driver without the semaphore; the frame pacer then copies at once, so
 * the first frames of an animation after an idle moment can tear.
 */

#include <atomic>
#include <thread>

#include <OS.h>

#include <NvKmsApi.h>
#include <NvKmsDevice.h>


class NvRetrace {
public:
	struct Context {
		NvKmsApi *kms;
		NvKmsDevice *kmsDev;
		NvKmsDispHandle disp;
		// The hardware head whose retrace is reported: the classic
		// display's. With several displays only that one's copy is timed.
		NvU32 head;
	};

	// Throws std::system_error when the semaphore or thread can't be made.
	explicit NvRetrace(const Context &context);
	~NvRetrace();

	NvRetrace(const NvRetrace&) = delete;
	NvRetrace &operator=(const NvRetrace&) = delete;

	sem_id Semaphore() const { return fSem; }

	static const bigtime_t kIdlePoll = 100000;
	static const bigtime_t kIdleAfter = 1000000;
	// With waiters and a request but no vblank for this long (a mode set
	// may have dropped NVKMS's request, UNVERIFIED), the request is made
	// again.
	static const bigtime_t kRearmAfter = 250000;

private:
	void Thread();
	int Arm();
	void Wake();

	Context fContext;
	sem_id fSem = -1;
	int fWakeFd = -1;
	std::atomic<bool> fQuit {false};
	std::thread fThread;
};
