// Host test of DecodePcieLink() (GraphicsPrefs/PcieLink.h): RM's link
// capability and control/status values, built from the header's field
// definitions, decoded into generation and lanes.

#include "PcieLink.h"

#include <cstdio>
#include <cstdlib>

static int sChecks;
#define CHECK(x) do { sChecks++; if (!(x)) { \
	fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #x); \
	exit(1); } } while (0)


static uint32_t
Caps(uint32_t speed, uint32_t width)
{
	return DRF_NUM(2080_CTRL_BUS_INFO, _PCIE_LINK_CAP, _MAX_SPEED, speed)
		| DRF_NUM(2080_CTRL_BUS_INFO, _PCIE_LINK_CAP, _MAX_WIDTH, width);
}


static uint32_t
Status(uint32_t speed, uint32_t width)
{
	return DRF_NUM(2080_CTRL_BUS_INFO, _PCIE_LINK_CTRL_STATUS, _LINK_SPEED,
			speed)
		| DRF_NUM(2080_CTRL_BUS_INFO, _PCIE_LINK_CTRL_STATUS, _LINK_WIDTH,
			width);
}


int
main()
{
	// An RTX 5070 in a PCIe 5 x16 slot, idle: the link at 2.5 GT/s.
	PcieLink link = DecodePcieLink(
		Caps(NV2080_CTRL_BUS_INFO_PCIE_LINK_CAP_MAX_SPEED_32000MBPS, 16),
		Caps(NV2080_CTRL_BUS_INFO_PCIE_LINK_CAP_MAX_SPEED_32000MBPS, 16),
		Status(NV2080_CTRL_BUS_INFO_PCIE_LINK_CTRL_STATUS_LINK_SPEED_2500MBPS,
			NV2080_CTRL_BUS_INFO_PCIE_LINK_CTRL_STATUS_LINK_WIDTH_X16));
	CHECK(link.generation == 1);
	CHECK(link.width == 16);
	CHECK(link.maxGeneration == 5);
	CHECK(link.maxWidth == 16);

	// The same card in a PCIe 4 board's x4 slot, busy.
	link = DecodePcieLink(
		Caps(NV2080_CTRL_BUS_INFO_PCIE_LINK_CAP_MAX_SPEED_32000MBPS, 16),
		Caps(NV2080_CTRL_BUS_INFO_PCIE_LINK_CAP_MAX_SPEED_16000MBPS, 4),
		Status(NV2080_CTRL_BUS_INFO_PCIE_LINK_CTRL_STATUS_LINK_SPEED_16000MBPS,
			NV2080_CTRL_BUS_INFO_PCIE_LINK_CTRL_STATUS_LINK_WIDTH_X4));
	CHECK(link.generation == 4);
	CHECK(link.width == 4);
	CHECK(link.maxGeneration == 4);
	CHECK(link.maxWidth == 4);

	// RM could not read the port above: the GPU's own capability.
	link = DecodePcieLink(
		Caps(NV2080_CTRL_BUS_INFO_PCIE_LINK_CAP_MAX_SPEED_32000MBPS, 16), 0,
		Status(NV2080_CTRL_BUS_INFO_PCIE_LINK_CTRL_STATUS_LINK_SPEED_32000MBPS,
			NV2080_CTRL_BUS_INFO_PCIE_LINK_CTRL_STATUS_LINK_WIDTH_X16));
	CHECK(link.generation == 5);
	CHECK(link.maxGeneration == 5);
	CHECK(link.maxWidth == 16);

	// Not PCI Express, or nothing answered: all unknown.
	link = DecodePcieLink(0, 0, 0);
	CHECK(link.generation == -1);
	CHECK(link.width == -1);
	CHECK(link.maxGeneration == -1);
	CHECK(link.maxWidth == -1);

	// The fields do not leak into each other: a full-width value.
	link = DecodePcieLink(Caps(0xf, 0x3f), 0, Status(0xf, 0x3f));
	CHECK(link.generation == 15 && link.width == 63);
	CHECK(link.maxGeneration == 15 && link.maxWidth == 63);

	printf("pcie-link-test: %d checks passed\n", sChecks);
	return 0;
}
