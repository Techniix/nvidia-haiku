/*
 * Host test for the accelerant's hardware cursor (accelerant/Accelerant.cpp)
 * and the nvrm_cpp_sdk objects under it.
 *
 * It links the real accelerant and SDK sources and replaces only the kernel
 * boundary: open(), close(), ioctl() and the Haiku area calls are wrapped
 * (ld --wrap) by a fake RM + NVKMS that keeps account of every object,
 * mapping, area, surface and device fd. The test drives the accelerant
 * through get_accelerant_hook() the way app_server does, checks after every
 * step that what NVKMS would show matches what app_server asked for, injects
 * failures at each step, and at the end requires that nothing is left
 * allocated.
 *
 * The fake applies the rules the display engine does (NVKMS
 * nvEvoGetHeadSetControlCursorValueC3 and friends): a cursor surface must be
 * A8R8G8B8, pitch layout, square 32/64/128/256, and because the cursor has
 * no pitch register its rows must be packed. A modeset clears the cursor
 * unless the request carries it (nvClearFlipEvoHwState), and unregistering
 * a surface that is on screen takes it off screen.
 */

#include <Accelerant.h>
#include <OS.h>
#include <add-ons/graphics/HardwareCursor.h>	// Renga F-59
#include <add-ons/graphics/MultiHead.h>

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/wait.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/eventfd.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

extern "C" {
#include "nvos.h"
#include "nv_escape.h"
#include "nv-unix-nvos-params-wrappers.h"
#include "nv-ioctl.h"
#include "class/cl0000.h"
#include "class/cl0040.h"
#include "class/cl0080.h"
#include "class/cl2080.h"
#include "ctrl/ctrl0000/ctrl0000gpu.h"
#include "ctrl/ctrl2080/ctrl2080fb.h"
#include "ctrl/ctrl2080/ctrl2080gpu.h"
#include "ctrl/ctrl0000/ctrl0000unix.h"
#include "nvkms-ioctl.h"
#include "nvkms-api.h"
#include "nvUnixVersion.h"
#include "nv_dpy_id.h"
}
#include "nv-haiku.h"
#include "nvkms-haiku.h"
#include "NvPresent.h"
#ifdef NV_PRESENT_SYNCOBJ
#include <drm/drm_syncobj.h>
#endif
#include "NvMultiHead.h"
#include "NvDdc.h"


static int sFailures = 0;
#define CHECK(cond, ...) do { \
	if (!(cond)) { \
		sFailures++; \
		fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
		fprintf(stderr, __VA_ARGS__); \
		fprintf(stderr, "\n"); \
	} \
} while (0)


// #pragma mark - fake kernel

enum FdKind { kFdControl, kFdGpu, kFdModeset, kFdSyncobj };

struct RmObject {
	NvHandle parent;
	NvU32 hClass;
	std::vector<uint8> backing; // for memory objects
	NvU32 deviceInstance = 0;	// of the NV01_DEVICE_0 it is under
};

// A GPU the fake RM drives: RM's gpu_id, its device instance (NVKMS's
// device id) and N of its /dev/graphics/nvidia<N>.
struct FakeGpu {
	NvU32 gpuId;
	NvU32 deviceInstance;
	NvU32 minor;
};

struct RmMapping {
	NvHandle hMemory;
	NvU64 offset;
	NvU64 length;
	int memFd;
	bool areaCreated;
};

struct Area {
	NvHandle hMemory;
};

struct Surface {
	NvHandle hMemory;
	NvU32 width, height, pitch;
	NvKmsSurfaceMemoryLayout layout;
	NvKmsSurfaceMemoryFormat format;
};

struct FakeKernel {
	// Every ioctl, and the tests' look at the state, under this: NvPresent's
	// event thread calls NVKMS while a test flips.
	std::recursive_mutex lock;
	std::map<int, FdKind> fds;

	// GPU presentation (the present test, -DPRESENT_TEST, with the real
	// NvPresent): ALLOC_DEVICE reports one head with two layers and the
	// NVDisplay notifier format; FLIP takes layer flips; modeset
	// descriptors are eventfds, readable while NVKMS events are queued.
	bool presentMode = false;
	int kmsEventFd = -1;		// the descriptor that declared event interest
	std::deque<NvKmsEvent> kmsEvents;
	struct LayerFlip {
		NvU32 head, layer;
		NvKmsSurfaceHandle surface;
		bool notifier;
		NvKmsNIsoFormat notifierFormat;
		NvKmsSurfaceHandle notifierSurface;
		NvU16 notifierOffsetInWords;
		bool tearing;
	};
	std::vector<LayerFlip> layerFlips;
	// Present mode has two hardware heads (Renga's per-output scanout).
	static constexpr NvU32 kPresentHeads = 2;
	NvKmsSurfaceHandle layerShown[kPresentHeads][NVKMS_MAX_LAYERS_PER_HEAD] = {};
	// Heads other than 0: the frame buffer their last mode set showed,
	// 0 while off.
	NvKmsSurfaceHandle headFrameBuffer[kPresentHeads] = {};
	// /dev/syncobj: the test's sync object descriptors (their ids), the
	// handles NvPresent holds, the eventfds it registered, the points it
	// signalled.
	std::map<int, int> syncobjFiles;
	std::map<NvU32, int> syncobjHandles;
	NvU32 nextSyncobjHandle = 1;
	struct SyncobjWait { int id; NvU64 point; int fd; };
	std::vector<SyncobjWait> syncobjWaits;
	std::vector<std::pair<int, NvU64>> syncobjSignals;
	int SyncobjIoctl(unsigned long op, void *arg);

	// The GPUs, and which one's node app_server gave the accelerant (the
	// /dev/null in the tests answers NV_HAIKU_GET_GPU_ID with its gpu_id,
	// unless getGpuIdIoctl is off: a driver before that ioctl).
	std::vector<FakeGpu> gpus {{0x100, 0, 0}};
	size_t accelerantGpu = 0;
	bool getGpuIdIoctl = true;
	std::map<int, NvU32> gpuFdMinor;	// open GPU nodes, by fd
	NvU32 kmsDeviceId = ~0u;			// NVKMS ALLOC_DEVICE's last deviceId
	int wrongNodeMaps = 0;				// video memory mapped through another GPU's node
	int gpuNodeMaps = 0;
	const FakeGpu *GpuOf(NvU32 deviceInstance) const
	{
		for (const FakeGpu &g : gpus)
			if (g.deviceInstance == deviceInstance)
				return &g;
		return nullptr;
	}
	std::map<int, NvHandle> exportedFds;
	NvHandle nextHandle = 0x1000;
	std::map<NvHandle, RmObject> objects;
	NvU64 nextLinear = 0x10000;
	std::map<NvU64, RmMapping> mappings; // by fake pLinearAddress
	area_id nextArea = 100;
	std::map<area_id, Area> areas;
	int staleAreaDeletes = 0;
	NvKmsSurfaceHandle nextSurface = 1;
	std::map<NvKmsSurfaceHandle, Surface> surfaces;

	// display state
	NvKmsSurfaceHandle scanout = 0;
	NvKmsSurfaceHandle cursor = 0;
	NvS16 cursorX = 0, cursorY = 0;
	int scanoutClearedByUnregister = 0;
	// A cursor image update has been pushed to the core channel in the
	// current hook call. Unregistering any surface now makes NVKMS wait for
	// the core channel to go idle, i.e. for that update to reach the screen
	// (nvEvoClearSurfaceUsage -> nvRMSyncEvoChannel), with app_server's lock
	// held. Each set_cursor_bitmap starts by registering its new surface,
	// which marks the start of a new call.
	bool coreUpdatePending = false;
	int stallingUnregisters = 0;
	int modesets = 0;
	int modesetsWithCursor = 0;

	// failure injection: fail the next call of this kind
	std::set<NvU32> failKmsOnce;
	std::set<NvU32> failKmsAlways;
	bool failRmFreeAlways = false;
	int setCursorImageCalls = 0;
	bool failSetModeWithCursor = false;
	bool failRmAllocMemoryOnce = false;
	bool failHaikuMapOnce = false;
	// What NVKMS answers ALLOC_DEVICE with (a refused device is a status).
	NvKmsAllocDeviceStatus allocDeviceStatus = NVKMS_ALLOC_DEVICE_STATUS_SUCCESS;
	// The kernel module's release, for NV_ESC_CHECK_VERSION_STR.
	const char *rmVersion = NV_VERSION_STRING;
	int versionChecks = 0;
	// The mode list: 1080p60 only, or with moreModes also 1080p144, 1080i60
	// and a 2160p144 above 4.29 GHz (TestModes).
	bool moreModes = false;
	NvU64 lastSetModePixelClockHz = 0;

	// DisplayPort MST (NvMultiHead): with mst set, connector 1 is a DP
	// connector whose dynamic dpys are mstDpys (dpy id bits) at the DP
	// addresses in mstAddress. dpy 1 is the classic, static output.
	bool mst = false;
	std::set<NvU32> mstDpys;
	std::map<NvU32, std::string> mstAddress;
	// Modes an MST display offers (VALIDATE_MODE_INDEX), when not 1 + the
	// moreModes ones; 1080p60 first, then 1080p144: a display's own list.
	std::map<NvU32, uint32> mstModeCount;

	// Head 0's output LUT (gamma, R-11): what NVKMS last got for it, from
	// SET_MODE or SET_LUT. lutSpecifiedInModeset counts SET_MODEs that said.
	bool lutEnabled = false;
	NvKmsLutRamps lut {};
	int setLutCalls = 0;
	int lutSpecifiedInModeset = 0;
	bool RecordLut(const NvKmsSetOutputLutParams &o)
	{
		if (!o.specified)
			return true;
		if (o.enabled && o.pRamps == 0)
			return false;	// nvValidateSetLutCommonParams
		lutEnabled = o.enabled;
		if (o.enabled)
			lut = *(const NvKmsLutRamps*)(uintptr_t)o.pRamps;
		return true;
	}

	// HDR (R-15) on head 0. hdrCapable is what QUERY_DPY_DYNAMIC_DATA
	// reports for dpy 1. As in nvkms-flip.c, an HDR infoframe or BT.2100
	// colorimetry for a display without HDR fails the whole request.
	bool hdrCapable = false;
	bool hdrInfoFrame = false;
	NvKmsInfoFrameEOTF hdrEotf = NVKMS_INFOFRAME_EOTF_SDR_GAMMA;
	NvKmsHDRStaticMetadata hdrMetadata {};
	NvKmsOutputColorimetry colorimetry = NVKMS_OUTPUT_COLORIMETRY_DEFAULT;
	int hdrFlips = 0;
	int hdrSpecifiedInModeset = 0;
	bool tfSpecified = false;
	bool RecordHdr(const NvKmsFlipCommonParams &f)
	{
		bool info = f.hdrInfoFrame.specified ? (bool)f.hdrInfoFrame.enabled : hdrInfoFrame;
		NvKmsOutputColorimetry col = f.colorimetry.specified ? f.colorimetry.val : colorimetry;
		if ((info || col == NVKMS_OUTPUT_COLORIMETRY_BT2100) && !hdrCapable)
			return false;
		if (f.tf.specified)
			tfSpecified = true;
		hdrInfoFrame = info;
		if (f.hdrInfoFrame.specified && info) {
			hdrEotf = f.hdrInfoFrame.eotf;
			hdrMetadata = f.hdrInfoFrame.staticMetadata;
		}
		colorimetry = col;
		return true;
	}

	// I2C adapters (NV_HAIKU_I2C_*) with monitors on them, for DDC/CI.
	// displayEdid, when set, is what NVKMS reports for dpy 1.
	struct Monitor {
		uint32 port = NV_HAIKU_I2C_NO_PORT;	// NO_PORT: empty slot
		bool present = false;				// a display answers on it
		std::vector<uint8_t> edid;
		bool ddc = true;					// answers DDC/CI
		uint16_t brightness = 0, maximum = 100;
		uint8_t edidOffset = 0;
		std::vector<uint8_t> reply;			// for the next read of 0x37
		bigtime_t requestTime = 0;
		int ddcWrites = 0;					// messages to 0x37
		int corruptReplies = 0;				// garble this many replies
		int earlyReads = 0;					// reads before 40 ms
	};
	std::vector<Monitor> monitors;
	std::vector<uint8_t> displayEdid;
	std::map<NvU32, std::vector<uint8_t>> mstEdid;	// by MST dpy id bits
	int getAdaptersCalls = 0;

	int I2cIoctl(NvU32 cmd, void *arg);

	int Handle() { return ++nextHandle; }

	void FreeRecursive(NvHandle h)
	{
		std::vector<NvHandle> children;
		for (auto &[child, obj] : objects)
			if (obj.parent == h)
				children.push_back(child);
		for (NvHandle c : children)
			FreeRecursive(c);
		objects.erase(h);
	}

	bool CursorSurfaceValid(NvKmsSurfaceHandle h, std::string &why)
	{
		auto it = surfaces.find(h);
		if (it == surfaces.end()) { why = "unknown surface"; return false; }
		const Surface &s = it->second;
		if (s.format != NvKmsSurfaceMemoryFormatA8R8G8B8) { why = "format"; return false; }
		if (s.layout != NvKmsSurfaceMemoryLayoutPitch) { why = "layout"; return false; }
		if (s.width != s.height) { why = "not square"; return false; }
		if (s.width != 32 && s.width != 64 && s.width != 128 && s.width != 256) { why = "size"; return false; }
		if (s.pitch != 4 * s.width) { why = "rows not packed (the cursor has no pitch)"; return false; }
		return true;
	}

	static bool CompParamsValid(const NvKmsCompositionParams &p)
	{
		if (p.colorKeySelect != NVKMS_COMPOSITION_COLOR_KEY_SELECT_DISABLE)
			return false;
		switch (p.blendingMode[1]) {
			case NVKMS_COMPOSITION_BLENDING_MODE_OPAQUE:
				return true;
			case NVKMS_COMPOSITION_BLENDING_MODE_NON_PREMULT_ALPHA:
			case NVKMS_COMPOSITION_BLENDING_MODE_PREMULT_ALPHA:
				return p.surfaceAlpha == 0;
			default:
				return false;
		}
	}

	const uint8 *SurfaceBits(NvKmsSurfaceHandle h)
	{
		auto it = surfaces.find(h);
		if (it == surfaces.end()) return nullptr;
		auto obj = objects.find(it->second.hMemory);
		if (obj == objects.end()) return nullptr;
		return obj->second.backing.data();
	}

