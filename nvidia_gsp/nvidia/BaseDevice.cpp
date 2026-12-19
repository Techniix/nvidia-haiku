#include "BaseDevice.h"
#include "Device.h"
#include "DrmRenderNode.h"
#include "Driver.h"
#include "Syncobj.h"
#include "os-haiku-misc.h"

#include <new>

#include <sys/ioccom.h>

#include <KernelExport.h>
#include <device/graphic_driver.h>

#include <StackOrHeapArray.h>
#include <util/AutoLock.h>
#include <team.h>
#include <vm/vm.h>
#include <fs/fd.h>	// struct file_descriptor, C linkage since Renga 0b53eaf9
#include <fs/select_sync_pool.h>

#include <kernel.h>

#include <AutoDeleter.h>
#include <nvos.h>
#include <nv_escape.h>
#include <ctrl/ctrla06f/ctrla06fgpfifo.h>
#include <AutoDeleterOS.h>

#define CHECK_RET(err) {status_t _err = (err); if (_err < B_OK) return _err;}


NvHaikuBaseDevice::NvHaikuBaseDevice()
{
	NV_HAIKU_TRACE("+NvHaikuBaseDevice()\n");

	fNvState.os_state = this;
	fRcTimerCondition.Init(this, "nvidia rc timer");
}


// Linux runs rm_run_rc_callback() from a kernel timer every second and
// stops re-arming it when the callback fails (the GPU is gone, or RM has
// disabled the timer). Here a thread does the same: the callback only
// try-locks RM's GPU lock and semaphore (osRun1HzCallbacksNow), so it
// never waits on a lock that StopRcTimer()'s caller holds, and joining the
// thread cannot deadlock.
int NvHaikuBaseDevice::StartRcTimer()
{
	if (fNvState.rc_timer_enabled)
		return -1;

	fRcTimerQuit = false;
	fRcTimerThread = spawn_kernel_thread(&RcTimerEntry, "nvidia rc timer",
		B_NORMAL_PRIORITY, this);
	if (fRcTimerThread < B_OK) {
		dprintf("nvidia_gsp: can't spawn the rc timer thread: %s\n",
			strerror(fRcTimerThread));
		fRcTimerThread = -1;
		return -1;
	}
	fNvState.rc_timer_enabled = 1;
	resume_thread(fRcTimerThread);
	return 0;
}


int NvHaikuBaseDevice::StopRcTimer()
{
	if (!fNvState.rc_timer_enabled)
		return -1;

	fNvState.rc_timer_enabled = 0;
	{
		InterruptsSpinLocker locker(&fRcTimerLock);
		fRcTimerQuit = true;
		fRcTimerCondition.NotifyAll();
	}
	status_t result;
	wait_for_thread(fRcTimerThread, &result);
	fRcTimerThread = -1;
	return 0;
}


status_t NvHaikuBaseDevice::RcTimerEntry(void *arg)
{
	static_cast<NvHaikuBaseDevice*>(arg)->RcTimerLoop();
	return B_OK;
}


void NvHaikuBaseDevice::RcTimerLoop()
{
	for (;;) {
		{
			InterruptsSpinLocker locker(&fRcTimerLock);
			if (fRcTimerQuit)
				return;
			ConditionVariableEntry entry;
			fRcTimerCondition.Add(&entry);
			locker.Unlock();
			entry.Wait(B_RELATIVE_TIMEOUT, 1000000);
		}
		if (fRcTimerQuit)
			return;
		if (rm_run_rc_callback(nullptr, &fNvState) != NV_OK)
			return;
	}
}

NvHaikuBaseDevice::~NvHaikuBaseDevice()
{
	NV_HAIKU_TRACE("-NvHaikuBaseDevice()\n");
	// RM stops it when it disables the adapter; never leave the thread
	// running on freed state.
	StopRcTimer();
	for (I2cAdapter *&adapter : fI2cAdapters) {
		delete adapter;
		adapter = nullptr;
	}
	mutex_destroy(&fI2cLock);
}


