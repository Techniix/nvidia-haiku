#pragma once

#include <atomic>
#include <OS.h>
#include <AutoDeleterOS.h>
#include <lock.h>
#include <condition_variable.h>
#include <util/DoublyLinkedList.h>

#include "Drivers_cpp.h"

#include "nv-include.h"
#include "nv-haiku.h"

struct file_descriptor;
struct select_sync_pool;
struct syncobj_file;
class NvHaikuBaseDeviceHandle;


/*!	RM's per-descriptor state and the handle that owns it. RM owns
	nvfp.ctl_nvfp_priv (NV_ESC_REGISTER_FD keeps a descriptor reference
	there), so the way back from an nvfp to its handle is this struct, as
	Linux's nv_linux_file_private_t contains its nvfp.
*/
struct NvHaikuNvfp {
	nv_file_private_t nvfp;
	NvHaikuBaseDeviceHandle *handle;
};


struct nv_alloc_t {
	AreaDeleter area;
	NvU32 cacheType {};
	phys_addr_t physBase {};
};


const char *nv_cache_type_str(NvU32 cache_type);
uint32 to_haiku_cache_type(NvU32 cache_type);


class NvHaikuBaseDevice {
protected:
	friend class NvHaikuBaseDeviceHandle;
	nv_state_t fNvState {};

public:
	NvHaikuBaseDevice();
	~NvHaikuBaseDevice();

	static inline NvHaikuBaseDevice *FromNv(nv_state_t *nv) {return static_cast<NvHaikuBaseDevice*>(nv->os_state);}
	inline nv_state_t *Nv() {return &fNvState;}

	// RM's once-a-second callbacks (nv_start_rc_timer/nv_stop_rc_timer):
	// its channel watchdog, GSP log polling and the GPU presence check.
	int StartRcTimer();
	int StopRcTimer();

	// RM's I2C adapters (nv_i2c_add_adapter/nv_i2c_del_adapter), for
	// NV_HAIKU_I2C_GET_ADAPTERS and NV_HAIKU_I2C_TRANSFER.
	void *AddI2cAdapter(NvU32 port);
	void RemoveI2cAdapter(void *adapter);
	void GetI2cAdapters(nv_haiku_i2c_adapters &list);
	status_t I2cTransfer(nv_haiku_i2c_transfer &transfer);

private:
	static status_t RcTimerEntry(void *arg);
	void RcTimerLoop();

	spinlock fRcTimerLock = B_SPINLOCK_INITIALIZER;
	ConditionVariable fRcTimerCondition;
	thread_id fRcTimerThread = -1;
	bool fRcTimerQuit = false;

	struct I2cAdapter {
		NvU32 port;
	};
	mutex fI2cLock = MUTEX_INITIALIZER("nvidia i2c adapters");
	I2cAdapter *fI2cAdapters[NV_HAIKU_I2C_MAX_ADAPTERS] {};
};


class NvHaikuBaseDeviceHandle
	: public DoublyLinkedListLinkImpl<NvHaikuBaseDeviceHandle> {
private:
	NvHaikuBaseDevice *fDevice {};

protected:
	NvHaikuNvfp fNvfp {};
	std::atomic<bool> fClosed = false;
	// Set by the first object this descriptor allocates in RM: only those
	// descriptors' RM cleanup is logged in verbose mode.
	std::atomic<bool> fAllocatedInRm = false;

	mutex fSelectPoolMutex = MUTEX_INITIALIZER("NvHaikuSelectPool");
	select_sync_pool* fSelectPool {};
	std::atomic<bool> fDatalessEventPending {};

	nv_alloc_mapping_context_t fMmapContext {};

	// This descriptor's DRM sync object handle table (Renga's syncobj
	// module), created by the first syncobj ioctl. Handles are per open
	// descriptor, as on Linux.
	mutex fSyncobjLock = MUTEX_INITIALIZER("NvHaikuSyncobjFile");
	syncobj_file* fSyncobjFile {};

	status_t SyncobjIoctl(uint32 op, void *data, size_t len);

public:
	NvHaikuBaseDeviceHandle(NvHaikuBaseDevice *device);
	~NvHaikuBaseDeviceHandle();

	// The handle of one of our descriptors, or nullptr: a descriptor of
	// any other driver or file system is refused.
	static NvHaikuBaseDeviceHandle *FromDescriptor(file_descriptor *descriptor);
	// The devfs free hook: true if destroy(handle) was queued to run later.
	static bool DeferFree(void (*destroy)(void *), void *handle);
	static inline NvHaikuBaseDeviceHandle *FromNvfp(nv_file_private_t *nvfp) {return reinterpret_cast<NvHaikuNvfp*>(nvfp)->handle;}
	inline nv_file_private_t &Nvfp() {return fNvfp.nvfp;}
	inline nv_alloc_mapping_context_t &MmapContext() {return fMmapContext;}
	NvHaikuBaseDevice *GetBaseDevice() const {return fDevice;}
	// The handle table for the submit path's find_fence()/replace_fence(),
	// or nullptr if this descriptor never used a sync object.
	syncobj_file *SyncobjFile() const {return fSyncobjFile;}

	inline void SetDatalessEventPending();
	void NotifySelectPool();

	status_t Close();
	status_t Control(uint32 op, void *data, size_t len);
	status_t Select(uint8 event, uint32 ref, selectsync *sync);
	status_t Deselect(uint8 event, selectsync *sync);
};


void NvHaikuBaseDeviceHandle::SetDatalessEventPending()
{
	fDatalessEventPending = true;
}
