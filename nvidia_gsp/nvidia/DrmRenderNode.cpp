/*
 * The DRM requests Quasar's render node answers itself; see
 * DrmRenderNode.h.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include "DrmRenderNode.h"

#include <stdio.h>
#include <string.h>


namespace drm {


size_t
FormatUnique(const NodeIdentity &identity, char *buffer)
{
	int length = snprintf(buffer, 32, "pci:%04x:%02x:%02x.%d", identity.domain,
		identity.bus, identity.slot, identity.function);
	return length > 0 ? (size_t)length : 0;
}


// Linux's drm_copy_field(): copies what fits, without a NUL, and gives
// back the value's whole length.
static bool
CopyField(uint64_t buffer, uint64_t &bufferLength, const char *value,
	const Copier &copier)
{
	size_t length = strlen(value);
	size_t copy = length < bufferLength ? length : (size_t)bufferLength;
	bufferLength = length;
	if (copy == 0 || buffer == 0)
		return true;
	return copier.to((void *)(uintptr_t)buffer, value, copy);
}


Error
HandleIoctl(const NodeIdentity &identity, uint32_t op, void *data,
	const Copier &copier)
{
	if (op == kIoctlVersion) {
		Version version;
		if (!copier.from(&version, data, sizeof(version)))
			return Error::Fault;
		version.major = 0;
		version.minor = 0;
		version.patchlevel = 0;
		if (!CopyField(version.name, version.nameLength, kDriverName, copier)
			|| !CopyField(version.date, version.dateLength, kDriverDate,
				copier)
			|| !CopyField(version.description, version.descriptionLength,
				kDriverDescription, copier))
			return Error::Fault;
		return copier.to(data, &version, sizeof(version))
			? Error::None : Error::Fault;
	}

	if (op == kIoctlGetUnique) {
		Unique unique;
		if (!copier.from(&unique, data, sizeof(unique)))
			return Error::Fault;
		char text[32];
		size_t length = FormatUnique(identity, text);
		// Linux's drm_getunique(): copied only when it fits, no NUL.
		if (unique.length >= length && unique.unique != 0
			&& !copier.to((void *)(uintptr_t)unique.unique, text, length))
			return Error::Fault;
		unique.length = length;
		return copier.to(data, &unique, sizeof(unique))
			? Error::None : Error::Fault;
	}

	if (op == kIoctlGetCap) {
		GetCap cap;
		if (!copier.from(&cap, data, sizeof(cap)))
			return Error::Fault;
		switch (cap.capability) {
			case kCapTimestampMonotonic:
				cap.value = 1;
				break;
			case kCapPrime:
				// DRM_PRIME_CAP_IMPORT | DRM_PRIME_CAP_EXPORT
				cap.value = identity.prime ? 3 : 0;
				break;
			case kCapSyncobj:
			case kCapSyncobjTimeline:
				cap.value = identity.syncobj ? 1 : 0;
				break;
			default:
				// The display capabilities belong to a primary node.
				return Error::Invalid;
		}
		return copier.to(data, &cap, sizeof(cap)) ? Error::None : Error::Fault;
	}

	return Error::NotHandled;
}


}	// namespace drm
