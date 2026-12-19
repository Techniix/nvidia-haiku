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
 * Cost: the request stays for as long as the semaphore exists, so the
 * thread wakes at every vblank, 60 to 240 times a second, for two system
 * calls, as Haiku's other drivers take a vblank interrupt. Making the
 * request only while someone waits would need a look for waiters every
 * few milliseconds to keep the first wait after an idle moment within a
 * frame: Renga's frame pacer waits up to two frames (at least 50 ms)
 * before it copies anyway, and a request made 100 ms late put that delay
 * on the first keystroke after idle. The semaphore exists only with the
 * vertical_retrace setting on.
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

	// How long the thread sleeps at most, and how often a refused request
	// is tried again.
	static const bigtime_t kPoll = 100000;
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
