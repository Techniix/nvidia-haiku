/*
 * The vertical retrace semaphore on NVKMS; see NvRetrace.h.
 *
 * Status: built and tested against the fake kernel of
 * tests/accelerant-cursor; that NVKMS keeps a repeating vblank request
 * across a mode set, and the timing on the card, are UNVERIFIED.
 */

#include "NvRetrace.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>
#include <sys/eventfd.h>	// libroot since Renga 0b53eaf9
#include <sys/ioctl.h>

#include <system_error>

#include "nvkms-haiku.h"


NvRetrace::NvRetrace(const Context &context)
	:
	fContext(context)
{
	fSem = create_sem(0, "nvidia retrace");
	if (fSem < 0)
		throw std::system_error(ENOMEM, std::generic_category());
	fWakeFd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	if (fWakeFd < 0) {
		int error = errno;
		delete_sem(fSem);
		throw std::system_error(error, std::generic_category());
	}
	try {
		fThread = std::thread(&NvRetrace::Thread, this);
	} catch (...) {
		close(fWakeFd);
		delete_sem(fSem);
		throw;
	}
}


NvRetrace::~NvRetrace()
{
	fQuit = true;
	Wake();
	if (fThread.joinable())
		fThread.join();
	close(fWakeFd);
	// Anyone still waiting gets B_BAD_SEM_ID, as from a driver going away.
	delete_sem(fSem);
}


void
NvRetrace::Wake()
{
	eventfd_write(fWakeFd, 1);
}


// A repeating vblank request on the head: a fresh open of the modeset
// device used only as the event's target, as NvPresent::ArmVblank() does.
// -1 when NVKMS refuses (no mode on the head).
int
NvRetrace::Arm()
{
	int fd = open("/dev/" NVIDIA_MODESET_DEVICE_NAME, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return -1;

	NvKmsNotifyVblankParams params {};
	params.request.deviceHandle = fContext.kmsDev->Get();
	params.request.dispHandle = fContext.disp;
	params.request.head = fContext.head;
	params.request.unicastEvent.fd = fd;
	params.request.repeat = NV_TRUE;
	if (fContext.kms->Control(NVKMS_IOCTL_NOTIFY_VBLANK, &params,
			sizeof(params)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}


void
NvRetrace::Thread()
{
	int vblankFd = -1;
	bigtime_t lastWaiter = 0;
	bigtime_t lastVblank = 0;
	bool armFailed = false;

	while (!fQuit) {
		pollfd fds[2] = {
			{fWakeFd, POLLIN, 0},
			{vblankFd, POLLIN, 0},
		};
		const int timeoutMs = (int)(kIdlePoll / 1000);
		if (poll(fds, vblankFd >= 0 ? 2 : 1, timeoutMs) < 0) {
			if (errno == EINTR)
				continue;
			debug_printf("[!] nvidia_gsp: retrace: poll failed (%s)\n",
				strerror(errno));
			break;
		}
		if ((fds[0].revents & POLLIN) != 0) {
			eventfd_t value;
			eventfd_read(fWakeFd, &value);
			continue;
		}

		bool vblank = false;
		if (vblankFd >= 0
				&& (fds[1].revents & (POLLIN | POLLERR | POLLHUP)) != 0) {
			nv_haiku_kms_unicast_events taken {};
			if (ioctl(vblankFd, NV_HAIKU_KMS_TAKE_UNICAST_EVENTS, &taken,
					sizeof(taken)) != 0) {
				// The descriptor is broken: request again when needed.
				close(vblankFd);
				vblankFd = -1;
			} else
				vblank = taken.count > 0;
		}

		const bigtime_t now = system_time();
		int32 count = 0;
		if (get_sem_count(fSem, &count) != B_OK)
			break;
		if (count > 0) {
			// A waiter timed out between the count and a release: take
			// the release back, or the next wait would not wait.
			acquire_sem_etc(fSem, count, B_RELATIVE_TIMEOUT, 0);
			count = 0;
		}
		if (count < 0)
			lastWaiter = now;

		if (vblank) {
			lastVblank = now;
			if (count < 0)
				release_sem_etc(fSem, -count, B_DO_NOT_RESCHEDULE);
		}

		if (vblankFd >= 0) {
			if (now - lastWaiter >= kIdleAfter) {
				close(vblankFd);
				vblankFd = -1;
			} else if (count < 0 && now - lastVblank >= kRearmAfter) {
				close(vblankFd);
				vblankFd = -1;
			}
		}
		if (vblankFd < 0 && count < 0) {
			vblankFd = Arm();
			lastVblank = now;
			if (vblankFd < 0 && !armFailed) {
				debug_printf("[!] nvidia_gsp: retrace: NVKMS refused vblank "
					"events on head %" B_PRIu32 "; retrace waits time out\n",
					(uint32)fContext.head);
			}
			armFailed = vblankFd < 0;
		}
	}

	if (vblankFd >= 0)
		close(vblankFd);
}
