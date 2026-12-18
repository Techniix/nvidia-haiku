#pragma once

/*
 * The GPU's PCI Express link, from RM's bus information
 * (NV2080_CTRL_CMD_BUS_GET_INFO_V2): the link as it runs now (the GPU's
 * link control/status value) and the best it can run, the lower of what
 * the GPU and the port above it can do (the two link capability values;
 * the port's is 0 when RM cannot read it).
 *
 * The generation is the speed code: 1 is 2.5 GT/s (PCIe 1), 2 is 5 GT/s,
 * 3 is 8 GT/s, 4 is 16 GT/s, 5 is 32 GT/s (PCIe 5), 6 is 64 GT/s. GPUs
 * lower the speed when idle, so "now" below "at most" is normal then; a
 * width below the maximum usually means a narrower slot.
 */

#include <algorithm>
#include <cstdint>

#include "nvmisc.h"
#include "ctrl/ctrl2080/ctrl2080bus.h"


struct PcieLink {
	int32_t generation = -1;		// now; -1 if unknown
	int32_t width = -1;				// lanes now; -1 if unknown
	int32_t maxGeneration = -1;		// at most; -1 if unknown
	int32_t maxWidth = -1;			// lanes at most; -1 if unknown
};


static inline int32_t
PcieKnown(uint32_t value)
{
	return value != 0 ? (int32_t)value : -1;
}


// The lower of two capabilities, either of which may be unknown (-1).
static inline int32_t
PcieLower(int32_t a, int32_t b)
{
	if (a < 0)
		return b;
	if (b < 0)
		return a;
	return std::min(a, b);
}


static inline PcieLink
DecodePcieLink(uint32_t gpuCaps, uint32_t rootCaps, uint32_t gpuStatus)
{
	PcieLink link;
	link.generation = PcieKnown(DRF_VAL(2080_CTRL_BUS_INFO,
		_PCIE_LINK_CTRL_STATUS, _LINK_SPEED, gpuStatus));
	link.width = PcieKnown(DRF_VAL(2080_CTRL_BUS_INFO,
		_PCIE_LINK_CTRL_STATUS, _LINK_WIDTH, gpuStatus));
	link.maxGeneration = PcieLower(
		PcieKnown(DRF_VAL(2080_CTRL_BUS_INFO, _PCIE_LINK_CAP, _MAX_SPEED,
			gpuCaps)),
		PcieKnown(DRF_VAL(2080_CTRL_BUS_INFO, _PCIE_LINK_CAP, _MAX_SPEED,
			rootCaps)));
	link.maxWidth = PcieLower(
		PcieKnown(DRF_VAL(2080_CTRL_BUS_INFO, _PCIE_LINK_CAP, _MAX_WIDTH,
			gpuCaps)),
		PcieKnown(DRF_VAL(2080_CTRL_BUS_INFO, _PCIE_LINK_CAP, _MAX_WIDTH,
			rootCaps)));
	return link;
}
