#pragma once

/*
 * The DRM requests Quasar's render node answers itself (GPU item step 2,
 * docs/RENGA-REQUESTS.md "render nodes"): DRM_IOCTL_VERSION,
 * DRM_IOCTL_GET_UNIQUE and DRM_IOCTL_GET_CAP, with Linux's numbers and
 * LP64 layouts and nvidia-drm's answers, so Linux programs under Renguin
 * and libdrm find the node as on Linux. The syncobj requests go to Renga's
 * module (NvHaikuRenderNodeHandle); anything else answers ENOTTY.
 *
 * Plain C++ with the copies passed in: the kernel copies with user_memcpy
 * or memcpy (Renguin calls from the kernel), the host test with memcpy.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <stddef.h>
#include <stdint.h>


namespace drm {

// Linux's _IOC encoding (include/uapi/asm-generic/ioctl.h).
constexpr uint32_t
LinuxIoc(uint32_t dir, uint32_t type, uint32_t nr, uint32_t size)
{
	return (dir << 30) | (size << 16) | (type << 8) | nr;
}
constexpr uint32_t kIocRead = 2;
constexpr uint32_t kIocWrite = 1;
constexpr uint32_t
LinuxIowr(uint32_t type, uint32_t nr, uint32_t size)
{
	return LinuxIoc(kIocRead | kIocWrite, type, nr, size);
}
constexpr uint32_t IocType(uint32_t op) { return (op >> 8) & 0xff; }
constexpr uint32_t IocNr(uint32_t op) { return op & 0xff; }
constexpr uint32_t IocSize(uint32_t op) { return (op >> 16) & 0x3fff; }

constexpr uint32_t kDrmType = 'd';

// RM's requests on nvidiactl and nvidia<N> as Linux user space sends them:
// _IOWR('F', NV_ESC_*, size) (nv-ioctl-numbers.h). Linux's nvidia_ioctl()
// takes the command from the number and the length from the size bits.
// Quasar's own encoding, NV_HAIKU_BASE (10000) plus a command below 256,
// has 0x27 or 0x28 in the type byte, so the two cannot be mistaken.
constexpr uint32_t kNvRmType = 'F';

constexpr bool
DecodeLinuxRmRequest(uint32_t op, uint32_t &command, size_t &length)
{
	if (IocType(op) != kNvRmType)
		return false;
	command = IocNr(op);
	length = IocSize(op);
	return true;
}

// <drm/drm.h>, LP64.
struct Version {
	int32_t		major;
	int32_t		minor;
	int32_t		patchlevel;
	uint64_t	nameLength;
	uint64_t	name;		// char *
	uint64_t	dateLength;
	uint64_t	date;
	uint64_t	descriptionLength;
	uint64_t	description;
};
static_assert(sizeof(Version) == 64, "struct drm_version is 64 bytes on LP64");

struct Unique {
	uint64_t	length;
	uint64_t	unique;		// char *
};
static_assert(sizeof(Unique) == 16, "struct drm_unique");

struct GetCap {
	uint64_t	capability;
	uint64_t	value;
};
static_assert(sizeof(GetCap) == 16, "struct drm_get_cap");

constexpr uint32_t kIoctlVersion = LinuxIowr(kDrmType, 0x00, sizeof(Version));
constexpr uint32_t kIoctlGetUnique = LinuxIowr(kDrmType, 0x01, sizeof(Unique));
constexpr uint32_t kIoctlGetCap = LinuxIowr(kDrmType, 0x0c, sizeof(GetCap));

// Capabilities (<drm/drm.h>).
constexpr uint64_t kCapPrime = 0x5;
constexpr uint64_t kCapTimestampMonotonic = 0x6;
constexpr uint64_t kCapSyncobj = 0x13;
constexpr uint64_t kCapSyncobjTimeline = 0x14;

// Linux's errno values the answers use, given back as positive numbers;
// the kernel glue turns them into Haiku's.
enum class Error {
	None,
	Fault,			// EFAULT: a buffer could not be copied
	Invalid,		// EINVAL: an unknown capability
	NotHandled,		// not one of the requests above
};


struct NodeIdentity {
	uint16_t	domain;
	uint8_t		bus;
	uint8_t		slot;
	uint8_t		function;
	bool		syncobj;	// Renga's syncobj module answers for the node
	bool		prime;		// PRIME import and export work
};


// Copies to and from the caller; false when the address is bad.
struct Copier {
	bool (*from)(void *to, const void *from, size_t length);
	bool (*to)(void *to, const void *from, size_t length);
};


// "pci:0000:01:00.0", as nvidia-drm's nv_drm_pci_set_busid() writes it.
// \a buffer holds at least 32 bytes; returns the length.
size_t FormatUnique(const NodeIdentity &identity, char *buffer);

// Answers \a op when it is one of the requests above. \a data is the
// caller's buffer (user or kernel address).
Error HandleIoctl(const NodeIdentity &identity, uint32_t op, void *data,
	const Copier &copier);

constexpr const char *kDriverName = "nvidia-drm";
constexpr const char *kDriverDate = "20160202";
constexpr const char *kDriverDescription = "NVIDIA DRM driver";

}	// namespace drm
