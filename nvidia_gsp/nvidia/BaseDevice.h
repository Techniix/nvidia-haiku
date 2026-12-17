#pragma once

#include <atomic>
#include <OS.h>
#include <AutoDeleterOS.h>
#include <lock.h>
#include <condition_variable.h>

#include "Drivers_cpp.h"

#include "nv-include.h"
#include "nv-haiku.h"

struct select_sync_pool;
struct syncobj_file;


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


class NvHaikuBaseDeviceHandle {
private:
	NvHaikuBaseDevice *fDevice {};

protected:
	nv_file_private_t fNvfp {};
	std::atomic<bool> fClosed = false;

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

	static NvHaikuBaseDeviceHandle *FromFd(int fd);
	static inline NvHaikuBaseDeviceHandle *FromNvfp(nv_file_private_t *nvfp) {return static_cast<NvHaikuBaseDeviceHandle*>(nvfp->ctl_nvfp_priv);}
	inline nv_file_private_t &Nvfp() {return fNvfp;}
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