	// Vblank requests (NOTIFY_VBLANK): the unicast descriptor, made an
	// eventfd so that poll() works on it, and whether it repeats. The
	// retrace thread opens and closes them, the test fires them.
	std::mutex vblankLock;
	std::map<int, bool> vblankFds;
	std::atomic<int> notifyVblankCalls {0};
	size_t VblankRequests()
	{
		std::lock_guard<std::mutex> lock(vblankLock);
		return vblankFds.size();
	}
	void FireVblank()
	{
		std::lock_guard<std::mutex> lock(vblankLock);
		for (auto it = vblankFds.begin(); it != vblankFds.end(); ++it)
			eventfd_write(it->first, 1);
	}

	int RmIoctl(int fd, NvU32 cmd, void *arg);
	int KmsIoctl(NvU32 cmd, void *arg);
} sKernel;


int FakeKernel::RmIoctl(int fd, NvU32 cmd, void *arg)
{
	switch (cmd) {
		case NV_ESC_CHECK_VERSION_STR: {
			// rm_perform_version_check(): a strict check passes only for the
			// same release; the reply carries RM's version either way.
			auto p = (nv_ioctl_rm_api_version_t*)arg;
			bool same = strcmp(p->versionString, rmVersion) == 0;
			versionChecks++;
			p->reply = same ? NV_RM_API_VERSION_REPLY_RECOGNIZED
				: NV_RM_API_VERSION_REPLY_UNRECOGNIZED;
			strncpy(p->versionString, rmVersion, sizeof(p->versionString) - 1);
			if (!same) {
				errno = EINVAL;
				return -1;
			}
			return 0;
		}
		case NV_ESC_RM_ALLOC: {
			auto p = (NVOS21_PARAMETERS*)arg;
			if (p->hClass != NV01_ROOT_CLIENT && objects.count(p->hObjectParent) == 0) {
				p->status = NV_ERR_INVALID_OBJECT_PARENT;
				return 0;
			}
			RmObject obj {p->hObjectParent, p->hClass, {}};
			if (p->hClass == NV01_DEVICE_0) {
				auto dp = (NV0080_ALLOC_PARAMETERS*)p->pAllocParms;
				if (GpuOf(dp->deviceId) == nullptr) {
					p->status = NV_ERR_INVALID_ARGUMENT;
					return 0;
				}
				obj.deviceInstance = dp->deviceId;
			} else if (p->hClass != NV01_ROOT_CLIENT) {
				obj.deviceInstance = objects[p->hObjectParent].deviceInstance;
			}
			if (p->hClass == NV01_MEMORY_LOCAL_USER) {
				if (failRmAllocMemoryOnce) {
					failRmAllocMemoryOnce = false;
					p->status = NV_ERR_NO_MEMORY;
					return 0;
				}
				auto mp = (NV_MEMORY_ALLOCATION_PARAMS*)p->pAllocParms;
				obj.backing.assign(mp->size, 0xcd);
			}
			p->hObjectNew = Handle();
			objects[p->hObjectNew] = std::move(obj);
			p->status = NV_OK;
			return 0;
		}
		case NV_ESC_RM_FREE: {
			auto p = (NVOS00_PARAMETERS*)arg;
			if (failRmFreeAlways) {
				p->status = NV_ERR_GENERIC;
				return 0;
			}
			if (objects.count(p->hObjectOld) == 0) {
				p->status = NV_ERR_INVALID_OBJECT_HANDLE;
				return 0;
			}
			for (auto &[lin, m] : mappings)
				CHECK(m.hMemory != p->hObjectOld, "freeing memory 0x%x that is still mapped", p->hObjectOld);
			for (auto &[h, s] : surfaces)
				CHECK(s.hMemory != p->hObjectOld, "freeing memory 0x%x behind registered surface %u", p->hObjectOld, h);
			FreeRecursive(p->hObjectOld);
			p->status = NV_OK;
			return 0;
		}
		case NV_ESC_CARD_INFO: {
			// The caller zeroes the array; it holds at least as many.
			auto cards = (nv_ioctl_card_info_t*)arg;
			for (size_t i = 0; i < gpus.size(); i++) {
				cards[i].valid = NV_TRUE;
				cards[i].gpu_id = gpus[i].gpuId;
				cards[i].minor_number = gpus[i].minor;
			}
			return 0;
		}
		case NV_ESC_RM_CONTROL: {
			auto p = (NVOS54_PARAMETERS*)arg;
			if (p->cmd == NV2080_CTRL_CMD_GPU_GET_ID) {
				auto id = (NV2080_CTRL_GPU_GET_ID_PARAMS*)p->params;
				const FakeGpu *g = GpuOf(objects[p->hObject].deviceInstance);
				id->gpuId = g != nullptr ? g->gpuId : 0;
			} else if (p->cmd == NV0000_CTRL_CMD_GPU_GET_ID_INFO_V2) {
				auto info = (NV0000_CTRL_GPU_GET_ID_INFO_V2_PARAMS*)p->params;
				p->status = NV_ERR_INVALID_ARGUMENT;
				for (const FakeGpu &g : gpus) {
					if (g.gpuId == info->gpuId) {
						info->deviceInstance = g.deviceInstance;
						info->subDeviceInstance = 0;
						p->status = NV_OK;
					}
				}
				return 0;
			} else if (p->cmd == NV2080_CTRL_CMD_FB_GET_INFO_V2) {
				auto fb = (NV2080_CTRL_FB_GET_INFO_V2_PARAMS*)p->params;
				for (NvU32 i = 0; i < fb->fbInfoListSize; i++) {
					if (fb->fbInfoList[i].index == NV2080_CTRL_FB_INFO_INDEX_TOTAL_RAM_SIZE)
						fb->fbInfoList[i].data = 12u * 1024 * 1024;	// KiB: 12 GiB
				}
			}
			if (p->cmd == NV0000_CTRL_CMD_OS_UNIX_EXPORT_OBJECT_TO_FD) {
				auto e = (NV0000_CTRL_OS_UNIX_EXPORT_OBJECT_TO_FD_PARAMS*)p->params;
				if (fds.count(e->fd) == 0 || objects.count(e->object.data.rmObject.hObject) == 0) {
					p->status = NV_ERR_INVALID_ARGUMENT;
					return 0;
				}
				exportedFds[e->fd] = e->object.data.rmObject.hObject;
			}
			p->status = NV_OK;
			return 0;
		}
		case NV_ESC_RM_MAP_MEMORY: {
			auto p = (nv_ioctl_nvos33_parameters_with_fd*)arg;
			if (objects.count(p->params.hMemory) == 0) {
				p->params.status = NV_ERR_INVALID_OBJECT_HANDLE;
				return 0;
			}
			auto node = gpuFdMinor.find(p->fd);
			if (node != gpuFdMinor.end()) {
				// Video memory goes through its own GPU's node (RM's
				// nv_add_mapping_context_to_file).
				gpuNodeMaps++;
				const FakeGpu *g = GpuOf(objects[p->params.hMemory].deviceInstance);
				if (g == nullptr || g->minor != node->second)
					wrongNodeMaps++;
			}
			NvU64 lin = nextLinear;
			nextLinear += 0x1000;
			mappings[lin] = {p->params.hMemory, p->params.offset, p->params.length, p->fd, false};
			p->params.pLinearAddress = (void*)lin;
			p->params.status = NV_OK;
			return 0;
		}
		case NV_ESC_RM_UNMAP_MEMORY: {
			auto p = (NVOS34_PARAMETERS*)arg;
			auto it = mappings.find((NvU64)p->pLinearAddress);
			if (it == mappings.end() || it->second.hMemory != p->hMemory) {
				p->status = NV_ERR_INVALID_ARGUMENT;
				return 0;
			}
			for (auto &[id, a] : areas)
				CHECK(a.hMemory != p->hMemory, "unmapping memory 0x%x while area %d still maps it", p->hMemory, (int)id);
			mappings.erase(it);
			p->status = NV_OK;
			return 0;
		}
		case NV_HAIKU_MAP: {
			auto p = (nv_haiku_map_params*)arg;
			if (failHaikuMapOnce) {
				failHaikuMapOnce = false;
				errno = ENOMEM;
				return -1;
			}
			for (auto &[lin, m] : mappings) {
				if (m.memFd == fd && !m.areaCreated) {
					m.areaCreated = true;
					area_id id = nextArea++;
					areas[id] = {m.hMemory};
					p->address = objects[m.hMemory].backing.data() + m.offset;
					return id;
				}
			}
			errno = EINVAL;
			return -1;
		}
	}
	fprintf(stderr, "fake RM: unhandled escape 0x%x\n", cmd);
	errno = ENOTTY;
	return -1;
}


