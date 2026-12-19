/*
 * Host test of the render node's own DRM requests
 * (nvidia_gsp/nvidia/DrmRenderNode.cpp): Linux's numbers and layouts,
 * nvidia-drm's answers, Linux's length rules, and what Renguin's
 * read_drm_nodes()/node_pci() expect of GET_UNIQUE.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <stdio.h>
#include <string.h>

#include <string>

#include "DrmRenderNode.h"


static int sFailures = 0;
static int sChecks = 0;
#define CHECK(cond, ...) do { \
	sChecks++; \
	if (!(cond)) { \
		sFailures++; \
		fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
		fprintf(stderr, __VA_ARGS__); \
		fputc('\n', stderr); \
	} \
} while (0)


static bool sFailCopies = false;

static bool
Copy(void *to, const void *from, size_t length)
{
	if (sFailCopies)
		return false;
	memcpy(to, from, length);
	return true;
}

static const drm::Copier kCopier = {Copy, Copy};


int
main()
{
	using namespace drm;

	// Linux's numbers (from <drm/drm.h> on x86_64).
	CHECK(kIoctlVersion == 0xC0406400u, "VERSION %#x", kIoctlVersion);
	CHECK(kIoctlGetUnique == 0xC0106401u, "GET_UNIQUE %#x", kIoctlGetUnique);
	CHECK(kIoctlGetCap == 0xC010640Cu, "GET_CAP %#x", kIoctlGetCap);
	// DRM_IOCTL_SYNCOBJ_CREATE, _IOWR('d', 0xBF, struct drm_syncobj_create
	// (8 bytes)): the encoder agrees with the syncobj numbers Renga uses.
	CHECK(LinuxIowr(kDrmType, 0xBF, 8) == 0xC00864BFu, "SYNCOBJ_CREATE");
	CHECK(IocType(kIoctlGetCap) == 'd' && IocNr(kIoctlGetCap) == 0x0c
		&& IocSize(kIoctlGetCap) == 16, "decoding");

	NodeIdentity gpu = {0, 0x01, 0x00, 0, true, false};

	// GET_UNIQUE: the bus id in nvidia-drm's form; node_pci() wants exactly
	// 16 characters with ':' at 8 and 11 and '.' at 14.
	{
		char text[32];
		CHECK(FormatUnique(gpu, text) == 16
			&& strcmp(text, "pci:0000:01:00.0") == 0, "unique %s", text);
		CHECK(text[8] == ':' && text[11] == ':' && text[14] == '.',
			"node_pci() form");
		NodeIdentity other = {0, 0x2b, 0x1f, 7, false, false};
		FormatUnique(other, text);
		CHECK(strcmp(text, "pci:0000:2b:1f.7") == 0, "hex: %s", text);

		// Renguin's request: a 63-byte buffer.
		char buffer[64];
		memset(buffer, 'x', sizeof(buffer));
		Unique request = {63, (uint64_t)(uintptr_t)buffer};
		CHECK(HandleIoctl(gpu, kIoctlGetUnique, &request, kCopier)
			== Error::None, "GET_UNIQUE");
		CHECK(request.length == 16 && memcmp(buffer, "pci:0000:01:00.0", 16) == 0
			&& buffer[16] == 'x', "copied without NUL: %.20s, length %llu",
			buffer, (unsigned long long)request.length);
		// Too small: nothing copied, the length given back (libdrm asks
		// twice: once for the length, once with a buffer).
		memset(buffer, 'x', sizeof(buffer));
		request = {8, (uint64_t)(uintptr_t)buffer};
		CHECK(HandleIoctl(gpu, kIoctlGetUnique, &request, kCopier)
			== Error::None && request.length == 16 && buffer[0] == 'x',
			"too small: length %llu", (unsigned long long)request.length);
		request = {0, 0};
		CHECK(HandleIoctl(gpu, kIoctlGetUnique, &request, kCopier)
			== Error::None && request.length == 16, "length query");
	}

	// VERSION: nvidia-drm's name, date and description, Linux's rules.
	{
		char name[32], date[32], description[64];
		memset(name, 0, sizeof(name));
		memset(date, 0, sizeof(date));
		memset(description, 0, sizeof(description));
		Version version = {7, 7, 7, sizeof(name) - 1, (uint64_t)(uintptr_t)name,
			sizeof(date) - 1, (uint64_t)(uintptr_t)date,
			sizeof(description) - 1, (uint64_t)(uintptr_t)description};
		CHECK(HandleIoctl(gpu, kIoctlVersion, &version, kCopier)
			== Error::None, "VERSION");
		CHECK(strcmp(name, "nvidia-drm") == 0 && version.nameLength == 10,
			"name %s %llu", name, (unsigned long long)version.nameLength);
		CHECK(strcmp(date, "20160202") == 0 && version.dateLength == 8,
			"date %s", date);
		CHECK(strcmp(description, "NVIDIA DRM driver") == 0
			&& version.descriptionLength == 17, "description %s", description);
		CHECK(version.major == 0 && version.minor == 0
			&& version.patchlevel == 0, "version numbers");

		// libdrm's drmGetVersion() asks for the lengths first (NULL
		// buffers, zero lengths).
		Version lengths = {};
		CHECK(HandleIoctl(gpu, kIoctlVersion, &lengths, kCopier) == Error::None
			&& lengths.nameLength == 10 && lengths.dateLength == 8
			&& lengths.descriptionLength == 17, "length query");
		// A short buffer gets the start, no NUL.
		char shortName[4] = {'x', 'x', 'x', 'x'};
		Version partial = {};
		partial.nameLength = 3;
		partial.name = (uint64_t)(uintptr_t)shortName;
		CHECK(HandleIoctl(gpu, kIoctlVersion, &partial, kCopier) == Error::None
			&& memcmp(shortName, "nvix", 4) == 0 && partial.nameLength == 10,
			"short: %.4s", shortName);
	}

	// GET_CAP.
	{
		GetCap cap = {kCapSyncobj, 99};
		CHECK(HandleIoctl(gpu, kIoctlGetCap, &cap, kCopier) == Error::None
			&& cap.value == 1, "syncobj with the module");
		cap = {kCapSyncobjTimeline, 99};
		CHECK(HandleIoctl(gpu, kIoctlGetCap, &cap, kCopier) == Error::None
			&& cap.value == 1, "timeline");
		NodeIdentity noModule = gpu;
		noModule.syncobj = false;
		cap = {kCapSyncobj, 99};
		CHECK(HandleIoctl(noModule, kIoctlGetCap, &cap, kCopier) == Error::None
			&& cap.value == 0, "syncobj without the module");
		cap = {kCapPrime, 99};
		CHECK(HandleIoctl(gpu, kIoctlGetCap, &cap, kCopier) == Error::None
			&& cap.value == 0, "no PRIME yet");
		cap = {kCapTimestampMonotonic, 0};
		CHECK(HandleIoctl(gpu, kIoctlGetCap, &cap, kCopier) == Error::None
			&& cap.value == 1, "monotonic timestamps");
		cap = {0x1 /* DRM_CAP_DUMB_BUFFER */, 99};
		CHECK(HandleIoctl(gpu, kIoctlGetCap, &cap, kCopier) == Error::Invalid,
			"a display capability on a render node");
	}

	// RM requests in Linux's encoding (BaseDevice.cpp). NVK and NVIDIA's
	// Linux libraries send NV_ESC_RM_CONTROL as _IOWR('F', 0x2a, 32)
	// (nv_escape.h, NVOS54_PARAMETERS is 32 bytes) and the larger ones
	// through NV_ESC_IOCTL_XFER_CMD, _IOWR('F', 211, 16).
	{
		uint32_t command = 0;
		size_t size = 0;
		CHECK(DecodeLinuxRmRequest(0xC020462Au, command, size)
			&& command == 0x2a && size == 32, "RM_CONTROL %u %zu", command, size);
		CHECK(DecodeLinuxRmRequest(LinuxIowr('F', 200 + 11, 16), command, size)
			&& command == 211 && size == 16, "XFER");
		CHECK(DecodeLinuxRmRequest(LinuxIoc(0, 'F', 200, 0), command, size)
			&& command == 200 && size == 0, "_IO('F', CARD_INFO)");
		// Quasar's own encoding, NV_HAIKU_BASE (10000) plus any command
		// below 256, never decodes as Linux's.
		bool collision = false;
		for (uint32_t op = 10000; op < 10000 + 256; op++)
			collision |= DecodeLinuxRmRequest(op, command, size);
		CHECK(!collision, "NV_HAIKU_BASE range");
		// Nor do DRM's requests, nor Haiku's generic ones below 10000.
		CHECK(!DecodeLinuxRmRequest(kIoctlVersion, command, size), "DRM");
		CHECK(!DecodeLinuxRmRequest(LinuxIowr(kDrmType, 0xBF, 8), command,
			size), "syncobj");
		collision = false;
		for (uint32_t op = 0; op < 10000; op++)
			collision |= DecodeLinuxRmRequest(op, command, size);
		CHECK(!collision, "B_DEVICE_OP_CODES range");
	}

	// Others are not handled here; bad buffers fault.
	{
		char data[64] = {};
		CHECK(HandleIoctl(gpu, LinuxIowr(kDrmType, 0x40, 16), data, kCopier)
			== Error::NotHandled, "nvidia-drm's own requests");
		CHECK(HandleIoctl(gpu, LinuxIowr('F', 0x2a, 32), data, kCopier)
			== Error::NotHandled, "an RM request");
		sFailCopies = true;
		CHECK(HandleIoctl(gpu, kIoctlGetCap, data, kCopier) == Error::Fault,
			"fault");
		CHECK(HandleIoctl(gpu, kIoctlVersion, data, kCopier) == Error::Fault,
			"fault");
		sFailCopies = false;
	}

	if (sFailures != 0) {
		fprintf(stderr, "drm-render-node-test: %d of %d checks failed\n",
			sFailures, sChecks);
		return 1;
	}
	printf("drm-render-node-test: %d checks passed\n", sChecks);
	return 0;
}
