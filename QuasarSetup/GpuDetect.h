#pragma once

/*
 * Quasar Setup, step a (docs/QUASAR-SETUP.md): which NVIDIA GPUs the machine
 * has, and whether Quasar supports each.
 *
 * The PCI devices come from "listdev -d", the device manager's tree, as
 * Renga's Welcome reads listdev: each node's attributes, among them
 * pci/domain, pci/bus, pci/device, pci/function, device/vendor, device/id
 * and device/type (the PCI base class; 3 is a display controller). The
 * supported list is generated from NVIDIA's README of the open kernel
 * modules (tools/gen-supported-gpus.py) and matched by device ID; it names
 * the model.
 *
 * Plain C++, no Haiku calls, so it is host-tested (tests/quasar-setup).
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <cstdint>
#include <string>
#include <vector>


struct SupportedGpuEntry {
	uint16_t	device;
	uint16_t	subsystemVendor;	// 0: any
	uint16_t	subsystemDevice;
	const char	*name;
};


struct PciDevice {
	uint16_t	domain = 0;
	uint8_t		bus = 0;
	uint8_t		device = 0;
	uint8_t		function = 0;
	uint16_t	vendorId = 0;
	uint16_t	deviceId = 0;
	uint16_t	baseClass = 0;
	uint16_t	subClass = 0;

	// "0000:01:00.0", as Linux and RM print PCI locations.
	std::string Location() const;
};


struct NvidiaGpu {
	PciDevice	pci;
	bool		supported = false;
	std::string	model;		// from the supported list, or "NVIDIA GPU <id>"
	std::string	reason;		// why not, when not supported
};


static const uint16_t kNvidiaVendorId = 0x10de;
static const uint16_t kDisplayControllerClass = 3;


// Every PCI device in "listdev -d" output.
std::vector<PciDevice> ParseListdevTree(const std::string &text);

// The NVIDIA display controllers among them, each with its support.
std::vector<NvidiaGpu> FindNvidiaGpus(const std::vector<PciDevice> &devices);

// A PCI location as Devices and drivers or a user gives it ("0000:01:00.0",
// "01:00.0", upper or lower case) in Location()'s form; empty when it is
// not one.
std::string NormalizePciLocation(const std::string &location);

// The entry for a device ID, or nullptr. When several rows have the ID
// (different subsystem IDs), the one without subsystem IDs, else the first.
const SupportedGpuEntry *FindSupportedGpu(uint16_t deviceId);

// The driver release the list is for ("570.133.07"), and its length.
const char *SupportedGpusRelease();
size_t SupportedGpuCount();