int FakeKernel::KmsIoctl(NvU32 cmd, void *arg)
{
	if (cmd == NVKMS_IOCTL_SET_CURSOR_IMAGE)
		setCursorImageCalls++;
	if (failKmsOnce.erase(cmd) || failKmsAlways.count(cmd)) {
		errno = EINVAL;
		return -1;
	}
	switch (cmd) {
		case NVKMS_IOCTL_ALLOC_DEVICE: {
			auto p = (NvKmsAllocDeviceParams*)arg;
			kmsDeviceId = p->request.deviceId;
			p->reply.status = allocDeviceStatus;
			if (allocDeviceStatus != NVKMS_ALLOC_DEVICE_STATUS_SUCCESS)
				return 0;
			p->reply.deviceHandle = 1;
			p->reply.numDisps = 1;
			p->reply.dispHandles[0] = 1;
			p->reply.maxCursorSize = 256;
			if (presentMode) {
				p->reply.numHeads = kPresentHeads;
				for (NvU32 h = 0; h < kPresentHeads; h++)
					p->reply.numLayers[h] = 2;
				p->reply.validNIsoFormatMask
					= 1 << NVKMS_NISO_FORMAT_FOUR_WORD_NVDISPLAY;
				p->reply.maxWidthInPixels = 8192;
				p->reply.maxHeightInPixels = 8192;
			}
			return 0;
		}
		case NVKMS_IOCTL_DECLARE_EVENT_INTEREST:
			return 0;
		case NVKMS_IOCTL_GET_NEXT_EVENT: {
			auto p = (NvKmsGetNextEventParams*)arg;
			p->reply.valid = !kmsEvents.empty();
			if (p->reply.valid) {
				p->reply.event = kmsEvents.front();
				kmsEvents.pop_front();
			}
			if (kmsEvents.empty() && kmsEventFd >= 0) {
				eventfd_t value;
				eventfd_read(kmsEventFd, &value);
			}
			return 0;
		}
		case NVKMS_IOCTL_FREE_DEVICE:
		case NVKMS_IOCTL_GRAB_OWNERSHIP:
		case NVKMS_IOCTL_SET_DPY_ATTRIBUTE:
			return 0;
		case NVKMS_IOCTL_QUERY_DISP: {
			auto p = (NvKmsQueryDispParams*)arg;
			p->reply.validDpys = nvNvU32ToDpyIdList(1);
			if (mst) {
				p->reply.numConnectors = 1;
				p->reply.connectorHandles[0] = 1;
			}
			return 0;
		}
		case NVKMS_IOCTL_QUERY_DPY_DYNAMIC_DATA: {
			auto p = (NvKmsQueryDpyDynamicDataParams*)arg;
			NvU32 bits = nvDpyIdListToNvU32(nvAddDpyIdToEmptyDpyIdList(p->request.dpyId));
			if (bits != 1 && !mstDpys.count(bits)) {
				errno = EINVAL;	// a dynamic dpy NVKMS has freed
				return -1;
			}
			p->reply.connected = true;
			p->reply.supportsHDR = bits == 1 && hdrCapable;
			const std::vector<uint8_t> *edid = bits == 1 ? &displayEdid
				: mstEdid.count(bits) ? &mstEdid[bits] : nullptr;
			if (edid != nullptr && !edid->empty()) {
				p->reply.edid.valid = true;
				p->reply.edid.bufferSize = (NvU32)edid->size();
				memcpy(p->reply.edid.buffer, edid->data(), edid->size());
			}
			return 0;
		}
		case NVKMS_IOCTL_QUERY_DPY_STATIC_DATA: {
			auto p = (NvKmsQueryDpyStaticDataParams*)arg;
			NvU32 bits = nvDpyIdListToNvU32(nvAddDpyIdToEmptyDpyIdList(p->request.dpyId));
			p->reply.headMask = 0xf;
			p->reply.connectorHandle = 1;
			if (bits == 1)
				return 0;
			if (!mstDpys.count(bits)) {
				errno = EINVAL;
				return -1;
			}
			p->reply.isDpMST = true;
			strncpy(p->reply.dpAddress, mstAddress[bits].c_str(),
				sizeof(p->reply.dpAddress) - 1);
			return 0;
		}
		case NVKMS_IOCTL_QUERY_CONNECTOR_STATIC_DATA: {
			auto p = (NvKmsQueryConnectorStaticDataParams*)arg;
			p->reply.type = NVKMS_CONNECTOR_TYPE_DP;
			return 0;
		}
		case NVKMS_IOCTL_QUERY_CONNECTOR_DYNAMIC_DATA: {
			auto p = (NvKmsQueryConnectorDynamicDataParams*)arg;
			NvU32 bits = 0;
			for (NvU32 b : mstDpys)
				bits |= b;
			p->reply.dynamicDpyIdList = nvNvU32ToDpyIdList(bits);
			return 0;
		}
		case NVKMS_IOCTL_VALIDATE_MODE_INDEX: {
			auto p = (NvKmsValidateModeIndexParams*)arg;
			auto own = mstModeCount.find(
				nvDpyIdListToNvU32(nvAddDpyIdToEmptyDpyIdList(p->request.dpyId)));
			uint32 count = own != mstModeCount.end() ? own->second
				: (moreModes ? 4u : 1u);
			if (p->request.modeIndex >= count) {
				p->reply.end = true;
				return 0;
			}
			NvModeTimings &t = p->reply.mode.timings;
			t.RRx1k = 60000;
			t.pixelClockHz = 148500000;
			t.hVisible = 1920; t.hSyncStart = 2008; t.hSyncEnd = 2052; t.hTotal = 2200;
			t.vVisible = 1080; t.vSyncStart = 1084; t.vSyncEnd = 1089; t.vTotal = 1125;
			t.hSyncPos = true; t.vSyncPos = true;
			if (p->request.modeIndex == 1) {			// 1080p144
				t.RRx1k = 144000;
				t.pixelClockHz = 356400000;
			} else if (p->request.modeIndex == 2) {		// 1080i60 (60 fields)
				t.pixelClockHz = 74250000;
				t.interlaced = true;
			} else if (p->request.modeIndex == 3) {
				// 2160p144 with wide blanking: a pixel clock past 2^32 Hz,
				// as 8K at 144 Hz over DP 2.1 with DSC has (about 4.9 GHz).
				t.RRx1k = 144000;
				t.pixelClockHz = 5184000000ull;
				t.hVisible = 3840; t.hSyncStart = 4000; t.hSyncEnd = 4100; t.hTotal = 8000;
				t.vVisible = 2160; t.vSyncStart = 2200; t.vSyncEnd = 2210; t.vTotal = 4500;
			}
			p->reply.valid = true;
			return 0;
		}
		case NVKMS_IOCTL_VALIDATE_MODE: {
			auto p = (NvKmsValidateModeParams*)arg;
			p->reply.valid = true;
			return 0;
		}
		case NVKMS_IOCTL_REGISTER_SURFACE: {
			auto p = (NvKmsRegisterSurfaceParams*)arg;
			auto ex = exportedFds.find(p->request.planes[0].u.fd);
			if (!p->request.useFd || ex == exportedFds.end() || objects.count(ex->second) == 0) {
				errno = EINVAL;
				return -1;
			}
			Surface s {ex->second, p->request.widthInPixels, p->request.heightInPixels,
				(NvU32)p->request.planes[0].pitch, p->request.layout, p->request.format};
			// I8: NvPresent's notifier surface, one byte per pixel.
			const NvU32 bytesPerPixel
				= s.format == NvKmsSurfaceMemoryFormatI8 ? 1 : 4;
			if (s.pitch < bytesPerPixel * s.width
				|| (NvU64)s.pitch * s.height > objects[ex->second].backing.size()) {
				errno = EINVAL;
				return -1;
			}
			coreUpdatePending = false;
			p->reply.surfaceHandle = nextSurface++;
			surfaces[p->reply.surfaceHandle] = s;
			return 0;
		}
		case NVKMS_IOCTL_UNREGISTER_SURFACE: {
			auto p = (NvKmsUnregisterSurfaceParams*)arg;
			if (surfaces.erase(p->request.surfaceHandle) == 0) {
				errno = EINVAL;
				return -1;
			}
			// NVKMS takes a surface off screen before unregistering it
			// (ClearSurfaceUsage).
			if (cursor == p->request.surfaceHandle)
				cursor = 0;
			if (coreUpdatePending)
				stallingUnregisters++;
			if (scanout == p->request.surfaceHandle) {
				scanout = 0;
				scanoutClearedByUnregister++;
			}
			return 0;
		}
		case NVKMS_IOCTL_SET_MODE: {
			auto p = (NvKmsSetModeParams*)arg;
			if (presentMode) {
				// Heads other than 0 (an output of NvMultiHead): a frame
				// buffer, or off with no dpys; their layers start empty.
				const NvU32 mask = p->request.disp[0].requestedHeadsBitMask;
				for (NvU32 h = 1; h < kPresentHeads; h++) {
					if ((mask & (1U << h)) == 0)
						continue;
					auto &other = p->request.disp[0].head[h];
					NvKmsSurfaceHandle fb = 0;
					if (!nvDpyIdListIsEmpty(other.dpyIdList)) {
						fb = other.flip.layer[NVKMS_MAIN_LAYER].surface.handle[0];
						if (surfaces.count(fb) == 0) {
							errno = EINVAL;
							return -1;
						}
					}
					headFrameBuffer[h] = fb;
					for (auto &shown : layerShown[h])
						shown = 0;
				}
				if ((mask & 1) == 0)
					return 0;
			}
			auto &head = p->request.disp[0].head[0];
			NvKmsSurfaceHandle fb = head.flip.layer[NVKMS_MAIN_LAYER].surface.handle[0];
			if (surfaces.count(fb) == 0) {
				errno = EINVAL;
				return -1;
			}
			NvKmsSurfaceHandle newCursor = 0;
			if (head.flip.cursor.imageSpecified) {
				if (failSetModeWithCursor) {
					errno = EINVAL;
					return -1;
				}
				newCursor = head.flip.cursor.image.surfaceHandle[NVKMS_LEFT];
				std::string why;
				if (newCursor != 0 && (!CursorSurfaceValid(newCursor, why)
						|| !CompParamsValid(head.flip.cursor.image.cursorCompParams))) {
					errno = EINVAL;
					return -1;
				}
			}
			lastSetModePixelClockHz = head.mode.timings.pixelClockHz;
			if (!RecordLut(head.flip.lut.output)) {
				errno = EINVAL;
				return -1;
			}
			if (head.flip.lut.output.specified)
				lutSpecifiedInModeset++;
			if (!RecordHdr(head.flip)) {
				errno = EINVAL;
				return -1;
			}
			if (head.flip.hdrInfoFrame.specified && head.flip.colorimetry.specified)
				hdrSpecifiedInModeset++;
			modesets++;
			if (head.flip.cursor.imageSpecified)
				modesetsWithCursor++;
			scanout = fb;
			// nvClearFlipEvoHwState: what the request doesn't carry is gone
			cursor = newCursor;
			cursorX = head.flip.cursor.positionSpecified ? head.flip.cursor.position.x : 0;
			cursorY = head.flip.cursor.positionSpecified ? head.flip.cursor.position.y : 0;
			return 0;
		}
		case NVKMS_IOCTL_SET_LUT: {
			auto p = (NvKmsSetLutParams*)arg;
			setLutCalls++;
			if (p->request.head != 0 || !RecordLut(p->request.common.output)) {
				errno = EINVAL;
				return -1;
			}
			return 0;
		}
		case NVKMS_IOCTL_SET_CURSOR_IMAGE: {
			auto p = (NvKmsSetCursorImageParams*)arg;
			NvKmsSurfaceHandle h = p->request.common.surfaceHandle[NVKMS_LEFT];
			std::string why;
			if (h != 0 && !CursorSurfaceValid(h, why)) {
				CHECK(false, "SET_CURSOR_IMAGE with an invalid cursor surface: %s", why.c_str());
				errno = EINVAL;
				return -1;
			}
			coreUpdatePending = true;
			cursor = h;
			return 0;
		}
		case NVKMS_IOCTL_FLIP: {
			auto p = (NvKmsFlipParams*)arg;
			auto one = (const NvKmsFlipRequestOneHead*)(uintptr_t)p->request.pFlipHead;
			if (presentMode) {
				// NvPresent's flips: one head, layers with surfaces.
				if (p->request.numFlipHeads != 1 || !p->request.commit
						|| one->head >= kPresentHeads
						|| (one->head != 0 && headFrameBuffer[one->head] == 0)) {
					errno = EINVAL;
					return -1;
				}
				for (NvU32 l = 0; l < 2; l++) {
					const auto &layer = one->flip.layer[l];
					if (!layer.surface.specified)
						continue;
					NvKmsSurfaceHandle handle = layer.surface.handle[0];
					if (handle != 0 && surfaces.count(handle) == 0) {
						errno = EINVAL;
						return -1;
					}
					LayerFlip f {one->head, l, handle,
						(bool)layer.completionNotifier.specified,
						layer.completionNotifier.val.surface.format,
						layer.completionNotifier.val.surface.surfaceHandle,
						layer.completionNotifier.val.surface.offsetInWords,
						(bool)layer.tearing};
					layerFlips.push_back(f);
					layerShown[one->head][l] = handle;
					if (l == NVKMS_MAIN_LAYER && one->head == 0)
						scanout = handle;
				}
				return 0;
			}
			// Otherwise only the accelerant's HDR flips reach here
			// (NvPresent is a stub in this test): one head, no layer changes.
			if (p->request.numFlipHeads != 1 || one->head != 0 || !p->request.commit
					|| one->flip.layer[NVKMS_MAIN_LAYER].surface.specified
					|| !RecordHdr(one->flip)) {
				errno = EINVAL;
				return -1;
			}
			hdrFlips++;
			return 0;
		}
		case NVKMS_IOCTL_MOVE_CURSOR: {
			auto p = (NvKmsMoveCursorParams*)arg;
			cursorX = p->request.common.x;
			cursorY = p->request.common.y;
			return 0;
		}
		case NVKMS_IOCTL_NOTIFY_VBLANK: {
			auto p = (NvKmsNotifyVblankParams*)arg;
			const int fd = p->request.unicastEvent.fd;
			if (fds.count(fd) == 0 || fds[fd] != kFdModeset) {
				errno = EBADF;
				return -1;
			}
			int efd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
			if (efd < 0 || dup2(efd, fd) < 0)
				return -1;
			close(efd);
			std::lock_guard<std::mutex> lock(vblankLock);
			vblankFds[fd] = p->request.repeat;
			notifyVblankCalls++;
			return 0;
		}
	}
	fprintf(stderr, "fake NVKMS: unhandled ioctl %u\n", cmd);
	errno = ENOTTY;
	return -1;
}


