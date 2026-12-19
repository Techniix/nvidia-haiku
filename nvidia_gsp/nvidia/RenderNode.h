#pragma once

/*
 * The DRM render node of a GPU, devfs dri/renderD<128+N> (GPU item step 2,
 * docs/RENGA-REQUESTS.md "render nodes"): what Renguin shows Linux programs
 * as /dev/dri/renderD<128+N> and reads for /sys/class/drm.
 *
 * Opening it allocates no RM client and does not start the GPU: Renguin
 * opens every render node each time /sys/class/drm is read. It answers
 * DRM_IOCTL_VERSION, GET_UNIQUE and GET_CAP itself (DrmRenderNode.cpp) and
 * passes the syncobj requests to Renga's module with the descriptor's own
 * handle table; anything else is ENOTTY for now.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <drivers/Drivers.h>
#include <lock.h>

#include "Drivers_cpp.h"


class NvHaikuDevice;
struct syncobj_file;


class NvHaikuRenderNode {
public:
	NvHaikuRenderNode(NvHaikuDevice *device) : fDevice(device) {}

	NvHaikuDevice *Device() const {return fDevice;}
	status_t Open(uint32 flags, DevfsNodeHandle &handle);

private:
	NvHaikuDevice *fDevice;
};


class NvHaikuRenderNodeHandle {
public:
	NvHaikuRenderNodeHandle(NvHaikuRenderNode *node);
	~NvHaikuRenderNodeHandle();

	status_t Close();
	status_t Control(uint32 op, void *data, size_t length);

private:
	NvHaikuRenderNode *fNode;
	mutex fSyncobjLock = MUTEX_INITIALIZER("nvidia render node syncobj");
	syncobj_file *fSyncobjFile = nullptr;
};


// "dri/renderD<minor>" for GPU \a index.
constexpr uint32 kNvRenderNodeFirstMinor = 128;
#define NV_RENDER_NODE_NAME "dri/renderD"

extern const device_hooks gNvHaikuRenderNodeClass;
