/*
 * Quasar Setup: GPU detection; see GpuDetect.h.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include "GpuDetect.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

#include "SupportedGpusData.h"	// generated: kSupportedGpus, kSupportedGpusRelease


std::string
PciDevice::Location() const
{
	char text[32];
	snprintf(text, sizeof(text), "%04x:%02x:%02x.%x", domain, bus, device,
		function);
	return text;
}


std::string
NormalizePciLocation(const std::string &location)
{
	unsigned domain = 0, bus, device, function;
	char end;
	const char *text = location.c_str();
	if (sscanf(text, "%x:%x:%x.%x%c", &domain, &bus, &device, &function, &end)
			!= 4) {
		domain = 0;
		if (sscanf(text, "%x:%x.%x%c", &bus, &device, &function, &end) != 3)
			return "";
	}
	// Plain hex digits only (sscanf also takes signs, spaces and "0x").
	for (char c : location) {
		if (!isxdigit((unsigned char)c) && c != ':' && c != '.')
			return "";
	}
	if (domain > 0xffff || bus > 0xff || device > 0x1f || function > 7)
		return "";
	PciDevice pci;
	pci.domain = domain;
	pci.bus = bus;
	pci.device = device;
	pci.function = function;
	return pci.Location();
}


// A listdev -d attribute line: "<indent>"<name>" : <type> : <value> ...".
// For integers the value is decimal, followed by its hex in parentheses.
static bool
ParseAttribute(const std::string &line, std::string &name, long &number)
{
	size_t open = line.find('"');
	if (open == std::string::npos)
		return false;
	size_t close = line.find('"', open + 1);
	if (close == std::string::npos)
		return false;
	name = line.substr(open + 1, close - open - 1);
	size_t typeColon = line.find(" : ", close);
	if (typeColon == std::string::npos)
		return false;
	size_t valueColon = line.find(" : ", typeColon + 3);
	if (valueColon == std::string::npos)
		return false;
	std::string type = line.substr(typeColon + 3, valueColon - typeColon - 3);
	if (type.compare(0, 4, "uint") != 0 && type.compare(0, 3, "int") != 0)
		return false;	// strings and the rest: not needed here
	const char *value = line.c_str() + valueColon + 3;
	char *end;
	number = strtol(value, &end, 10);
	return end != value;
}


std::vector<PciDevice>
ParseListdevTree(const std::string &text)
{
	std::vector<PciDevice> devices;
	std::istringstream in(text);
	std::string line;

	// A node starts at a "(<depth>)" line; its attributes follow.
	bool isPci = false;
	bool haveId = false;
	PciDevice current;
	auto finish = [&]() {
		if (isPci && haveId)
			devices.push_back(current);
		isPci = false;
		haveId = false;
		current = PciDevice();
	};

	while (std::getline(in, line)) {
		size_t first = line.find_first_not_of(" \t");
		if (first == std::string::npos)
			continue;
		if (line[first] == '(') {
			finish();
			continue;
		}
		std::string name;
		long number;
		if (!ParseAttribute(line, name, number))
			continue;
		if (name == "pci/domain") {
			isPci = true;
			current.domain = (uint16_t)number;
		} else if (name == "pci/bus")
			current.bus = (uint8_t)number;
		else if (name == "pci/device")
			current.device = (uint8_t)number;
		else if (name == "pci/function")
			current.function = (uint8_t)number;
		else if (name == "device/vendor")
			current.vendorId = (uint16_t)number;
		else if (name == "device/id") {
			current.deviceId = (uint16_t)number;
			haveId = true;
		} else if (name == "device/type")
			current.baseClass = (uint16_t)number;
		else if (name == "device/subtype")
			current.subClass = (uint16_t)number;
	}
	finish();
	return devices;
}


const SupportedGpuEntry *
FindSupportedGpu(uint16_t deviceId)
{
	const SupportedGpuEntry *first = nullptr;
	for (const SupportedGpuEntry &entry : kSupportedGpus) {
		if (entry.device != deviceId)
			continue;
		if (entry.subsystemVendor == 0 && entry.subsystemDevice == 0)
			return &entry;
		if (first == nullptr)
			first = &entry;
	}
	return first;
}


std::vector<NvidiaGpu>
FindNvidiaGpus(const std::vector<PciDevice> &devices)
{
	std::vector<NvidiaGpu> gpus;
	for (const PciDevice &pci : devices) {
		if (pci.vendorId != kNvidiaVendorId
				|| pci.baseClass != kDisplayControllerClass)
			continue;
		NvidiaGpu gpu;
		gpu.pci = pci;
		const SupportedGpuEntry *entry = FindSupportedGpu(pci.deviceId);
		if (entry != nullptr) {
			gpu.supported = true;
			gpu.model = entry->name;
		} else {
			char text[320];
			snprintf(text, sizeof(text), "NVIDIA GPU %04X", pci.deviceId);
			gpu.model = text;
			snprintf(text, sizeof(text), "device ID %04X is not in the list "
				"of GPUs that NVIDIA's open kernel modules %s support (they "
				"need a Turing GPU, GeForce GTX 16 or RTX 20 series, or newer)",
				pci.deviceId, kSupportedGpusRelease);
			gpu.reason = text;
		}
		gpus.push_back(gpu);
	}
	return gpus;
}


const char *
SupportedGpusRelease()
{
	return kSupportedGpusRelease;
}


size_t
SupportedGpuCount()
{
	return sizeof(kSupportedGpus) / sizeof(kSupportedGpus[0]);
}