extern "C" {

int __real_open(const char *path, int flags, ...);
int __real_close(int fd);

int __wrap_open(const char *path, int flags, ...)
{
	FdKind kind;
	if (strcmp(path, "/dev/" NVIDIA_CONTROL_DEVICE_NAME) == 0)
		kind = kFdControl;
	else if (strncmp(path, "/dev/" NVIDIA_DEVICE_NAME, strlen("/dev/" NVIDIA_DEVICE_NAME)) == 0)
		kind = kFdGpu;
	else if (strcmp(path, "/dev/" NVIDIA_MODESET_DEVICE_NAME) == 0)
		kind = kFdModeset;
	else if (strcmp(path, "/dev/syncobj") == 0 && sKernel.presentMode)
		kind = kFdSyncobj;
	else {
		va_list ap;
		va_start(ap, flags);
		int mode = va_arg(ap, int);
		va_end(ap);
		return __real_open(path, flags, mode);
	}
	int fd = __real_open("/dev/null", O_RDWR | O_CLOEXEC);
	if (fd >= 0 && kind == kFdModeset && sKernel.presentMode) {
		// Readable only while NVKMS events are queued, as the kernel's
		// select() on the modeset device (KmsDevice.cpp).
		int efd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
		if (efd < 0 || dup2(efd, fd) < 0)
			return -1;
		close(efd);
	}
	if (fd >= 0) {
		std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
		sKernel.fds[fd] = kind;
		if (kind == kFdGpu)
			sKernel.gpuFdMinor[fd] = (NvU32)atoi(path + strlen("/dev/" NVIDIA_DEVICE_NAME));
	}
	return fd;
}

int __wrap_close(int fd)
{
	std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
	if (fd == sKernel.kmsEventFd)
		sKernel.kmsEventFd = -1;
	{
		std::lock_guard<std::mutex> lock(sKernel.vblankLock);
		sKernel.vblankFds.erase(fd);
	}
	sKernel.fds.erase(fd);
	sKernel.exportedFds.erase(fd);
	sKernel.gpuFdMinor.erase(fd);
	return __real_close(fd);
}

// Renga's syncobj module, as much of it as NvPresent uses (Linux's
// DRM_IOCTL_SYNCOBJ_* layout, <drm/drm_syncobj.h>).
int FakeKernel::SyncobjIoctl(unsigned long op, void *arg)
{
#ifdef NV_PRESENT_SYNCOBJ
	if (op == DRM_IOCTL_SYNCOBJ_FD_TO_HANDLE) {
		auto p = (drm_syncobj_handle*)arg;
		auto file = syncobjFiles.find(p->fd);
		if (file == syncobjFiles.end() || p->flags != 0) {
			errno = EINVAL;
			return -1;
		}
		p->handle = nextSyncobjHandle++;
		syncobjHandles[p->handle] = file->second;
		return 0;
	}
	if (op == DRM_IOCTL_SYNCOBJ_DESTROY) {
		auto p = (drm_syncobj_destroy*)arg;
		if (syncobjHandles.erase(p->handle) == 0) {
			errno = EINVAL;
			return -1;
		}
		return 0;
	}
	if (op == DRM_IOCTL_SYNCOBJ_EVENTFD) {
		auto p = (drm_syncobj_eventfd*)arg;
		auto handle = syncobjHandles.find(p->handle);
		if (handle == syncobjHandles.end() || p->flags != 0) {
			errno = EINVAL;
			return -1;
		}
		// The registration keeps the sync object, as on Linux: the
		// descriptor is the caller's, written once.
		syncobjWaits.push_back({handle->second, p->point, dup(p->fd)});
		return 0;
	}
	if (op == DRM_IOCTL_SYNCOBJ_SIGNAL) {
		auto p = (drm_syncobj_array*)arg;
		const uint32_t *handles = (const uint32_t*)(uintptr_t)p->handles;
		for (uint32_t i = 0; i < p->count_handles; i++) {
			if (syncobjHandles.count(handles[i]) == 0) {
				errno = EINVAL;
				return -1;
			}
			syncobjSignals.push_back({syncobjHandles[handles[i]], 0});
		}
		return 0;
	}
	if (op == DRM_IOCTL_SYNCOBJ_TIMELINE_SIGNAL) {
		auto p = (drm_syncobj_timeline_array*)arg;
		const uint32_t *handles = (const uint32_t*)(uintptr_t)p->handles;
		const uint64_t *points = (const uint64_t*)(uintptr_t)p->points;
		for (uint32_t i = 0; i < p->count_handles; i++) {
			if (syncobjHandles.count(handles[i]) == 0) {
				errno = EINVAL;
				return -1;
			}
			syncobjSignals.push_back({syncobjHandles[handles[i]], points[i]});
		}
		return 0;
	}
#else
	(void)op;
	(void)arg;
#endif
	errno = ENOTTY;
	return -1;
}

// A display's I2C side: EDID at 0x50, DDC/CI at 0x37 (VESA DDC/CI 1.1).
int FakeKernel::I2cIoctl(NvU32 cmd, void *arg)
{
	if (cmd == NV_HAIKU_I2C_GET_ADAPTERS) {
		getAdaptersCalls++;
		auto list = (nv_haiku_i2c_adapters*)arg;
		*list = {};
		for (uint32 i = 0; i < NV_HAIKU_I2C_MAX_ADAPTERS; i++)
			list->port[i] = NV_HAIKU_I2C_NO_PORT;
		for (size_t i = 0; i < monitors.size(); i++) {
			list->port[i] = monitors[i].port;
			if (monitors[i].port != NV_HAIKU_I2C_NO_PORT)
				list->count = (uint32)i + 1;
		}
		return 0;
	}
	auto t = (nv_haiku_i2c_transfer*)arg;
	if (t->adapter >= monitors.size() || monitors[t->adapter].port == NV_HAIKU_I2C_NO_PORT
			|| t->length == 0 || t->length > NV_HAIKU_I2C_MAX_DATA) {
		errno = EINVAL;
		return -1;
	}
	Monitor &m = monitors[t->adapter];
	if (!m.present) {
		errno = EIO;	// nobody acknowledges
		return -1;
	}
	if (t->address == 0x50) {
		if (t->write) {
			m.edidOffset = t->data[0];
			return 0;
		}
		for (uint32 i = 0; i < t->length; i++) {
			size_t at = m.edidOffset + i;
			t->data[i] = at < m.edid.size() ? m.edid[at] : 0xff;
		}
		return 0;
	}
	if (t->address != 0x37 || !m.ddc) {
		errno = EIO;
		return -1;
	}
	if (t->write) {
		m.ddcWrites++;
		uint8_t sum = 0x6e;
		for (uint32 i = 0; i + 1 < t->length; i++)
			sum ^= t->data[i];
		if (t->length < 3 || t->data[0] != 0x51 || sum != t->data[t->length - 1]
				|| (t->data[1] & 0x7f) != t->length - 3) {
			m.reply.clear();	// a display ignores a bad message
			return 0;
		}
		const uint8_t *msg = t->data + 2;
		if (msg[0] == 0x01 && t->length == 5) {	// Get VCP
			uint16_t cur = 0, max = 0;
			uint8_t rc = 1;	// unsupported code
			if (msg[1] == 0x10) {
				rc = 0;
				cur = m.brightness;
				max = m.maximum;
			}
			m.reply = {0x6e, 0x88, 0x02, rc, msg[1], 0x00, (uint8_t)(max >> 8),
				(uint8_t)max, (uint8_t)(cur >> 8), (uint8_t)cur};
			uint8_t r = 0x50;
			for (uint8_t b : m.reply)
				r ^= b;
			m.reply.push_back(r);
			if (m.corruptReplies > 0) {
				m.corruptReplies--;
				m.reply[10] ^= 0x55;
			}
			m.requestTime = system_time();
		} else if (msg[0] == 0x03 && t->length == 7 && msg[1] == 0x10) {	// Set VCP
			m.brightness = std::min<uint16_t>((uint16_t)(msg[2] << 8 | msg[3]), m.maximum);
			m.reply.clear();
		}
		return 0;
	}
	// A read: the pending reply, or the null message.
#ifndef CURSOR_TEST_HOST
	if (!m.reply.empty() && system_time() - m.requestTime < 40000)
		m.earlyReads++;
#endif
	std::vector<uint8_t> out = m.reply.empty()
		? std::vector<uint8_t>{0x6e, 0x80, (uint8_t)(0x50 ^ 0x6e ^ 0x80)} : m.reply;
	m.reply.clear();
	for (uint32 i = 0; i < t->length; i++)
		t->data[i] = i < out.size() ? out[i] : 0;
	return 0;
}

static int FakeIoctl(int fd, unsigned long op, void *arg)
{
	std::lock_guard<std::recursive_mutex> lock(sKernel.lock);
	// The GPU device's I2C ioctls, on the descriptor app_server gave the
	// accelerant (a /dev/null here, so not one of the fake's). NVKMS's own
	// ioctl numbers overlap them, on the modeset device.
	if (sKernel.fds.count(fd) == 0
			&& (op == (uint32)NV_HAIKU_BASE + NV_HAIKU_I2C_GET_ADAPTERS
				|| op == (uint32)NV_HAIKU_BASE + NV_HAIKU_I2C_TRANSFER))
		return sKernel.I2cIoctl((NvU32)(op - NV_HAIKU_BASE), arg);

	// Which GPU app_server's descriptor is (NV_HAIKU_GET_GPU_ID).
	if (sKernel.fds.count(fd) == 0 && op == (uint32)NV_HAIKU_BASE + NV_HAIKU_GET_GPU_ID) {
		if (!sKernel.getGpuIdIoctl) {
			errno = EINVAL;		// B_DEV_INVALID_IOCTL on Haiku
			return -1;
		}
		*(uint32*)arg = sKernel.gpus[sKernel.accelerantGpu].gpuId;
		return 0;
	}

	auto it = sKernel.fds.find(fd);
	if (it == sKernel.fds.end()) {
		errno = EBADF;
		return -1;
	}
	if (it->second == kFdModeset && op == NV_HAIKU_KMS_TAKE_UNICAST_EVENTS) {
		// As KmsDevice.cpp: the count since the last call, then not
		// readable until the next vblank.
		auto taken = (nv_haiku_kms_unicast_events*)arg;
		{
			std::lock_guard<std::mutex> lock(sKernel.vblankLock);
			if (sKernel.vblankFds.count(fd) == 0) {
				errno = EINVAL;
				return -1;
			}
		}
		eventfd_t value = 0;
		if (eventfd_read(fd, &value) != 0)
			value = 0;
		taken->count = (uint32)value;
		taken->time = system_time();
		return 0;
	}
	if (it->second == kFdSyncobj)
		return sKernel.SyncobjIoctl(op, arg);
	NvU32 cmd = (NvU32)(op - NV_HAIKU_BASE);
	if (it->second == kFdModeset && cmd == NVKMS_IOCTL_DECLARE_EVENT_INTEREST)
		sKernel.kmsEventFd = fd;
	if (it->second == kFdModeset)
		return sKernel.KmsIoctl(cmd, arg);
	return sKernel.RmIoctl(fd, cmd, arg);
}

// glibc, and Haiku's C headers: ioctl(fd, op, ...)
int __wrap_ioctl(int fd, unsigned long op, ...)
{
	va_list ap;
	va_start(ap, op);
	void *arg = va_arg(ap, void*);
	va_end(ap);
	return FakeIoctl(fd, op, arg);
}

// Haiku's C++ headers: ioctl() is an inline function calling
// __ioctl(fd, op, argument, size), so that is what has to be wrapped there.
int __wrap___ioctl(int fd, unsigned long op, void *arg, size_t size)
{
	(void)size;
	return FakeIoctl(fd, op, arg);
}

status_t __wrap_delete_area(area_id id)
{
	if (sKernel.areas.erase(id) == 0) {
		sKernel.staleAreaDeletes++;
		return B_BAD_VALUE;
	}
	return B_OK;
}

// Driver settings: the test sets what the "file" says.
static const char *sHardwareCursorSetting = nullptr;
static int sSettingsHandles = 0;

void *__wrap_load_driver_settings(const char *name)
{
	if (strcmp(name, "nvidia_gsp") != 0 || sHardwareCursorSetting == nullptr)
		return nullptr;
	sSettingsHandles++;
	return (void*)sHardwareCursorSetting;
}

bool __wrap_get_driver_boolean_parameter(void *handle, const char *key, bool unknownValue, bool noArgValue)
{
	if (handle == nullptr)
		return unknownValue;
	const char *v = (const char*)handle;
	if (strcmp(key, "cursor_timing") == 0)
		return strcmp(v, "timing") == 0 ? true : unknownValue;
	if (strcmp(key, "ddc_brightness") == 0)
		return strcmp(v, "ddc") == 0 ? true : unknownValue;
	if (strcmp(key, "vertical_retrace") == 0)
		return strcmp(v, "retrace") == 0 ? true : unknownValue;
	if (strcmp(v, "false") == 0) return false;
	if (strcmp(v, "true") == 0) return true;
	return unknownValue;
}

status_t __wrap_unload_driver_settings(void *handle)
{
	if (handle == nullptr)
		return B_BAD_VALUE;
	sSettingsHandles--;
	return B_OK;
}

#ifdef CURSOR_TEST_HOST
// Not Haiku: libroot's debug_printf() and snooze() are missing.
int debug_printf(const char *format, ...)
{
	if (getenv("CURSOR_TEST_VERBOSE") == nullptr)
		return 0;
	va_list ap;
	va_start(ap, format);
	int res = vfprintf(stderr, format, ap);
	va_end(ap);
	return res;
}

status_t snooze(bigtime_t)
{
	return B_OK;
}

bigtime_t system_time(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (bigtime_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

// Not Haiku: kernel semaphores, as the retrace semaphore uses them. The
// count is Haiku's: free units, or minus what the waiters still want.
// Waiters are served in order; a timed-out waiter takes its want back.
struct HostSem {
	int32 available = 0;
	struct Waiter {
		int32 count;
		bool granted = false;
	};
	std::deque<Waiter*> waiters;
};
static std::mutex sSemLock;
static std::condition_variable sSemChanged;
static std::map<sem_id, HostSem> sSems;
static sem_id sNextSem = 1;

static void GrantWaiters(HostSem &sem)
{
	while (!sem.waiters.empty() && sem.waiters.front()->count <= sem.available) {
		sem.available -= sem.waiters.front()->count;
		sem.waiters.front()->granted = true;
		sem.waiters.pop_front();
	}
}

sem_id create_sem(int32 count, const char *)
{
	std::lock_guard<std::mutex> lock(sSemLock);
	sem_id id = sNextSem++;
	sSems[id].available = count;
	return id;
}

status_t delete_sem(sem_id id)
{
	std::lock_guard<std::mutex> lock(sSemLock);
	if (sSems.erase(id) == 0)
		return B_BAD_SEM_ID;
	sSemChanged.notify_all();
	return B_OK;
}

status_t acquire_sem_etc(sem_id id, int32 count, uint32 flags, bigtime_t timeout)
{
	std::unique_lock<std::mutex> lock(sSemLock);
	auto it = sSems.find(id);
	if (it == sSems.end() || count <= 0)
		return it == sSems.end() ? B_BAD_SEM_ID : B_BAD_VALUE;
	HostSem &sem = it->second;
	if (sem.waiters.empty() && sem.available >= count) {
		sem.available -= count;
		return B_OK;
	}
	const bool timed = (flags & (B_RELATIVE_TIMEOUT | B_ABSOLUTE_TIMEOUT)) != 0;
	if (timed && (flags & B_RELATIVE_TIMEOUT) != 0 && timeout <= 0)
		return B_WOULD_BLOCK;
	const bigtime_t deadline = (flags & B_ABSOLUTE_TIMEOUT) != 0 ? timeout
		: system_time() + timeout;
	HostSem::Waiter self {count};
	sem.waiters.push_back(&self);
	while (!self.granted) {
		if (sSems.count(id) == 0)
			return B_BAD_SEM_ID;
		if (!timed) {
			sSemChanged.wait(lock);
			continue;
		}
		bigtime_t now = system_time();
		if (now >= deadline) {
			auto &w = sSems[id].waiters;
			for (auto i = w.begin(); i != w.end(); ++i) {
				if (*i == &self) {
					w.erase(i);
					break;
				}
			}
			return B_TIMED_OUT;
		}
		sSemChanged.wait_for(lock, std::chrono::microseconds(deadline - now));
	}
	return B_OK;
}

status_t release_sem_etc(sem_id id, int32 count, uint32)
{
	std::lock_guard<std::mutex> lock(sSemLock);
	auto it = sSems.find(id);
	if (it == sSems.end())
		return B_BAD_SEM_ID;
	it->second.available += count;
	GrantWaiters(it->second);
	sSemChanged.notify_all();
	return B_OK;
}

status_t get_sem_count(sem_id id, int32 *threadCount)
{
	std::lock_guard<std::mutex> lock(sSemLock);
	auto it = sSems.find(id);
	if (it == sSems.end())
		return B_BAD_SEM_ID;
	int32 want = 0;
	for (const HostSem::Waiter *w : it->second.waiters)
		want += w->count;
	*threadCount = it->second.waiters.empty() ? it->second.available : -want;
	return B_OK;
}
#endif

// accelerant/common/decode_edid.c needs Haiku's dprintf; EDID isn't used here.
void edid_decode(void *, const void *)
{
}

}	// extern "C"


// #pragma mark - test


extern "C" void *get_accelerant_hook(uint32 feature, void *data);

struct Hooks {
	init_accelerant init;
	uninit_accelerant uninit;
	accelerant_mode_count modeCount;
	get_mode_list modeList;
	set_display_mode setMode;
	move_cursor move;
	show_cursor show;
	set_cursor_bitmap setBitmap;

	void Load()
	{
		init = (init_accelerant)get_accelerant_hook(B_INIT_ACCELERANT, nullptr);
		uninit = (uninit_accelerant)get_accelerant_hook(B_UNINIT_ACCELERANT, nullptr);
		modeCount = (accelerant_mode_count)get_accelerant_hook(B_ACCELERANT_MODE_COUNT, nullptr);
		modeList = (get_mode_list)get_accelerant_hook(B_GET_MODE_LIST, nullptr);
		setMode = (set_display_mode)get_accelerant_hook(B_SET_DISPLAY_MODE, nullptr);
		move = (move_cursor)get_accelerant_hook(B_MOVE_CURSOR, nullptr);
		show = (show_cursor)get_accelerant_hook(B_SHOW_CURSOR, nullptr);
		setBitmap = (set_cursor_bitmap)get_accelerant_hook(B_SET_CURSOR_BITMAP, nullptr);
	}
};

// What app_server last told the accelerant, and so what should be on screen.
struct Expected {
	bool hardware = false; // the last set_cursor_bitmap succeeded
	bool visible = false;
	int x = 0, y = 0;
	int hotX = 0, hotY = 0;
	int width = 0, height = 0;
	std::vector<uint32> pixels;
} sExpected;

static uint32 sSeed = 12345;
static uint32 Random()
{
	sSeed = sSeed * 1103515245 + 12345;
	return sSeed >> 8;
}

static std::vector<uint32> MakeCursor(int width, int height, int stride)
{
	std::vector<uint32> bits(stride * height);
	for (auto &b : bits)
		b = Random() | 0x01000000;
	return bits;
}

static status_t SetBitmap(Hooks &h, int width, int height, int hotX, int hotY, color_space space = B_RGBA32, int padding = 3)
{
	int stride = width + padding;
	auto bits = MakeCursor(width, height, stride);
	status_t res = h.setBitmap(width, height, hotX, hotY, space, stride * 4, (const uint8*)bits.data());
	if (res == B_OK) {
		sExpected.hardware = true;
		sExpected.width = width;
		sExpected.height = height;
		sExpected.hotX = hotX;
		sExpected.hotY = hotY;
		sExpected.pixels.assign(width * height, 0);
		for (int y = 0; y < height; y++)
			for (int x = 0; x < width; x++)
				sExpected.pixels[y * width + x] = bits[y * stride + x];
	}
	return res;
}

static void CheckScreen(const char *where)
{
	FakeKernel &k = sKernel;
	CHECK(k.scanout != 0 && k.surfaces.count(k.scanout), "%s: nothing scanned out", where);
	if (!(sExpected.hardware && sExpected.visible)) {
		CHECK(k.cursor == 0, "%s: a cursor is shown that should be hidden", where);
		return;
	}
	CHECK(k.cursor != 0, "%s: no cursor shown", where);
	if (k.cursor == 0)
		return;
	std::string why;
	CHECK(k.CursorSurfaceValid(k.cursor, why), "%s: shown cursor invalid: %s", where, why.c_str());
	CHECK(k.cursorX == sExpected.x - sExpected.hotX && k.cursorY == sExpected.y - sExpected.hotY,
		"%s: cursor at %d,%d, want %d,%d", where, k.cursorX, k.cursorY,
		sExpected.x - sExpected.hotX, sExpected.y - sExpected.hotY);
	const Surface &s = k.surfaces[k.cursor];
	const uint32 *bits = (const uint32*)k.SurfaceBits(k.cursor);
	CHECK(bits != nullptr, "%s: no memory behind the cursor", where);
	if (bits == nullptr)
		return;
	int bad = 0;
	for (uint32 y = 0; y < s.height; y++) {
		for (uint32 x = 0; x < s.width; x++) {
			uint32 want = ((int)x < sExpected.width && (int)y < sExpected.height)
				? sExpected.pixels[y * sExpected.width + x] : 0;
			if (bits[y * (s.pitch / 4) + x] != want)
				bad++;
		}
	}
	CHECK(bad == 0, "%s: %d cursor pixels differ", where, bad);
}

// Resources that are not the cursor: the client/device/subdevice objects and
// the framebuffers (current and previous).
struct Counts {
	size_t objects, mappings, areas, surfaces, fds;
};

static Counts Snapshot()
{
	return {sKernel.objects.size(), sKernel.mappings.size(), sKernel.areas.size(),
		sKernel.surfaces.size(), sKernel.fds.size()};
}

static void CheckCounts(const char *where, const Counts &a, const Counts &b)
{
	CHECK(a.objects == b.objects && a.mappings == b.mappings && a.areas == b.areas
		&& a.surfaces == b.surfaces && a.fds == b.fds,
		"%s: objects %zu->%zu mappings %zu->%zu areas %zu->%zu surfaces %zu->%zu fds %zu->%zu",
		where, a.objects, b.objects, a.mappings, b.mappings, a.areas, b.areas,
		a.surfaces, b.surfaces, a.fds, b.fds);
}

static void SetDisplayMode(Hooks &h)
{
	display_mode mode {};
	CHECK(h.modeCount() == 1, "mode count");
	h.modeList(&mode);
	CHECK(h.setMode(&mode) == B_OK, "set_display_mode failed");
}

static void TestHardwareCursor()
{
	FakeKernel &k = sKernel;
	sHardwareCursorSetting = nullptr; // no settings file: enabled

	Hooks h;
	h.Load();
	CHECK(h.move && h.show && h.setBitmap, "cursor hooks not exported");
	CHECK(get_accelerant_hook(B_SET_CURSOR_SHAPE, nullptr) == nullptr,
		"B_SET_CURSOR_SHAPE should stay unexported");
	if (!(h.move && h.show && h.setBitmap))
		return;

	int devFd = open("/dev/null", O_RDWR);
	// Its own result, not sFailures: an earlier test's failure must not
	// make this one skip uninit and report leaks of its own.
	status_t initRes = h.init(devFd);
	CHECK(initRes == B_OK, "init_accelerant");
	if (initRes != B_OK) {
		// Nothing below can work without an accelerant.
		close(devFd);
		return;
	}

	// app_server: set the mode, then the cursor (AccelerantHWInterface::SetCursor)
	SetDisplayMode(h);
	CHECK(k.modesetsWithCursor == 0, "first modeset carried a cursor that isn't shown yet");
	Counts base = Snapshot();

	CHECK(SetBitmap(h, 16, 16, 1, 1) == B_OK, "first cursor");
	sExpected.x = 100; sExpected.y = 200;
	h.move(sExpected.x, sExpected.y);
	sExpected.visible = true;
	h.show(true);
	CheckScreen("first cursor");
	Counts one = Snapshot();
	CHECK(one.surfaces == base.surfaces + 1 && one.areas == base.areas + 1
		&& one.objects == base.objects + 1 && one.mappings == base.mappings + 1,
		"a cursor should cost exactly one memory object, mapping, area and surface");
	// From the second image on, the replaced one is kept until the next
	// change: two of each, and never more.
	CHECK(SetBitmap(h, 16, 16, 1, 1) == B_OK, "second cursor");
	CheckScreen("second cursor");
	Counts withCursor = Snapshot();
	CHECK(withCursor.surfaces == base.surfaces + 2 && withCursor.areas == base.areas + 2
		&& withCursor.objects == base.objects + 2 && withCursor.mappings == base.mappings + 2,
		"steady state should be two cursor images");

	// Renga's B_GET_CURSOR_MAX_SIZE: the limit app_server uses for a pointer
	// with a drag bitmap composited in. The fake reports maxCursorSize 256.
	{
		auto getMax = (get_cursor_max_size)get_accelerant_hook(B_GET_CURSOR_MAX_SIZE, nullptr);
		CHECK(getMax != nullptr, "B_GET_CURSOR_MAX_SIZE not exported");
		if (getMax != nullptr) {
			uint16 mw = 0, mh = 0;
			CHECK(getMax(B_RGBA32, &mw, &mh) == B_OK && mw == 256 && mh == 256,
				"max cursor size %ux%u, want 256x256", mw, mh);
			CHECK(getMax(B_RGB32, &mw, &mh) != B_OK, "B_RGB32 cursors reported as supported");
			CHECK(getMax(B_RGBA32, nullptr, &mh) != B_OK, "NULL width accepted");
		}
	}

	// A drag as Renga's app_server does it (aa1cd0da): the pointer and the
	// drag bitmap composited into one large image, hot spot moved to where
	// the pointer is in it, moved around, then the pointer alone again. Every
	// size up to the reported maximum must be taken.
	{
		CHECK(SetBitmap(h, 230, 150, 101, 73) == B_OK, "drag image refused");
		CheckScreen("drag image");
		for (int i = 0; i < 20; i++) {
			sExpected.x = 300 + 7 * i;
			sExpected.y = 400 - 5 * i;
			h.move(sExpected.x, sExpected.y);
			CheckScreen("drag move");
		}
		CHECK(SetBitmap(h, 256, 256, 255, 255) == B_OK, "256x256 drag image refused");
		CheckScreen("largest drag image");
		// Larger than reported: refused, and the screen keeps what it had,
		// so app_server's software fallback starts from a known state.
		CHECK(SetBitmap(h, 257, 40, 3, 3) != B_OK, "257-wide image accepted");
		CHECK(SetBitmap(h, 40, 300, 3, 3) != B_OK, "300-high image accepted");
		CheckScreen("after refused drag images");
		CHECK(SetBitmap(h, 16, 16, 1, 1) == B_OK, "pointer after drag");
		CheckScreen("pointer after drag");
		CheckCounts("drag", withCursor, Snapshot());
	}

	// Shape changes, moves, show/hide, all sizes the hardware takes.
	for (int i = 0; i < 400; i++) {
		int w = 1 + Random() % 256;
		int hgt = 1 + Random() % 256;
		if (i % 7 == 0) { w = 1 + Random() % 32; hgt = 1 + Random() % 32; }
		int hotX = Random() % w, hotY = Random() % hgt;
		CHECK(SetBitmap(h, w, hgt, hotX, hotY, B_RGBA32, Random() % 5) == B_OK, "%dx%d cursor refused", w, hgt);
		CheckScreen("after a shape change");
		sExpected.x = Random() % 1920;
		sExpected.y = Random() % 1080;
		h.move(sExpected.x, sExpected.y);
		CheckScreen("after a move");
		if (i % 5 == 0) {
			sExpected.visible = false;
			h.show(false);
			CheckScreen("hidden");
			// change shape and move while hidden, then show again
			if (i % 10 == 0) {
				CHECK(SetBitmap(h, 24, 24, 12, 12) == B_OK, "cursor while hidden");
				sExpected.x = 5; sExpected.y = 5;
				h.move(sExpected.x, sExpected.y);
			}
			sExpected.visible = true;
			h.show(true);
			CheckScreen("shown again");
		}
		CheckCounts("cursor churn", withCursor, Snapshot());
	}
	h.show(true); // no change
	CheckScreen("show twice");
	CHECK(k.stallingUnregisters == 0, "%d shape changes freed the image they had just replaced"
		" (NVKMS would wait for the display with app_server's lock held)", k.stallingUnregisters);

	// Refusals: app_server falls back to its software cursor. Nothing may be
	// allocated, and what is on screen must not change.
	Counts before = Snapshot();
	CHECK(SetBitmap(h, 257, 10, 0, 0) != B_OK, "257 wide accepted");
	CHECK(SetBitmap(h, 10, 300, 0, 0) != B_OK, "300 high accepted");
	CHECK(SetBitmap(h, 16, 16, 0, 0, B_RGB32) != B_OK, "B_RGB32 accepted");
	CHECK(SetBitmap(h, 16, 16, 0, 0, B_CMAP8) != B_OK, "B_CMAP8 accepted");
	CHECK(SetBitmap(h, 0, 16, 0, 0) != B_OK, "0 wide accepted");
	CHECK(h.setBitmap(16, 16, 0, 0, B_RGBA32, 16, (const uint8*)sExpected.pixels.data()) != B_OK,
		"bytesPerRow below 4*width accepted");
	CHECK(h.setBitmap(16, 16, 0, 0, B_RGBA32, 64, nullptr) != B_OK, "NULL bits accepted");
	CheckScreen("after refusals");
	CheckCounts("refusals", before, Snapshot());

	// Kernel failures at each step of making a cursor.
	struct { const char *what; void (*arm)(); } faults[] = {
		{"RM alloc", [] { sKernel.failRmAllocMemoryOnce = true; }},
		{"register surface", [] { sKernel.failKmsOnce.insert(NVKMS_IOCTL_REGISTER_SURFACE); }},
		{"map (NV_HAIKU_MAP)", [] { sKernel.failHaikuMapOnce = true; }},
		{"set cursor image", [] { sKernel.failKmsOnce.insert(NVKMS_IOCTL_SET_CURSOR_IMAGE); }},
	};
	for (auto &f : faults) {
		before = Snapshot();
		Expected saved = sExpected;
		f.arm();
		status_t res = SetBitmap(h, 40, 40, 3, 3);
		CHECK(res != B_OK, "%s failure not reported", f.what);
		sExpected = saved;
		CheckScreen(f.what);
		// The retired image may already be gone (it is freed before a new
		// one is submitted); nothing else may change.
		Counts after = Snapshot();
		size_t dropped = before.surfaces - after.surfaces;
		CHECK(dropped <= 1, "%s: %zu surfaces freed", f.what, dropped);
		Counts expect = {before.objects - dropped, before.mappings - dropped,
			before.areas - dropped, before.surfaces - dropped, before.fds};
		CheckCounts(f.what, expect, after);
		k.failKmsOnce.clear();
	}
	// After a failed set_cursor_bitmap app_server calls show_cursor(false)
	// and uses the software cursor; the next good one brings it back.
	sExpected.visible = false;
	h.show(false);
	CheckScreen("software fallback");
	CHECK(SetBitmap(h, 32, 32, 0, 0) == B_OK, "cursor after failures");
	sExpected.visible = true;
	h.show(true);
	CheckScreen("back to hardware");

	// A modeset with the cursor shown keeps it, in the same request.
	int withCursorBefore = k.modesetsWithCursor;
	SetDisplayMode(h);
	CHECK(k.modesetsWithCursor == withCursorBefore + 1, "modeset didn't carry the cursor");
	CheckScreen("after a modeset");
	// ... and if the driver refuses that, the mode still gets set and the
	// cursor comes back.
	k.failSetModeWithCursor = true;
	SetDisplayMode(h);
	k.failSetModeWithCursor = false;
	CheckScreen("after a modeset that refused the cursor");
	// ... and a hidden cursor stays hidden.
	sExpected.visible = false;
	h.show(false);
	SetDisplayMode(h);
	CheckScreen("modeset with the cursor hidden");
	sExpected.visible = true;
	h.show(true);
	CheckScreen("shown after a hidden modeset");
	CHECK(k.scanoutClearedByUnregister == 0, "a framebuffer on screen was unregistered");

	// show_cursor and the post-modeset restore can't report errors. If NVKMS
	// refuses the image there, the cursor must come back by itself.
	sExpected.visible = false;
	h.show(false);
	k.failKmsOnce.insert(NVKMS_IOCTL_SET_CURSOR_IMAGE);
	sExpected.visible = true;
	h.show(true);
	h.move(sExpected.x = 300, sExpected.y = 300);
	CheckScreen("show refused, then a move");
	k.failSetModeWithCursor = true;
	k.failKmsOnce.insert(NVKMS_IOCTL_SET_CURSOR_IMAGE);
	SetDisplayMode(h);
	k.failSetModeWithCursor = false;
	h.move(sExpected.x = 310, sExpected.y = 310);
	CheckScreen("restore after modeset refused, then a move");
	// A lasting refusal is retried, but rarely: on the next move, then once
	// per 64.
	k.failKmsAlways.insert(NVKMS_IOCTL_SET_CURSOR_IMAGE);
	sExpected.visible = false;
	h.show(false);
	sExpected.visible = true;
	h.show(true);
	int calls = k.setCursorImageCalls;
	for (int i = 0; i < 650; i++)
		h.move(400, 400);
	int retries = k.setCursorImageCalls - calls;
	CHECK(retries >= 5 && retries <= 12, "%d image retries over 650 moves", retries);
	k.failKmsAlways.clear();
	for (int i = 0; i < 70; i++)
		h.move(sExpected.x = 420, sExpected.y = 420);
	CheckScreen("after a lasting refusal clears");

	// Modesets replace framebuffers; that must not leak either.
	before = Snapshot();
	for (int i = 0; i < 20; i++)
		SetDisplayMode(h);
	CheckCounts("repeated modesets", before, Snapshot());
	CheckScreen("after repeated modesets");

	h.uninit();
	close(devFd);
}

static void TestTimingEnabled()
{
	// Exercise the timing code (and the hooks with it) in a child: the
	// setting is read once per process.
	pid_t pid = fork();
	if (pid == 0) {
		sFailures = 0;
		sHardwareCursorSetting = "timing";
		Hooks h;
		h.Load();
		int devFd = open("/dev/null", O_RDWR);
		if (h.init(devFd) != B_OK) {
			fprintf(stderr, "FAIL: init_accelerant\n");
			_exit(1);
		}
		SetDisplayMode(h);
		for (int i = 0; i < 70; i++)
			CHECK(SetBitmap(h, 20, 20, 0, 0) == B_OK, "cursor with timing");
		h.show(true);
		for (int i = 0; i < 5000; i++)
			h.move(i % 1920, i % 1080);
		h.uninit();
		close(devFd);
		CHECK(sKernel.surfaces.empty() && sKernel.objects.empty() && sKernel.areas.empty(),
			"leak with timing on");
		_exit(sFailures == 0 ? 0 : 1);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0, "timing test failed");
}

static void TestCleanupFailures()
{
	// Cleanup that fails (unregister, RM free) must not terminate the
	// process: destructors can't throw. Resources leak in the fake here, so
	// run it in a child and only check that it survives.
	pid_t pid = fork();
	if (pid == 0) {
		sFailures = 0;
		Hooks h;
		h.Load();
		int devFd = open("/dev/null", O_RDWR);
		if (h.init(devFd) != B_OK) {
			fprintf(stderr, "FAIL: init_accelerant\n");
			_exit(1);
		}
		SetDisplayMode(h);
		CHECK(SetBitmap(h, 20, 20, 0, 0) == B_OK, "cursor");
		h.show(true);
		sKernel.failKmsAlways.insert(NVKMS_IOCTL_UNREGISTER_SURFACE);
		sKernel.failRmFreeAlways = true;
		for (int i = 0; i < 5; i++)
			SetBitmap(h, 30, 30, 0, 0);
		sKernel.failKmsAlways.insert(NVKMS_IOCTL_SET_CURSOR_IMAGE);
		SetBitmap(h, 40, 40, 0, 0); // fails, and so does freeing what it made
		SetDisplayMode(h);
		h.uninit();
		close(devFd);
		_exit(sFailures == 0 ? 0 : 1);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"failing cleanup killed the process (status %#x)", status);
}

static void TestInitFailures()
{
	// A device NVKMS refuses (by status or by error) makes init_accelerant
	// fail with a reason, not crash and not succeed with a bad handle. The
	// build has NDEBUG, so asserts would not have caught it.
	struct Case {
		const char *name;
		void (*setup)();
		status_t want;		// 0: any error
	};
	const Case cases[] = {
		{"version mismatch", [] {
			sKernel.allocDeviceStatus = NVKMS_ALLOC_DEVICE_STATUS_VERSION_MISMATCH; },
			B_FROM_POSIX_ERROR(EPROTO)},
		{"no hardware", [] {
			sKernel.allocDeviceStatus = NVKMS_ALLOC_DEVICE_STATUS_NO_HARDWARE_AVAILABLE; },
			B_FROM_POSIX_ERROR(ENODEV)},
		{"core channel", [] {
			sKernel.allocDeviceStatus = NVKMS_ALLOC_DEVICE_STATUS_CORE_CHANNEL_ALLOC_FAILED; },
			0},
		{"ioctl error", [] { sKernel.failKmsOnce.insert(NVKMS_IOCTL_ALLOC_DEVICE); }, 0},
		// Any error on the host build, where NvRmApi.cpp gets Haiku's EPROTO
		// and this file Linux's (the errno collision run.sh mentions); on
		// Haiku both are the same and it must be EPROTO.
		{"RM version", [] { sKernel.rmVersion = "560.35.03"; },
#ifdef CURSOR_TEST_HOST
			0},
#else
			B_FROM_POSIX_ERROR(EPROTO)},
#endif
	};
	for (const Case &c : cases) {
		pid_t pid = fork();
		if (pid == 0) {
			sFailures = 0;
			c.setup();
			Hooks h;
			h.Load();
			int devFd = open("/dev/null", O_RDWR);
			status_t res = h.init(devFd);
			CHECK(res != B_OK && (c.want == 0 || res == c.want),
				"%s: init_accelerant returned %#x", c.name, (unsigned)res);
			close(devFd);
			_exit(sFailures == 0 ? 0 : 1);
		}
		int status = 0;
		waitpid(pid, &status, 0);
		CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
			"refused device (%s): status %#x", c.name, status);
	}
}