// RM registers one adapter per I2C port when it starts the GPU
// (RmI2cAddGpuPorts) and removes them when it stops it. The pointer is
// only RM's key for the adapter: rm_i2c_transfer() compares it with the
// ones it registered and never reads through it.
void *
NvHaikuBaseDevice::AddI2cAdapter(NvU32 port)
{
	MutexLocker locker(fI2cLock);
	for (I2cAdapter *&slot : fI2cAdapters) {
		if (slot == nullptr) {
			slot = new(std::nothrow) I2cAdapter {port};
			return slot;
		}
	}
	dprintf("[!] nvidia_gsp: no room for I2C port %" B_PRIu32 "\n", (uint32)port);
	return nullptr;
}


void
NvHaikuBaseDevice::RemoveI2cAdapter(void *adapter)
{
	MutexLocker locker(fI2cLock);
	for (I2cAdapter *&slot : fI2cAdapters) {
		if (slot == adapter) {
			delete slot;
			slot = nullptr;
			return;
		}
	}
}


void
NvHaikuBaseDevice::GetI2cAdapters(nv_haiku_i2c_adapters &list)
{
	MutexLocker locker(fI2cLock);
	list.count = 0;
	for (uint32 i = 0; i < NV_HAIKU_I2C_MAX_ADAPTERS; i++) {
		list.port[i] = fI2cAdapters[i] != nullptr
			? fI2cAdapters[i]->port : NV_HAIKU_I2C_NO_PORT;
		if (fI2cAdapters[i] != nullptr)
			list.count = i + 1;
	}
}


status_t
NvHaikuBaseDevice::I2cTransfer(nv_haiku_i2c_transfer &transfer)
{
	if (transfer.adapter >= NV_HAIKU_I2C_MAX_ADAPTERS || transfer.address > 0x7f
		|| transfer.length == 0 || transfer.length > NV_HAIKU_I2C_MAX_DATA
		|| transfer.write > 1)
		return B_BAD_VALUE;
	void *adapter;
	{
		MutexLocker locker(fI2cLock);
		adapter = fI2cAdapters[transfer.adapter];
	}
	if (adapter == nullptr)
		return B_BAD_INDEX;
	// Without fI2cLock: RM takes its own locks here, and holds them when
	// it removes adapters. An adapter removed meanwhile is no longer RM's,
	// and RM refuses the transfer.
	NV_STATUS status = rm_i2c_transfer(nullptr, &fNvState, adapter,
		transfer.write ? NV_I2C_CMD_WRITE : NV_I2C_CMD_READ, transfer.address,
		0, transfer.length, transfer.data);
	return status == NV_OK ? B_OK : B_IO_ERROR;
}


static_assert(offsetof(NvHaikuNvfp, nvfp) == 0,
	"FromNvfp() casts an nvfp to its NvHaikuNvfp");


// Every open RM handle (nvidiactl and the GPUs). FromDescriptor() accepts a
// handle only if it is in this list: the descriptor it is given may belong
// to any driver, and one that answers an unknown op with B_OK could
// otherwise make us trust an arbitrary pointer (as the modeset driver's
// PerOpenDataFromFd() does).
static mutex sHandleListLock = MUTEX_INITIALIZER("nvidia handles");
static DoublyLinkedList<NvHaikuBaseDeviceHandle> sHandleList;


NvHaikuBaseDeviceHandle *
NvHaikuBaseDeviceHandle::FromDescriptor(file_descriptor *descriptor)
{
	if (descriptor == nullptr || descriptor->ops == nullptr
		|| descriptor->ops->fd_ioctl == nullptr) {
		return nullptr;
	}

	// Asked of the descriptor itself, not of its number, which another
	// thread may close and reuse meanwhile.
	NvHaikuBaseDeviceHandle *handle {};
	if (descriptor->ops->fd_ioctl(descriptor,
			(uint32)NV_HAIKU_BASE + NV_HAIKU_GET_COOKIE, &handle,
			sizeof(handle)) < B_OK || handle == nullptr) {
		return nullptr;
	}

	MutexLocker locker(&sHandleListLock);
	for (NvHaikuBaseDeviceHandle *it = sHandleList.First(); it != nullptr;
			it = sHandleList.GetNext(it)) {
		if (it == handle)
			return handle;
	}
	return nullptr;
}

