/*
 * drm-node-probe: asks a render node the DRM requests Quasar's answers
 * itself (VERSION, GET_UNIQUE, GET_CAP), the way libdrm asks them, and
 * checks the answers against nvidia-drm's. For the RTX 5070 run
 * (docs/HANDOVER-LOCAL.md); QEMU has no NVIDIA GPU, so no node there.
 *
 *   drm-node-probe [/dev/dri/renderD128]
 *
 * Exit 0 when every check passes, 1 when one fails, 2 when the node
 * cannot be opened.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <string>

#include "DrmRenderNode.h"


static int sFailures = 0;

static void
Report(bool ok, const char *what, const std::string &detail)
{
	printf("%s %s: %s\n", ok ? "PASS" : "FAIL", what, detail.c_str());
	if (!ok)
		sFailures++;
}


static int
Request(int fd, uint32_t op, void *data, size_t size)
{
	return ioctl(fd, op, data, size);
}


int
main(int argc, char **argv)
{
	using namespace drm;
	const char *path = argc > 1 ? argv[1] : "/dev/dri/renderD128";

	int fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		fprintf(stderr, "drm-node-probe: cannot open %s: %s\n", path,
			strerror(errno));
		return 2;
	}

	// libdrm's drmGetVersion(): lengths first, then the strings.
	{
		Version version = {};
		int result = Request(fd, kIoctlVersion, &version, sizeof(version));
		Report(result == 0 && version.nameLength == strlen(kDriverName),
			"VERSION lengths", "name length "
				+ std::to_string(version.nameLength) + ", result "
				+ std::to_string(result));
		char name[64] = {}, date[64] = {}, description[64] = {};
		version.nameLength = sizeof(name) - 1;
		version.name = (uint64_t)(uintptr_t)name;
		version.dateLength = sizeof(date) - 1;
		version.date = (uint64_t)(uintptr_t)date;
		version.descriptionLength = sizeof(description) - 1;
		version.description = (uint64_t)(uintptr_t)description;
		result = Request(fd, kIoctlVersion, &version, sizeof(version));
		Report(result == 0 && strcmp(name, kDriverName) == 0
				&& strcmp(date, kDriverDate) == 0
				&& strcmp(description, kDriverDescription) == 0,
			"VERSION", std::string(name) + " " + date + " \"" + description
				+ "\" " + std::to_string(version.major) + "."
				+ std::to_string(version.minor) + "."
				+ std::to_string(version.patchlevel));
	}

	// Renguin's read_drm_nodes(): a 63-byte buffer, 16 characters back.
	{
		char unique[64] = {};
		Unique request = {sizeof(unique) - 1, (uint64_t)(uintptr_t)unique};
		int result = Request(fd, kIoctlGetUnique, &request, sizeof(request));
		bool form = request.length == 16 && strncmp(unique, "pci:0000:", 9) == 0
			&& unique[11] == ':' && unique[14] == '.';
		Report(result == 0 && form, "GET_UNIQUE", std::string(unique)
			+ ", length " + std::to_string(request.length));
	}

	// GET_CAP: sync objects with Renga's module, no PRIME yet.
	struct {
		uint64_t cap;
		const char *name;
	} caps[] = {
		{kCapSyncobj, "SYNCOBJ"},
		{kCapSyncobjTimeline, "SYNCOBJ_TIMELINE"},
		{kCapTimestampMonotonic, "TIMESTAMP_MONOTONIC"},
		{kCapPrime, "PRIME"},
	};
	for (const auto &cap : caps) {
		GetCap request = {cap.cap, 0xdead};
		int result = Request(fd, kIoctlGetCap, &request, sizeof(request));
		bool expected = cap.cap == kCapPrime ? request.value == 0
			: request.value == 1;
		Report(result == 0 && expected, (std::string("GET_CAP ") + cap.name)
				.c_str(),
			std::to_string(request.value));
	}

	// A sync object, created and destroyed through Renga's module
	// (DRM_IOCTL_SYNCOBJ_CREATE and _DESTROY).
	{
		struct { uint32_t handle; uint32_t flags; } create = {0, 0};
		int result = Request(fd, LinuxIowr(kDrmType, 0xBF, sizeof(create)),
			&create, sizeof(create));
		Report(result == 0 && create.handle != 0, "SYNCOBJ_CREATE",
			"handle " + std::to_string(create.handle));
		if (result == 0) {
			struct { uint32_t handle; uint32_t pad; } destroy
				= {create.handle, 0};
			result = Request(fd, LinuxIowr(kDrmType, 0xC0, sizeof(destroy)),
				&destroy, sizeof(destroy));
			Report(result == 0, "SYNCOBJ_DESTROY", std::to_string(result));
		}
	}

	// nvidia-drm's own requests are not answered yet.
	{
		char data[16] = {};
		int result = Request(fd, LinuxIowr(kDrmType, 0x40, sizeof(data)), data,
			sizeof(data));
		Report(result != 0 && errno == ENOTTY, "nvidia-drm request",
			"ENOTTY expected, got " + std::string(strerror(errno)));
	}

	close(fd);
	printf("drm-node-probe: %s\n", sFailures == 0 ? "all checks passed"
		: (std::to_string(sFailures) + " failed").c_str());
	return sFailures == 0 ? 0 : 1;
}