static void TestModes()
{
	// A high refresh mode is offered and chosen, and pixel clock limits keep
	// interlaced and progressive modes of one size apart.
	pid_t pid = fork();
	if (pid == 0) {
		sFailures = 0;
		sKernel.moreModes = true;
		Hooks h;
		h.Load();
		int devFd = open("/dev/null", O_RDWR);
		if (h.init(devFd) != B_OK) {
			fprintf(stderr, "FAIL: init_accelerant\n");
			_exit(1);
		}
		auto limits = (get_pixel_clock_limits)get_accelerant_hook(B_GET_PIXEL_CLOCK_LIMITS, nullptr);
		auto propose = (propose_display_mode)get_accelerant_hook(B_PROPOSE_DISPLAY_MODE, nullptr);
		CHECK(limits != nullptr && propose != nullptr, "mode hooks missing");
		uint32 count = h.modeCount();
		CHECK(count == 4, "%u modes (want 4)", count);
		if (limits == nullptr || propose == nullptr || count != 4)
			_exit(1);
		display_mode modes[4];
		h.modeList(modes);
		const display_mode *p60 = nullptr, *p144 = nullptr, *i60 = nullptr,
			*uhd = nullptr;
		for (const display_mode &m : modes) {
			if (m.timing.flags & B_TIMING_INTERLACED)
				i60 = &m;
			else if (m.timing.h_display == 3840)
				uhd = &m;
			else if (m.timing.pixel_clock == 356400)
				p144 = &m;
			else
				p60 = &m;
		}
		CHECK(p60 != nullptr && p144 != nullptr && i60 != nullptr && uhd != nullptr,
			"mode list");
		if (p60 == nullptr || p144 == nullptr || i60 == nullptr || uhd == nullptr)
			_exit(1);
		CHECK(uhd->timing.pixel_clock == 5184000, "2160p144 listed at %u kHz",
			uhd->timing.pixel_clock);

		uint32 low = 0, high = 0;
		display_mode m = *p60;
		CHECK(limits(&m, &low, &high) == B_OK && low == 148500 && high == 356400,
			"progressive limits %u..%u", low, high);
		m = *i60;
		CHECK(limits(&m, &low, &high) == B_OK && low == 74250 && high == 74250,
			"interlaced limits %u..%u (want the interlaced mode's only)", low, high);

		// Asking for 1920x1080 at 144 Hz with other timings gets the 144 Hz
		// mode; at 60 Hz, the 60 Hz one.
		display_mode lo {}, hi {};
		memset(&hi.timing, 0xff, sizeof(hi.timing));
		hi.virtual_width = hi.virtual_height = 0xffff;
		display_mode target = *p60;
		target.timing.pixel_clock = 356000;
		target.timing.h_sync_start += 8;
		CHECK(propose(&target, &lo, &hi) == B_OK && target.timing.pixel_clock == 356400,
			"proposed for 144 Hz: %u kHz", target.timing.pixel_clock);
		target = *p60;
		target.timing.pixel_clock = 148000;
		target.timing.h_sync_start += 8;
		CHECK(propose(&target, &lo, &hi) == B_OK && target.timing.pixel_clock == 148500,
			"proposed for 60 Hz: %u kHz", target.timing.pixel_clock);

		// Setting it hands NVKMS the clock in Hz without 32-bit wrap-around.
		display_mode set = *uhd;
		CHECK(h.setMode(&set) == B_OK, "set_display_mode 2160p144");
		CHECK(sKernel.lastSetModePixelClockHz == 5184000000ull,
			"NVKMS got %llu Hz for 2160p144",
			(unsigned long long)sKernel.lastSetModePixelClockHz);

		h.uninit();
		close(devFd);
		_exit(sFailures == 0 ? 0 : 1);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"mode test failed (status %#x)", status);
}