/*!	Freeing a handle cleans up its RM state (rm_cleanup_file_private): it
	takes RM's locks and frees the program's channels, which for a hung
	channel can wait seconds for the GPU. Haiku frees a dead team's
	descriptors when the last reference to the team goes (Team::~Team),
	in whichever thread drops it. If that thread has interrupts disabled
	(a spinlock held), doing all that there could stall the CPU, and RM
	would block with interrupts off: the cleanup goes to the release queue
	instead, and the first time it is logged, for the hardware run (the
	freeze when a process with a hung channel exits, HANDOVER-LOCAL's known
	problem 2). Otherwise it runs at once, as before.
*/
bool
NvHaikuBaseDeviceHandle::DeferFree(void (*destroy)(void *), void *handle)
{
	if (are_interrupts_enabled())
		return false;

	static std::atomic<bool> sLogged {};
	if (!sLogged.exchange(true)) {
		dprintf("nvidia_gsp: a descriptor was freed with interrupts disabled;"
			" its RM cleanup runs on the release queue\n");
	}
	return NvHaikuDriver::Instance().ReleaseQueue().Call(destroy, handle) == B_OK;
}

NvHaikuBaseDeviceHandle::NvHaikuBaseDeviceHandle(NvHaikuBaseDevice *device):
	fDevice(device)
{
	//dprintf("+NvHaikuBaseDeviceHandle\n");

	fNvfp.handle = this;

	MutexLocker locker(&sHandleListLock);
	sHandleList.Add(this);
}

NvHaikuBaseDeviceHandle::~NvHaikuBaseDeviceHandle()
{
	//dprintf("-NvHaikuBaseDeviceHandle\n");

	{
		MutexLocker locker(&sHandleListLock);
		sHandleList.Remove(this);
	}

	// Verbose: the cleanup frees the program's channels; for a hung
	// channel that waits for the GPU, and a freeze there (HANDOVER-LOCAL's
	// known problem 2) leaves the "freeing" line without the "freed" one.
	const bool logCleanup = fAllocatedInRm.load() && nv_haiku_verbose();
	const bigtime_t cleanupStart = system_time();
	if (logCleanup) {
		dprintf("nvidia_gsp: freeing the RM objects of a descriptor of team %"
			B_PRId32 "\n", team_get_current_team_id());
	}
	rm_cleanup_file_private(nullptr, &fDevice->fNvState, &fNvfp.nvfp);
	if (logCleanup) {
		dprintf("nvidia_gsp: freed them in %" B_PRId64 " us\n",
			system_time() - cleanupStart);
	}

	// The free hook: no request can still be running on this descriptor.
	// Objects shared through descriptors or other files live on.
	if (fSyncobjFile != nullptr)
		NvHaikuDriver::Instance().Syncobj()->close_file(fSyncobjFile);
	mutex_destroy(&fSyncobjLock);

    if (fMmapContext.valid)
    {
        if (fMmapContext.page_array != nullptr)
        {
            free(fMmapContext.page_array);
        }
        if (fMmapContext.memArea.pRanges != nullptr)
        {
            free(fMmapContext.memArea.pRanges);
        }
    }
}

/*!	Forwards DRM_IOCTL_SYNCOBJ_* to Renga's syncobj module (R-18), with this
	descriptor's own handle table, so Mesa's DRM syncobj code and libdrm
	work on the descriptor NVK opened. Returns B_DEV_INVALID_IOCTL for any
	other request, or when the module is not available.

	The table is created on first use rather than in the open hook: most
	descriptors (the accelerant's, nvidia-smi style tools) never use sync
	objects, and creating it later changes nothing a program can observe.
*/
status_t NvHaikuBaseDeviceHandle::SyncobjIoctl(uint32 op, void *data, size_t len)
{
	syncobj_module_info *module = NvHaikuDriver::Instance().Syncobj();
	if (module == nullptr || !module->is_syncobj_ioctl(op))
		return B_DEV_INVALID_IOCTL;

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

	// The module copies from and to the caller's buffer itself (user or
	// kernel address, as we got it) and takes the size from op.
	return module->ioctl(file, op, data, len);
}

