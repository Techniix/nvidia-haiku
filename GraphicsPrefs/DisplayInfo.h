#pragma once

/*
 * What the Graphics preferences show about each connected display, from
 * NVKMS (/dev/nvidia_gsp_modeset): the same queries the accelerant makes,
 * read only. The preferences open their own NVKMS device for it and free it
 * again; they never take the display (no ownership, no mode set).
 */

#include <cstdint>
#include <functional>
#include <string>
#include <vector>


struct DisplayInfo {
	std::string name;			// NVKMS's: "DELL U2723QE (DP-1)", MST "(DP-1.1)"
	bool internal = false;		// a laptop's own panel
	int32_t currentBpc = -1;	// bits per colour now; -1: unknown or off
	int32_t maxBpc = -1;		// most the display takes (RGB), -1 unknown
	bool hdr = false;			// the EDID's HDR static metadata block
	enum class Vrr {
		None,
		GSync,
		AdaptiveSync,			// NVIDIA-validated ("defaultlisted")
		AdaptiveSyncOther,		// not validated: used only when allowed
	} vrr = Vrr::None;
	uint32_t widthCm = 0, heightCm = 0;	// from the EDID, 0 if unknown
};


struct DisplaySummary {
	std::vector<DisplayInfo> displays;	// connected displays only
	std::string error;					// why nothing could be read
};


// One NVKMS request: NvKmsApi::Control() on the device, or a test's fake.
using KmsControl = std::function<int(uint32_t cmd, void *params, uint32_t size)>;

// The connected displays of the GPU with RM device instance deviceId.
DisplaySummary QueryDisplays(const KmsControl &control, uint32_t deviceId);

// The same through /dev/nvidia_gsp_modeset.
DisplaySummary QueryDisplays(uint32_t deviceId);

// For the page: "10", "unknown"; and the variable refresh kind.
std::string FormatBpc(int32_t bpc);
const char *FormatVrr(DisplayInfo::Vrr vrr);