static void TestSecondGpu()
{
	// Two GPUs, app_server opened the second one's node: the accelerant
	// drives that GPU (RM device, NVKMS device, video memory mapped through
	// its node, a clone opening the same node). With a driver that cannot
	// say which GPU a node is, device 0, as before. Video memory is
	// reported, capped at the field's 32 bits.
	for (int newDriver = 1; newDriver >= 0; newDriver--) {
		pid_t pid = fork();
		if (pid == 0) {
			sFailures = 0;
			FakeKernel &k = sKernel;
			k.gpus = {{0x100, 0, 0}, {0x200, 1, 1}};
			k.accelerantGpu = 1;
			k.getGpuIdIoctl = newDriver != 0;
			const NvU32 want = newDriver ? 1 : 0;
			Hooks h;
			h.Load();
			int devFd = open("/dev/null", O_RDWR);
			if (h.init(devFd) != B_OK) {
				fprintf(stderr, "FAIL: init_accelerant\n");
				_exit(1);
			}
			CHECK(k.kmsDeviceId == want, "NVKMS device %u (want %u)", k.kmsDeviceId, want);
			bool rmDevice = false;
			for (auto &[handle, obj] : k.objects)
				if (obj.hClass == NV01_DEVICE_0)
					rmDevice = obj.deviceInstance == want;
			CHECK(rmDevice, "RM device is not %u", want);

			auto cloneSize = (accelerant_clone_info_size)get_accelerant_hook(
				B_ACCELERANT_CLONE_INFO_SIZE, nullptr);
			auto cloneInfo = (get_accelerant_clone_info)get_accelerant_hook(
				B_GET_ACCELERANT_CLONE_INFO, nullptr);
			auto deviceInfo = (get_accelerant_device_info)get_accelerant_hook(
				B_GET_ACCELERANT_DEVICE_INFO, nullptr);
			CHECK(cloneSize && cloneInfo && deviceInfo, "hooks missing");
			if (cloneSize && cloneInfo) {
				std::string clone(cloneSize(), '\0');
				cloneInfo(&clone[0]);
				clone.resize(strlen(clone.c_str()));
				std::string wantPath = newDriver ? "/dev/graphics/nvidia1" : "/dev/graphics/nvidia0";
				CHECK(clone == wantPath, "clone info \"%s\"", clone.c_str());
			}
			if (deviceInfo) {
				accelerant_device_info adi {};
				deviceInfo(&adi);
				CHECK(adi.memory == 0xffffffffu, "memory %#x (want the 32-bit cap)", adi.memory);
			}

			SetDisplayMode(h);
			CHECK(k.gpuNodeMaps > 0, "no video memory mapped through a GPU node");
			CHECK(k.wrongNodeMaps == 0, "%d mappings through another GPU's node", k.wrongNodeMaps);
			h.uninit();
			close(devFd);
			_exit(sFailures == 0 ? 0 : 1);
		}
		int status = 0;
		waitpid(pid, &status, 0);
		CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
			"second GPU test (%s driver) failed (status %#x)",
			newDriver ? "new" : "old", status);
	}
}

static void TestMultiHeadMst()
{
	// MST displays get output numbers when first seen, keep them across
	// unplug, and a display back at the same DP address gets its old one.
	pid_t pid = fork();
	if (pid == 0) {
		sFailures = 0;
		FakeKernel &k = sKernel;
		k.mst = true;
		k.mstDpys = {0x10};
		k.mstAddress[0x10] = "1.1";
		Hooks h;
		h.Load();
		int devFd = open("/dev/null", O_RDWR);
		if (h.init(devFd) != B_OK) {
			fprintf(stderr, "FAIL: init_accelerant\n");
			_exit(1);
		}
		SetDisplayMode(h);
		auto mh = (const multi_head_hooks*)get_accelerant_hook(B_MULTI_HEAD_HOOKS, nullptr);
		CHECK(mh != nullptr, "no multi-head table");
		if (mh == nullptr)
			_exit(1);
		extern NvPresent::Context gStubPresentContext;
		CHECK(gStubPresentContext.hotplug != nullptr, "no hot-plug callback");

		multi_head_info info {};
		CHECK(mh->count_outputs() == 2, "outputs at load: %u (want 2)",
			(unsigned)mh->count_outputs());
		CHECK(mh->get_output_info(0, &info) == B_OK
			&& (info.flags & B_OUTPUT_MST) == 0, "output 0 marked MST");
		CHECK(mh->get_output_info(1, &info) == B_OK
			&& (info.flags & B_OUTPUT_MST) && (info.flags & B_OUTPUT_CONNECTED)
			&& info.connector == B_CONNECTOR_DISPLAYPORT,
			"MST output 1 at load: flags %#x connector %u",
			(unsigned)info.flags, (unsigned)info.connector);

		// A second display on the hub.
		k.mstDpys.insert(0x20);
		k.mstAddress[0x20] = "1.2";
		gStubPresentContext.hotplug();
		CHECK(mh->count_outputs() == 3, "outputs after plugging 1.2: %u",
			(unsigned)mh->count_outputs());
		CHECK(mh->count_outputs() == 3, "a second count_outputs changed the count");

		// 1.1 unplugged: NVKMS frees its dpy; the output stays, unconnected.
		k.mstDpys.erase(0x10);
		gStubPresentContext.hotplug();
		CHECK(mh->count_outputs() == 3, "outputs after unplugging 1.1: %u",
			(unsigned)mh->count_outputs());
		info = {};
		CHECK(mh->get_output_info(1, &info) == B_OK
			&& (info.flags & B_OUTPUT_CONNECTED) == 0
			&& (info.flags & B_OUTPUT_MST)
			&& info.connector == B_CONNECTOR_DISPLAYPORT,
			"unplugged MST output: flags %#x connector %u",
			(unsigned)info.flags, (unsigned)info.connector);

		// 1.1 back, under a new dpy id: it takes output 1 again.
		k.mstDpys.insert(0x40);
		k.mstAddress[0x40] = "1.1";
		gStubPresentContext.hotplug();
		CHECK(mh->count_outputs() == 3, "outputs after replugging 1.1: %u (want 3)",
			(unsigned)mh->count_outputs());
		info = {};
		CHECK(mh->get_output_info(1, &info) == B_OK
			&& (info.flags & B_OUTPUT_CONNECTED), "replugged 1.1 not on output 1");

		// Unplugged and replaced by a display at another address: new number.
		k.mstDpys.erase(0x20);
		k.mstDpys.insert(0x80);
		k.mstAddress[0x80] = "1.3";
		gStubPresentContext.hotplug();
		CHECK(mh->count_outputs() == 4, "outputs after 1.3 replaced 1.2: %u (want 4)",
			(unsigned)mh->count_outputs());

		h.uninit();
		close(devFd);
		_exit(sFailures == 0 ? 0 : 1);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"MST test failed (status %#x)", status);
}