status_t NvHaikuBaseDeviceHandle::Close()
{
	//dprintf("NvHaikuBaseDeviceHandle::Close()\n");

	fClosed.store(true);

	return B_OK;
}

status_t NvHaikuBaseDeviceHandle::Control(uint32 op, void *data, size_t len)
{
	// Which handle this is, for the driver itself (FromDescriptor()), even
	// after the program closed the descriptor: RM may still hold it (an
	// exported object's GPU descriptor, NV_ESC_REGISTER_FD's control one)
	// and ask about it (nv_match_gpu_os_info()), as a held file on Linux.
	if (op == (uint32)NV_HAIKU_BASE + NV_HAIKU_GET_COOKIE) {
		if (!IS_KERNEL_ADDRESS(data) || len != sizeof(void*))
			return B_DEV_INVALID_IOCTL;
		*(void**)data = this;
		return B_OK;
	}

	if (fClosed.load())
		return EINVAL;

	switch (op) {
		case B_GET_ACCELERANT_SIGNATURE: {
			if (NV_IS_CTL_DEVICE(fDevice->Nv())) {
				return EINVAL;
			}

			CHECK_RET(user_strlcpy((char*)data, "nvidia_gsp.accelerant", len));
			return B_OK;
		}
		default:
			break;
	}

	// DRM_IOCTL_SYNCOBJ_* use Linux's encoding ('d' type, size in the high
	// bits), far above NV_HAIKU_BASE and the NV_ESC_* range, so they cannot
	// be mistaken for RM requests; ask the module before anything else.
	{
		status_t status = SyncobjIoctl(op, data, len);
		if (status != B_DEV_INVALID_IOCTL)
			return status;
	}

	// RM requests in Linux's encoding, from Linux programs under Renguin
	// (GPU item step 2): the command and length come from the request, as
	// Linux's nvidia_ioctl() takes them, and NV_ESC_IOCTL_XFER_CMD carries
	// the larger ones. They reach the NV_ESC_* requests only; Quasar's own
	// (NV_HAIKU_*) keep Quasar's encoding.
	uint32 cmd;
	const bool fromLinux = drm::DecodeLinuxRmRequest(op, cmd, len);
	if (fromLinux) {
		if (cmd == NV_ESC_IOCTL_XFER_CMD) {
			nv_ioctl_xfer_t xfer;
			if (len != sizeof(xfer))
				return EINVAL;
			if (!IS_USER_ADDRESS(data))
				return B_BAD_ADDRESS;
			CHECK_RET(user_memcpy(&xfer, data, sizeof(xfer)));
			cmd = xfer.cmd;
			len = xfer.size;
			data = NvP64_VALUE(xfer.ptr);
			if (len > NV_ABSOLUTE_MAX_IOCTL_SIZE)
				return EINVAL;
		}
	} else {
		if (op < NV_HAIKU_BASE)
			return B_DEV_INVALID_IOCTL;
		cmd = op - NV_HAIKU_BASE;
	}
	//dprintf("NvHaikuBaseDeviceHandle::Control(cmd: %" B_PRIu32 ", len: %" B_PRIu32 ")\n", cmd, len);

	if (!fromLinux) switch (cmd) {
		case NV_HAIKU_GET_GPU_ID: {
			// Which GPU a /dev/graphics/nvidia<N> descriptor is: the
			// accelerant gets one from app_server and finds RM's and
			// NVKMS's device for it from this (NV0000_CTRL_CMD_GPU_GET_ID_INFO_V2).
			if (NV_IS_CTL_DEVICE(fDevice->Nv()))
				return EINVAL;
			if (len != sizeof(uint32) || !IS_USER_ADDRESS(data))
				return EINVAL;
			uint32 gpuId = fDevice->Nv()->gpu_id;
			return user_memcpy(data, &gpuId, sizeof(gpuId));
		}
		case NV_HAIKU_I2C_GET_ADAPTERS: {
			if (NV_IS_CTL_DEVICE(fDevice->Nv()))
				return EINVAL;
			if (len != sizeof(nv_haiku_i2c_adapters) || !IS_USER_ADDRESS(data))
				return EINVAL;
			nv_haiku_i2c_adapters list {};
			fDevice->GetI2cAdapters(list);
			return user_memcpy(data, &list, sizeof(list));
		}
		case NV_HAIKU_I2C_TRANSFER: {
			if (NV_IS_CTL_DEVICE(fDevice->Nv()))
				return EINVAL;
			if (len != sizeof(nv_haiku_i2c_transfer) || !IS_USER_ADDRESS(data))
				return EINVAL;
			nv_haiku_i2c_transfer transfer;
			CHECK_RET(user_memcpy(&transfer, data, sizeof(transfer)));
			CHECK_RET(fDevice->I2cTransfer(transfer));
			if (!transfer.write) {
				CHECK_RET(user_memcpy((uint8*)data + offsetof(nv_haiku_i2c_transfer, data),
					transfer.data, transfer.length));
			}
			return B_OK;
		}
		case NV_HAIKU_MAP: {
			nv_haiku_map_params params;
			if (len != sizeof(params)) {
				dprintf("[!] nvidia_gsp: len != sizeof(params): %" B_PRIuSIZE ", %" B_PRIuSIZE "\n", len, sizeof(params));
				return EINVAL;
			}
			if (!IS_USER_ADDRESS(data)) {
				dprintf("[!] nvidia_gsp: !IS_USER_ADDRESS(data)\n");
				return B_DEV_INVALID_IOCTL;
			}
			CHECK_RET(user_memcpy(&params, data, sizeof(params)));

			if (strnlen(params.name, B_OS_NAME_LENGTH) == B_OS_NAME_LENGTH) {
				dprintf("[!] nvidia_gsp: strnlen(params.name, B_OS_NAME_LENGTH) == B_OS_NAME_LENGTH\n");
				return EINVAL;
			}

			if (!fMmapContext.valid) {
				dprintf("[!] nvidia_gsp: !fMmapContext.valid\n");
				return EINVAL;
			}

			// User address specifications only. B_EXACT_ADDRESS maps at the
			// caller's address (Vulkan placed maps, VK_EXT_map_memory_placed):
			// the range must be free, page aligned and in user space; nothing
			// already mapped there is replaced (the caller frees its own
			// reservation first).
			void *baseAddress {};
			switch (params.addressSpec) {
				case B_ANY_ADDRESS:
				case B_RANDOMIZED_ANY_ADDRESS:
					break;
				case B_EXACT_ADDRESS:
					if (!IS_USER_ADDRESS(params.address)
						|| (addr_t)params.address % B_PAGE_SIZE != 0) {
						return B_BAD_ADDRESS;
					}
					baseAddress = params.address;
					break;
				default:
					return EINVAL;
			}

			// B_SHARED_AREA: a fork() must share these mappings, as a
			// MAP_SHARED mmap() of the device is shared on Linux. Without
			// it fork() copies the area copy-on-write: the kernel puts an
			// anonymous cache over the parent's device memory and makes the
			// parent's mapping read-only, so the parent's next write (a
			// doorbell, a GPFIFO entry, a push buffer) lands in a private
			// RAM page the GPU never reads. The first fork on the RTX 5070
			// (tests/vk-external-share, 2026-12-19) left the parent's channel
			// waiting forever, and the machine froze.
			const uint32 userProtection = B_SHARED_AREA
				| (params.protection & (B_USER_PROTECTION | B_CLONEABLE_AREA));

			AreaDeleter area;
			if (NV_IS_CTL_DEVICE(fDevice->Nv())) {
				auto alloc = static_cast<nv_alloc_t*>(fMmapContext.alloc);
				// The clone covers the whole allocation and the mapping
				// starts page_index pages into it, so an exact address is
				// only meaningful for a mapping from its first page.
				if (params.addressSpec == B_EXACT_ADDRESS
					&& fMmapContext.page_index != 0) {
					return EINVAL;
				}
				area_id srcArea = alloc->area.Get();
				area.SetTo(vm_clone_area(
					team_get_current_team_id(),
					params.name,
					&baseAddress,
					params.addressSpec,
					userProtection,
					REGION_NO_PRIVATE_MAP,
					srcArea,
					true
				));
				CHECK_RET(area.Get());
				params.address = (uint8*)baseAddress + fMmapContext.page_index * B_PAGE_SIZE;
				uint32 haikuCacheType = to_haiku_cache_type(alloc->cacheType);
				vm_set_area_memory_type(area.Get(), alloc->physBase, haikuCacheType);
			} else {
				if (fMmapContext.memArea.numRanges == 0 || fMmapContext.memArea.numRanges > (uint64)UINT32_MAX) {
					dprintf("[!] nvidia_gsp: fMmapContext.memArea is invalid, numRanges: %" B_PRIu64 "\n", (uint64)fMmapContext.memArea.numRanges);
					return EINVAL;
				}
				if (fMmapContext.memArea.numRanges == 1) {
					area.SetTo(vm_map_physical_memory(
						team_get_current_team_id(),
						params.name,
						&baseAddress,
						params.addressSpec,
						fMmapContext.memArea.pRanges[0].size,
						userProtection,
						fMmapContext.memArea.pRanges[0].start,
						false
					));
				} else {
					area.SetTo(vm_map_physical_memory_vecs(
						team_get_current_team_id(),
						params.name,
						&baseAddress,
						params.addressSpec,
						nullptr,
						userProtection,
						(generic_io_vec*)fMmapContext.memArea.pRanges,
						(uint32)fMmapContext.memArea.numRanges
					));
				}
				CHECK_RET(area.Get());
				params.address = baseAddress;
				phys_addr_t basePhysAddr = fMmapContext.memArea.pRanges[0].start;
				uint32 haikuCacheType = to_haiku_cache_type(fMmapContext.caching);
				vm_set_area_memory_type(area.Get(), basePhysAddr, haikuCacheType);
			}


			CHECK_RET(user_memcpy(data, &params, sizeof(params)));

			return area.Detach();
		}
	}

	switch (cmd) {
		case NV_ESC_CHECK_VERSION_STR: {
			// Handled by the OS layer on Linux (nvidia_ioctl), not by
			// rm_ioctl(), so it must be answered here. NVK sends it at
			// startup to check that it was built for this RM release.
			if (!NV_IS_CTL_DEVICE(fDevice->Nv()))
				return EINVAL;
			nv_ioctl_rm_api_version_t params;
			if (len != sizeof(params))
				return EINVAL;
			if (!IS_USER_ADDRESS(data))
				return B_BAD_ADDRESS;
			CHECK_RET(user_memcpy(&params, data, sizeof(params)));
			NV_STATUS status = rm_perform_version_check(nullptr, &params, sizeof(params));
			// Like Linux, copy the reply back even on a mismatch: it carries
			// RM's version string for the client's error message.
			CHECK_RET(user_memcpy(data, &params, sizeof(params)));
			return status == NV_OK ? B_OK : EINVAL;
		}

		case NV_ESC_CARD_INFO: {
			if (!NV_IS_CTL_DEVICE(fDevice->Nv())) {
				return EINVAL;
			}

			size_t numArgDevices = len / sizeof(nv_ioctl_card_info_t);
			uint32 numDevices = NvHaikuDriver::Instance().DeviceCount();

			CHECK_RET(user_memset(data, 0, len));

			if (numArgDevices < numDevices) {
				return EINVAL;
			}

			for (uint32 i = 0; i < numDevices; i++) {
				auto dev = NvHaikuDriver::Instance().DeviceAt(i);
				nv_state_t *nv = dev->Nv();

		        if ((nv->flags & NV_FLAG_EXCLUDE) != 0)
		            continue;

				nv_ioctl_card_info_t ci {};
		        ci.valid              = NV_TRUE;
		        ci.pci_info.domain    = nv->pci_info.domain;
		        ci.pci_info.bus       = nv->pci_info.bus;
		        ci.pci_info.slot      = nv->pci_info.slot;
		        ci.pci_info.vendor_id = nv->pci_info.vendor_id;
		        ci.pci_info.device_id = nv->pci_info.device_id;
		        ci.gpu_id             = nv->gpu_id;
		        ci.interrupt_line     = nv->interrupt_line;
		        ci.reg_address        = nv->regs->cpu_address;
		        ci.reg_size           = nv->regs->size;
		        ci.minor_number       = dev->DeviceIndex();
	            ci.fb_address         = nv->fb->cpu_address;
	            ci.fb_size            = nv->fb->size;

	            CHECK_RET(user_memcpy(static_cast<nv_ioctl_card_info_t*>(data) + i, &ci, sizeof(nv_ioctl_card_info_t)));
			}

			return B_OK;
		}
	}

	BStackOrHeapArray<uint8, 32> kernelData(len);
	if (!kernelData.IsValid()) {
		return B_NO_MEMORY;
	}
	CHECK_RET(user_memcpy(&kernelData[0], data, len));

	if (cmd == NV_ESC_RM_ALLOC)
		fAllocatedInRm.store(true);

	if (rm_ioctl(nullptr, &fDevice->fNvState, &fNvfp.nvfp, cmd, &kernelData[0], len) != NV_OK)
		return EINVAL;

	// Verbose: a channel stop is what NVK's hang recovery does to a channel
	// that made no progress (M-42 asked for channel timeouts in the log).
	if (cmd == NV_ESC_RM_CONTROL && len == sizeof(NVOS54_PARAMETERS)
		&& nv_haiku_verbose()) {
		const NVOS54_PARAMETERS *control
			= reinterpret_cast<const NVOS54_PARAMETERS*>(&kernelData[0]);
		if (control->cmd == NVA06F_CTRL_CMD_STOP_CHANNEL) {
			dprintf("nvidia_gsp: team %" B_PRId32 " stopped channel %#" B_PRIx32
				" (status %#" B_PRIx32 ")\n", team_get_current_team_id(),
				(uint32)control->hObject, (uint32)control->status);
		}
	}

	CHECK_RET(user_memcpy(data, &kernelData[0], len));

	return B_OK;
}

void NvHaikuBaseDeviceHandle::NotifySelectPool()
{
	MutexLocker _(&fSelectPoolMutex);
	notify_select_event_pool(fSelectPool, B_SELECT_READ);
}

status_t NvHaikuBaseDeviceHandle::Select(uint8 event, uint32 ref, selectsync *sync)
{
	//dprintf("NvHaikuBaseDeviceHandle::Select()\n");

	MutexLocker _(&fSelectPoolMutex);
	if (event != B_SELECT_READ)
		return B_BAD_VALUE;

	CHECK_RET(add_select_sync_pool_entry(&fSelectPool, sync, event));

	if (fDatalessEventPending.exchange(false)) {
		notify_select_event(sync, event);
	}

	return B_OK;
}

status_t NvHaikuBaseDeviceHandle::Deselect(uint8 event, selectsync *sync)
{
	//dprintf("NvHaikuBaseDeviceHandle::Deselect()\n");

	MutexLocker _(&fSelectPoolMutex);

	if (event != B_SELECT_READ)
		return B_BAD_VALUE;

	CHECK_RET(remove_select_sync_pool_entry(&fSelectPool, sync, event));

	return B_OK;
}