static void TestOutputModes()
{
	// A display other than the primary has its own mode list (MultiHead's
	// mode_count/get_mode_list for an output above 0), which Renga's
	// Displays page uses to change that display's mode: output 1 offers two
	// modes, output 0 four.
	pid_t pid = fork();
	if (pid == 0) {
		sFailures = 0;
		FakeKernel &k = sKernel;
		k.moreModes = true;
		k.mst = true;
		k.mstDpys = {0x10};
		k.mstAddress[0x10] = "1.1";
		k.mstModeCount[0x10] = 2;
		Hooks h;
		h.Load();
		int devFd = open("/dev/null", O_RDWR);
		if (h.init(devFd) != B_OK) {
			fprintf(stderr, "FAIL: init_accelerant\n");
			_exit(1);
		}
		// Output 0 offers four modes here; SetDisplayMode() expects one.
		CHECK(h.modeCount() == 4, "output 0: %u modes (want 4)", h.modeCount());
		display_mode outputZero[4] {};
		h.modeList(outputZero);
		CHECK(h.setMode(&outputZero[0]) == B_OK, "set_display_mode failed");
		NvMultiHead *mh = NvAccelerantMultiHead();
		CHECK(mh != nullptr && mh->Count() == 2, "outputs: %u",
			mh != nullptr ? mh->Count() : 0);
		if (mh == nullptr || mh->Count() != 2)
			_exit(1);

		uint32 count = mh->ModeCount(1);
		CHECK(count == 2, "output 1: %u modes (want 2)", count);
		if (count == 2) {
			display_mode modes[2] {};
			CHECK(mh->GetModeList(1, modes) == B_OK, "output 1: no list");
			bool p60 = false, p144 = false;
			for (const display_mode &m : modes) {
				if (m.timing.h_display != 1920 || m.timing.v_display != 1080)
					continue;
				uint32 hz = (uint32)((uint64)m.timing.pixel_clock * 1000
					/ ((uint64)m.timing.h_total * m.timing.v_total));
				p60 |= hz == 60;
				p144 |= hz == 144;
			}
			CHECK(p60 && p144, "output 1: 1080p60 %d, 1080p144 %d", p60, p144);
		}
		// The list is per output: asking for output 1 left output 0's alone.
		CHECK(h.modeCount() == 4, "output 0 after output 1: %u modes",
			h.modeCount());

		h.uninit();
		close(devFd);
		_exit(sFailures == 0 ? 0 : 1);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"per-output mode list test failed (status %#x)", status);
}

static void TestGamma()
{
	pid_t pid = fork();
	if (pid == 0) {
		sFailures = 0;
		FakeKernel &k = sKernel;
		Hooks h;
		h.Load();
		int devFd = open("/dev/null", O_RDWR);
		if (h.init(devFd) != B_OK) {
			fprintf(stderr, "FAIL: init_accelerant\n");
			_exit(1);
		}
		NvMultiHead *mh = NvAccelerantMultiHead();
		CHECK(mh != nullptr, "no multi-head table");
		if (mh == nullptr)
			_exit(1);
		SetDisplayMode(h);
		CHECK(k.lutSpecifiedInModeset == 1 && !k.lutEnabled,
			"mode set without a ramp: specified %d, enabled %d",
			k.lutSpecifiedInModeset, k.lutEnabled);

		// 256 entries: red inverted, green identity, blue a constant.
		uint16 r[256], g[256], b[256];
		for (int i = 0; i < 256; i++) {
			r[i] = (uint16)(65535 - i * 257);
			g[i] = (uint16)(i * 257);
			b[i] = 0x8000;
		}
		CHECK(mh->SetGamma(0, r, g, b, 256) == B_OK, "SetGamma 256");
		CHECK(k.setLutCalls == 1 && k.lutEnabled, "SET_LUT not sent or not enabled");
		CHECK(k.lut.red[0] == 65535 && k.lut.red[1023] == 0, "red ends %u %u",
			k.lut.red[0], k.lut.red[1023]);
		int worst = 0;
		for (int i = 0; i < 1024; i++) {
			int want = (int)((i * 65535 + 511) / 1023);
			worst = std::max(worst, std::abs((int)k.lut.green[i] - want));
		}
		CHECK(worst <= 1, "identity ramp resampled off by up to %d", worst);
		CHECK(k.lut.blue[0] == 0x8000 && k.lut.blue[700] == 0x8000, "constant ramp");
		bool monotonic = true;
		for (int i = 1; i < 1024; i++)
			monotonic = monotonic && k.lut.red[i] <= k.lut.red[i - 1];
		CHECK(monotonic, "decreasing ramp not monotonic after resampling");

		// The next mode set carries it.
		k.lutEnabled = false;
		SetDisplayMode(h);
		CHECK(k.lutEnabled && k.lut.red[0] == 65535, "mode set dropped the ramp");

		// Two entries: a straight line.
		uint16 two[2] = {0, 65535};
		CHECK(mh->SetGamma(0, two, two, two, 2) == B_OK, "SetGamma 2");
		CHECK(k.lut.red[0] == 0 && k.lut.red[1023] == 65535
			&& std::abs((int)k.lut.red[512] - 32800) <= 1, "2-entry ramp: %u",
			k.lut.red[512]);

		// A refused SET_LUT keeps the previous ramp for later mode sets.
		k.failKmsOnce.insert(NVKMS_IOCTL_SET_LUT);
		CHECK(mh->SetGamma(0, r, g, b, 256) != B_OK, "failed SET_LUT reported OK");
		SetDisplayMode(h);
		CHECK(k.lutEnabled && k.lut.red[0] == 0, "refused ramp used at the next mode set");

		// Bad arguments change nothing.
		int calls = k.setLutCalls;
		CHECK(mh->SetGamma(0, r, g, b, 1) == B_BAD_VALUE, "size 1 accepted");
		CHECK(mh->SetGamma(0, r, g, b, NvMultiHead::kMaxGammaSize + 1) == B_BAD_VALUE,
			"oversized ramp accepted");
		CHECK(mh->SetGamma(0, r, nullptr, b, 256) == B_BAD_VALUE, "missing channel accepted");
		CHECK(mh->SetGamma(99, r, g, b, 256) == B_BAD_INDEX, "output 99 accepted");
		CHECK(k.setLutCalls == calls, "a refused call reached NVKMS");

		// Reset.
		CHECK(mh->SetGamma(0, nullptr, nullptr, nullptr, 0) == B_OK, "reset");
		CHECK(!k.lutEnabled, "reset left the LUT on");
		SetDisplayMode(h);
		CHECK(!k.lutEnabled, "mode set after reset turned the LUT on");

		h.uninit();
		close(devFd);
		_exit(sFailures == 0 ? 0 : 1);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"gamma test failed (status %#x)", status);
}

static void TestHdr()
{
	pid_t pid = fork();
	if (pid == 0) {
		sFailures = 0;
		FakeKernel &k = sKernel;
		Hooks h;
		h.Load();
		int devFd = open("/dev/null", O_RDWR);
		if (h.init(devFd) != B_OK) {
			fprintf(stderr, "FAIL: init_accelerant\n");
			_exit(1);
		}
		NvMultiHead *mh = NvAccelerantMultiHead();
		CHECK(mh != nullptr, "no multi-head table");
		if (mh == nullptr)
			_exit(1);

		// SDR: every mode set says so, which a display without HDR accepts.
		SetDisplayMode(h);
		CHECK(k.hdrSpecifiedInModeset == 1 && !k.hdrInfoFrame
			&& k.colorimetry == NVKMS_OUTPUT_COLORIMETRY_DEFAULT,
			"SDR mode set: specified %d, infoframe %d", k.hdrSpecifiedInModeset,
			k.hdrInfoFrame);

		NvKmsHDRStaticMetadata md {};
		md.displayPrimaries[0] = {35400, 14600};	// BT.2020 red
		md.whitePoint = {15635, 16450};				// D65
		md.maxDisplayMasteringLuminance = 1000;
		md.maxCLL = 1000;
		md.maxFALL = 400;

		// A display without HDR: refused before NVKMS sees anything.
		CHECK(!mh->SupportsHdr(0), "SDR display reported as HDR");
		CHECK(mh->SetHdr(0, &md, NVKMS_INFOFRAME_EOTF_ST2084) == B_NOT_SUPPORTED,
			"HDR on an SDR display not refused");
		CHECK(k.hdrFlips == 0, "a refused SetHdr flipped");

		k.hdrCapable = true;
		CHECK(mh->SupportsHdr(0), "HDR display not reported");
		CHECK(mh->SetHdr(0, &md, NVKMS_INFOFRAME_EOTF_SDR_GAMMA) == B_BAD_VALUE,
			"SDR EOTF accepted for HDR");
		CHECK(mh->SetHdr(99, &md, NVKMS_INFOFRAME_EOTF_ST2084) == B_BAD_INDEX,
			"output 99 accepted");
		CHECK(k.hdrFlips == 0, "a refused SetHdr flipped");

		// On, applied at once by a flip that touches no layer.
		CHECK(mh->SetHdr(0, &md, NVKMS_INFOFRAME_EOTF_ST2084) == B_OK, "SetHdr PQ");
		CHECK(k.hdrFlips == 1 && k.hdrInfoFrame && k.hdrEotf == NVKMS_INFOFRAME_EOTF_ST2084
			&& k.colorimetry == NVKMS_OUTPUT_COLORIMETRY_BT2100,
			"HDR flip: flips %d, infoframe %d, eotf %d, colorimetry %d", k.hdrFlips,
			k.hdrInfoFrame, k.hdrEotf, k.colorimetry);
		CHECK(memcmp(&k.hdrMetadata, &md, sizeof(md)) == 0, "metadata not passed through");
		CHECK(!k.tfSpecified, "the transfer function was set (the ramp would be ignored)");

		// Kept across mode sets.
		k.hdrInfoFrame = false;
		SetDisplayMode(h);
		CHECK(k.hdrInfoFrame && k.colorimetry == NVKMS_OUTPUT_COLORIMETRY_BT2100,
			"mode set dropped HDR");

		// Another display without HDR plugged in: the mode set goes through in
		// SDR, and HDR comes back with an HDR display.
		k.hdrCapable = false;
		int modesets = k.modesets;
		SetDisplayMode(h);
		CHECK(k.modesets == modesets + 1 && !k.hdrInfoFrame
			&& k.colorimetry == NVKMS_OUTPUT_COLORIMETRY_DEFAULT,
			"mode set on an SDR display: modesets %d, infoframe %d", k.modesets - modesets,
			k.hdrInfoFrame);
		k.hdrCapable = true;
		SetDisplayMode(h);
		CHECK(k.hdrInfoFrame, "HDR not restored on an HDR display");

		// HLG.
		CHECK(mh->SetHdr(0, &md, NVKMS_INFOFRAME_EOTF_HLG) == B_OK
			&& k.hdrEotf == NVKMS_INFOFRAME_EOTF_HLG, "HLG");

		// A refused flip keeps the previous state for later mode sets.
		k.failKmsOnce.insert(NVKMS_IOCTL_FLIP);
		CHECK(mh->SetHdr(0, nullptr, NVKMS_INFOFRAME_EOTF_SDR_GAMMA) != B_OK,
			"failed flip reported OK");
		SetDisplayMode(h);
		CHECK(k.hdrInfoFrame && k.hdrEotf == NVKMS_INFOFRAME_EOTF_HLG,
			"refused change used at the next mode set");

		// Off.
		CHECK(mh->SetHdr(0, nullptr, NVKMS_INFOFRAME_EOTF_SDR_GAMMA) == B_OK, "off");
		CHECK(!k.hdrInfoFrame && k.colorimetry == NVKMS_OUTPUT_COLORIMETRY_DEFAULT,
			"off left HDR signalling on");
		SetDisplayMode(h);
		CHECK(!k.hdrInfoFrame, "mode set after off turned HDR on");

		h.uninit();
		close(devFd);
		_exit(sFailures == 0 ? 0 : 1);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"HDR test failed (status %#x)", status);
}

static std::vector<uint8_t> MakeEdid(uint8_t serial)
{
	std::vector<uint8_t> e(128, 0);
	const uint8_t header[8] = {0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0};
	memcpy(e.data(), header, 8);
	e[8] = 0x10; e[9] = 0xac;	// a manufacturer id
	e[12] = serial;
	e[18] = 1; e[19] = 4;		// EDID 1.4
	uint8_t sum = 0;
	for (int i = 0; i < 127; i++)
		sum += e[i];
	e[127] = (uint8_t)(0x100 - sum);
	return e;
}

static void TestDdcBrightness()
{
	// The wire format, against the DDC/CI 1.1 examples: Get VCP 0x10 is
	// 51 82 01 10 AC, Set VCP 0x10 to 50 is 51 84 03 10 00 32 9A.
	{
		uint8_t m[8];
		CHECK(NvDdc::EncodeGetVcp(0x10, m) == 5 && m[0] == 0x51 && m[1] == 0x82
			&& m[2] == 0x01 && m[3] == 0x10 && m[4] == 0xac, "Get VCP bytes");
		CHECK(NvDdc::EncodeSetVcp(0x10, 50, m) == 7 && m[4] == 0 && m[5] == 0x32
			&& m[6] == 0x9a, "Set VCP bytes: checksum %#x", m[6]);
		uint8_t r[11] = {0x6e, 0x88, 0x02, 0x00, 0x10, 0x00, 0x00, 0x64, 0x00, 0x32, 0};
		uint8_t sum = 0x50;
		for (int i = 0; i < 10; i++)
			sum ^= r[i];
		r[10] = sum;
		uint16 cur = 0, max = 0;
		CHECK(NvDdc::DecodeGetVcpReply(r, 11, 0x10, cur, max) && cur == 50 && max == 100,
			"reply decode");
		r[10] ^= 1;
		CHECK(!NvDdc::DecodeGetVcpReply(r, 11, 0x10, cur, max), "bad checksum accepted");
	}

	pid_t pid = fork();
	if (pid == 0) {
		sFailures = 0;
		sHardwareCursorSetting = "ddc";
		FakeKernel &k = sKernel;
		auto ours = MakeEdid(1), other = MakeEdid(2);
		k.displayEdid = ours;
		k.monitors.resize(4);
		k.monitors[0].port = 3;					// a port with nothing on it
		k.monitors[1] = {.port = 5, .present = true, .edid = other,
			.brightness = 60, .maximum = 100};	// another display
		// slot 2 free
		k.monitors[3] = {.port = 7, .present = true, .edid = ours,
			.brightness = 30, .maximum = 100};

		auto get = (get_brightness)get_accelerant_hook(B_GET_BRIGHTNESS, nullptr);
		auto set = (set_brightness)get_accelerant_hook(B_SET_BRIGHTNESS, nullptr);
		CHECK(get != nullptr && set != nullptr, "ddc_brightness true: no brightness hooks");
		if (get == nullptr || set == nullptr)
			_exit(1);
		Hooks h;
		h.Load();
		int devFd = open("/dev/null", O_RDWR);
		if (h.init(devFd) != B_OK) {
			fprintf(stderr, "FAIL: init_accelerant\n");
			_exit(1);
		}
		SetDisplayMode(h);

		float b = -1;
		CHECK(get(&b) == B_OK && std::fabs(b - 0.30f) < 0.001f, "brightness %f (want 0.30)", b);
		CHECK(set(0.75f) == B_OK && k.monitors[3].brightness == 75,
			"set 0.75: monitor at %u", k.monitors[3].brightness);
		CHECK(k.monitors[1].ddcWrites == 0, "DDC/CI sent to the other display");
		// app_server reads back right after a write: answered with the
		// written value, without a DDC/CI read (one that would see this
		// monitor's old value, as one still applying the write may).
		int before = k.monitors[3].ddcWrites;
		k.monitors[3].brightness = 30;
		b = -1;
		CHECK(get(&b) == B_OK && std::fabs(b - 0.75f) < 0.001f
			&& k.monitors[3].ddcWrites == before,
			"read after a write: %f, %d DDC/CI message(s)", b,
			k.monitors[3].ddcWrites - before);
		k.monitors[3].brightness = 75;
		CHECK(set(1.5f) == B_BAD_VALUE && set(-0.1f) == B_BAD_VALUE
			&& set(std::nanf("")) == B_BAD_VALUE, "out-of-range brightness accepted");
		CHECK(k.monitors[3].brightness == 75, "a refused value reached the display");
		CHECK(get(nullptr) == B_BAD_VALUE, "get(nullptr)");

		// Later reads ask the monitor again (its own buttons may change it).
		usleep(NvDdc::kWrittenValueTime + 10000);
		k.monitors[3].brightness = 40;
		before = k.monitors[3].ddcWrites;
		CHECK(get(&b) == B_OK && std::fabs(b - 0.40f) < 0.001f
			&& k.monitors[3].ddcWrites > before, "a later read: %f", b);
		k.monitors[3].brightness = 75;

		// A write the monitor did not take: the next read asks it.
		k.monitors[3].ddc = false;
		CHECK(set(0.2f) != B_OK, "a write to a display without DDC/CI");
		k.monitors[3].ddc = true;
		before = k.monitors[3].ddcWrites;
		CHECK(get(&b) == B_OK && std::fabs(b - 0.75f) < 0.001f
			&& k.monitors[3].ddcWrites > before, "read after a failed write: %f", b);

		// A garbled reply is retried once.
		k.monitors[3].corruptReplies = 1;
		b = -1;
		CHECK(get(&b) == B_OK && std::fabs(b - 0.75f) < 0.001f, "retry after a bad reply");
		k.monitors[3].corruptReplies = 2;
		CHECK(get(&b) != B_OK, "two bad replies accepted");

		// A display that does not answer DDC/CI: an error, no slider.
		k.monitors[3].ddc = false;
		CHECK(get(&b) != B_OK, "display without DDC/CI reported a brightness");
		k.monitors[3].ddc = true;

		// Another monitor on the output: found by its EDID, and the value
		// just written to the first is not its answer.
		CHECK(set(0.9f) == B_OK, "set before the monitor change");
		k.displayEdid = other;
		b = -1;
		CHECK(get(&b) == B_OK && std::fabs(b - 0.60f) < 0.001f,
			"after a monitor change: %f (want 0.60)", b);

		// A display whose EDID no adapter has (MST, say): nothing is sent.
		k.displayEdid = MakeEdid(3);
		int writes = k.monitors[1].ddcWrites + k.monitors[3].ddcWrites;
		CHECK(get(&b) == B_ENTRY_NOT_FOUND, "no adapter: %s", "found one");
		CHECK(set(0.5f) == B_ENTRY_NOT_FOUND, "no adapter: set");
		CHECK(k.monitors[1].ddcWrites + k.monitors[3].ddcWrites == writes,
			"DDC/CI sent with no matching display");

		CHECK(k.monitors[1].earlyReads == 0 && k.monitors[3].earlyReads == 0,
			"replies read before the 40 ms DDC/CI delay");

		h.uninit();
		close(devFd);
		_exit(sFailures == 0 ? 0 : 1);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"DDC/CI test failed (status %#x)", status);
}

static void TestDdcPerOutput()
{
	// Output 0 and output 1, each with its own monitor: each output finds its
	// own and keeps it, so alternating between them searches the buses once
	// per output. Output 1 is an MST display only because that is how the
	// fake makes a second output; on hardware MST displays have no I2C
	// adapter (as on Linux), and output 1 would be a display on another
	// connector.
	pid_t pid = fork();
	if (pid == 0) {
		sFailures = 0;
		FakeKernel &k = sKernel;
		auto first = MakeEdid(1), second = MakeEdid(2);
		k.displayEdid = first;
		k.mst = true;
		k.mstDpys = {0x10};
		k.mstAddress[0x10] = "1.1";
		k.mstEdid[0x10] = second;
		k.monitors.resize(2);
		k.monitors[0] = {.port = 5, .present = true, .edid = second,
			.brightness = 60, .maximum = 100};
		k.monitors[1] = {.port = 7, .present = true, .edid = first,
			.brightness = 30, .maximum = 100};
		Hooks h;
		h.Load();
		int devFd = open("/dev/null", O_RDWR);
		if (h.init(devFd) != B_OK) {
			fprintf(stderr, "FAIL: init_accelerant\n");
			_exit(1);
		}
		SetDisplayMode(h);
		NvMultiHead *mh = NvAccelerantMultiHead();
		CHECK(mh != nullptr && mh->Count() == 2, "outputs: %u",
			mh != nullptr ? mh->Count() : 0);
		if (mh == nullptr || mh->Count() != 2)
			_exit(1);

		float b = -1;
		CHECK(mh->Brightness(1, false, b) == B_OK && std::fabs(b - 0.60f) < 0.001f,
			"output 1: %f (want 0.60)", b);
		CHECK(mh->Brightness(0, false, b) == B_OK && std::fabs(b - 0.30f) < 0.001f,
			"output 0: %f (want 0.30)", b);
		float v = 0.8f;
		CHECK(mh->Brightness(1, true, v) == B_OK && k.monitors[0].brightness == 80
			&& k.monitors[1].brightness == 30, "set output 1: %u, output 0's monitor %u",
			k.monitors[0].brightness, k.monitors[1].brightness);
		CHECK(mh->Brightness(0, false, b) == B_OK && std::fabs(b - 0.30f) < 0.001f
			&& mh->Brightness(1, false, b) == B_OK && std::fabs(b - 0.80f) < 0.001f,
			"after the set");
		CHECK(k.getAdaptersCalls == 2, "bus searches: %d (want one per output)",
			k.getAdaptersCalls);
		CHECK(mh->Brightness(2, false, b) == B_BAD_INDEX, "output 2 accepted");

		h.uninit();
		close(devFd);
		_exit(sFailures == 0 ? 0 : 1);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"per-output DDC/CI test failed (status %#x)", status);
}

// The retrace semaphore (NvRetrace.h): a wait ends at the next vblank, a
// vblank with nobody waiting leaves nothing behind, and the repeating
// vblank request is there from the start, so the first wait after an idle
// moment ends at a vblank too.
static void TestRetrace()
{
	pid_t pid = fork();
	if (pid == 0) {
		sFailures = 0;
		sHardwareCursorSetting = "retrace";
		FakeKernel &k = sKernel;
		auto getSem = (accelerant_retrace_semaphore)get_accelerant_hook(
			B_ACCELERANT_RETRACE_SEMAPHORE, nullptr);
		CHECK(getSem != nullptr, "vertical_retrace true: no retrace hook");
		if (getSem == nullptr)
			_exit(1);
		Hooks h;
		h.Load();
		int devFd = open("/dev/null", O_RDWR);
		if (h.init(devFd) != B_OK) {
			fprintf(stderr, "FAIL: init_accelerant\n");
			_exit(1);
		}
		SetDisplayMode(h);

		const sem_id sem = getSem();
		CHECK(sem >= 0, "retrace semaphore %" B_PRId32, sem);
		CHECK(getSem() == sem, "a second call made another semaphore");

		// The request is made at once, nobody waiting.
		for (int i = 0; i < 100 && k.VblankRequests() == 0; i++)
			usleep(1000);
		CHECK(k.VblankRequests() == 1, "%zu vblank requests after the semaphore was made",
			k.VblankRequests());

		// A wait without vblanks ends by its timeout and leaves the count
		// at 0.
		status_t status = acquire_sem_etc(sem, 1, B_RELATIVE_TIMEOUT, 300000);
		CHECK(status == B_TIMED_OUT, "wait without a vblank: %#x", (unsigned)status);
		int32 count = -1;
		CHECK(get_sem_count(sem, &count) == B_OK && count == 0, "count %" B_PRId32
			" after a timed-out wait", count);

		// A wait ends at the vblank.
		std::thread vblank([&k] {
			for (int i = 0; i < 100 && k.VblankRequests() == 0; i++)
				usleep(10000);
			usleep(20000);
			k.FireVblank();
		});
		bigtime_t start = system_time();
		status = acquire_sem_etc(sem, 1, B_RELATIVE_TIMEOUT, 3000000);
		bigtime_t waited = system_time() - start;
		vblank.join();
		CHECK(status == B_OK && waited < 2000000, "wait for a vblank: %#x after %" B_PRId64
			" us", (unsigned)status, waited);

		// Two waiters, one vblank: both wake.
		std::atomic<int> woke {0};
		auto waiter = [&woke, sem] {
			if (acquire_sem_etc(sem, 1, B_RELATIVE_TIMEOUT, 2000000) == B_OK)
				woke++;
		};
		std::thread w1(waiter), w2(waiter);
		for (int i = 0; i < 200; i++) {
			if (get_sem_count(sem, &count) == B_OK && count == -2)
				break;
			usleep(5000);
		}
		k.FireVblank();
		w1.join();
		w2.join();
		CHECK(woke == 2, "%d of 2 waiters woke at one vblank", woke.load());

		// Vblanks with nobody waiting are not stored up.
		for (int i = 0; i < 5; i++) {
			k.FireVblank();
			usleep(5000);
		}
		usleep(50000);
		CHECK(get_sem_count(sem, &count) == B_OK && count == 0,
			"count %" B_PRId32 " after vblanks nobody waited for", count);
		CHECK(acquire_sem_etc(sem, 1, B_RELATIVE_TIMEOUT, 0) == B_WOULD_BLOCK,
			"a wait did not wait");

		// After a second with nobody waiting, a wait still ends at the next
		// vblank, not by its timeout: the request stayed.
		usleep(1200000);
		CHECK(k.VblankRequests() == 1, "%zu vblank requests after an idle second",
			k.VblankRequests());
		std::thread late([&k] {
			usleep(5000);
			k.FireVblank();
		});
		start = system_time();
		status = acquire_sem_etc(sem, 1, B_RELATIVE_TIMEOUT, 50000);
		waited = system_time() - start;
		late.join();
		CHECK(status == B_OK, "first wait after idle: %#x after %" B_PRId64 " us",
			(unsigned)status, waited);

		h.uninit();
		close(devFd);
		CHECK(get_sem_count(sem, &count) == B_BAD_SEM_ID, "semaphore left after uninit");
		CHECK(k.fds.empty(), "%zu device fds left open after uninit", k.fds.size());
		_exit(sFailures == 0 ? 0 : 1);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"retrace test failed (status %#x)", status);
}

static void TestDisabledBySettings()
{
	// The hooks read the setting once per process; run this in a child.
	pid_t pid = fork();
	if (pid == 0) {
		sFailures = 0;
		sHardwareCursorSetting = "false";
		bool none = get_accelerant_hook(B_MOVE_CURSOR, nullptr) == nullptr
			&& get_accelerant_hook(B_SHOW_CURSOR, nullptr) == nullptr
			&& get_accelerant_hook(B_SET_CURSOR_BITMAP, nullptr) == nullptr
			&& get_accelerant_hook(B_GET_CURSOR_MAX_SIZE, nullptr) == nullptr;
		CHECK(none, "hardware_cursor false still exports cursor hooks");
		CHECK(get_accelerant_hook(B_GET_BRIGHTNESS, nullptr) == nullptr
			&& get_accelerant_hook(B_SET_BRIGHTNESS, nullptr) == nullptr,
			"brightness hooks without ddc_brightness");
		CHECK(get_accelerant_hook(B_ACCELERANT_RETRACE_SEMAPHORE, nullptr) == nullptr,
			"retrace semaphore without vertical_retrace");
		CHECK(sSettingsHandles == 0, "settings handle leaked");
		_exit(sFailures == 0 ? 0 : 1);
	}
	int status = 0;
	waitpid(pid, &status, 0);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0, "settings opt-out test failed");
}

#ifdef PRESENT_TEST
#include "present-test.inc"
#else
int main()
{
	TestDisabledBySettings();
	TestTimingEnabled();
	TestCleanupFailures();
	TestInitFailures();
	TestModes();
	TestSecondGpu();
	TestHardwareCursor();
	TestMultiHeadMst();
	TestOutputModes();
	TestGamma();
	TestHdr();
	TestDdcBrightness();
	TestDdcPerOutput();
	TestRetrace();

	FakeKernel &k = sKernel;
	CHECK(k.objects.empty(), "%zu RM objects left after uninit", k.objects.size());
	CHECK(k.mappings.empty(), "%zu RM mappings left after uninit", k.mappings.size());
	CHECK(k.areas.empty(), "%zu areas left after uninit", k.areas.size());
	CHECK(k.surfaces.empty(), "%zu NVKMS surfaces left after uninit", k.surfaces.size());
	CHECK(k.fds.empty(), "%zu device fds left open after uninit", k.fds.size());
	CHECK(k.staleAreaDeletes == 0, "%d delete_area() calls on areas that were already gone", k.staleAreaDeletes);
	CHECK(sSettingsHandles == 0, "settings handle leaked");

	if (sFailures != 0) {
		fprintf(stderr, "%d check(s) failed\n", sFailures);
		return 1;
	}
	printf("all checks passed\n");
	return 0;
}
#endif	// PRESENT_TEST
