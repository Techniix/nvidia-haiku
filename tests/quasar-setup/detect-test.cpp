/*
 * Host test of Quasar Setup's GPU detection (QuasarSetup/GpuDetect.cpp):
 * "listdev -d" output from the build VM (listdev-qemu.txt, no NVIDIA GPU),
 * then the same with NVIDIA nodes added in listdev's format.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include "GpuDetect.h"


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


// A PCI node as listdev -d prints it, at depth 3.
static std::string
Node(int bus, int device, int function, int vendor, int id, int type,
	int subtype)
{
	char text[1024];
	snprintf(text, sizeof(text),
		"         (3)\n"
		"         \"device/bus\" : string : \"pci\"\n"
		"         \"pci/domain\" : uint8 : 0 (0)\n"
		"         \"pci/bus\" : uint8 : %d (0x%x)\n"
		"         \"pci/device\" : uint8 : %d (0x%x)\n"
		"         \"pci/function\" : uint8 : %d (0x%x)\n"
		"         \"device/vendor\" : uint16 : %d (0x%x)\n"
		"         \"device/id\" : uint16 : %d (0x%x)\n"
		"         \"device/type\" : uint16 : %d (0x%x)\n"
		"         \"device/subtype\" : uint16 : %d (0x%x)\n"
		"         \"device/interface\" : uint16 : 0 (0)\n"
		"         \"device/flags\" : uint32 : 1 (0x1)\n"
		"         \"device/driver\" : string : \"bus_managers/pci/driver_v1\"\n",
		bus, bus, device, device, function, function, vendor, vendor, id, id,
		type, type, subtype, subtype);
	return text;
}


int
main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: detect-test <listdev-qemu.txt>\n");
		return 2;
	}
	std::ifstream file(argv[1]);
	std::stringstream buffer;
	buffer << file.rdbuf();
	const std::string qemu = buffer.str();
	CHECK(!qemu.empty(), "no fixture");

	// The supported list.
	CHECK(strcmp(SupportedGpusRelease(), "570.133.07") == 0, "release %s",
		SupportedGpusRelease());
	CHECK(SupportedGpuCount() == 771, "%zu rows (the README has 771)",
		SupportedGpuCount());
	const SupportedGpuEntry *e = FindSupportedGpu(0x2f04);
	CHECK(e != nullptr && strcmp(e->name, "NVIDIA GeForce RTX 5070") == 0,
		"2F04: %s", e ? e->name : "(none)");
	// Listed only with subsystem IDs: still supported, named.
	e = FindSupportedGpu(0x1e30);
	CHECK(e != nullptr && strstr(e->name, "Quadro RTX") != nullptr, "1E30: %s",
		e ? e->name : "(none)");
	CHECK(FindSupportedGpu(0x1b80) == nullptr, "GTX 1080 (Pascal) listed");

	// The VM: PCI devices, a display controller that is not NVIDIA's.
	std::vector<PciDevice> devices = ParseListdevTree(qemu);
	CHECK(devices.size() >= 8, "%zu PCI devices in the VM", devices.size());
	bool vga = false;
	for (const PciDevice &d : devices) {
		if (d.vendorId == 0x1234 && d.deviceId == 0x1111) {
			vga = true;
			CHECK(d.baseClass == 3 && d.Location() == "0000:00:02.0",
				"QEMU VGA: class %u at %s", d.baseClass, d.Location().c_str());
		}
	}
	CHECK(vga, "QEMU's VGA controller (1234:1111) not found");
	CHECK(FindNvidiaGpus(devices).empty(), "an NVIDIA GPU in the VM");

	// Add an RTX 5070 with its HDMI/DP audio function, and a GTX 1080.
	std::string text = qemu
		+ Node(1, 0, 0, 0x10de, 0x2f04, 3, 0)
		+ Node(1, 0, 1, 0x10de, 0x22e8, 4, 3)
		+ Node(2, 0, 0, 0x10de, 0x1b80, 3, 0);
	std::vector<NvidiaGpu> gpus = FindNvidiaGpus(ParseListdevTree(text));
	CHECK(gpus.size() == 2, "%zu NVIDIA GPUs (want 2: the audio function "
		"is not one)", gpus.size());
	if (gpus.size() == 2) {
		CHECK(gpus[0].supported && gpus[0].model == "NVIDIA GeForce RTX 5070"
			&& gpus[0].pci.Location() == "0000:01:00.0" && gpus[0].reason.empty(),
			"RTX 5070: %d %s at %s", gpus[0].supported, gpus[0].model.c_str(),
			gpus[0].pci.Location().c_str());
		CHECK(!gpus[1].supported && gpus[1].model == "NVIDIA GPU 1B80"
			&& gpus[1].reason.find("Turing") != std::string::npos
			&& gpus[1].reason.find("570.133.07") != std::string::npos
			&& gpus[1].reason.size() > 10
			&& gpus[1].reason.compare(gpus[1].reason.size() - 10, 10, " or newer)") == 0,
			"GTX 1080: %d %s (%s)", gpus[1].supported, gpus[1].model.c_str(),
			gpus[1].reason.c_str());
	}

	// Truncated or odd input: no crash, nothing invented.
	CHECK(ParseListdevTree("").empty(), "devices from nothing");
	CHECK(ParseListdevTree("(3)\n\"pci/domain\" : uint8 : 0 (0)\n").empty(),
		"a device without an ID");
	CHECK(ParseListdevTree("\"pci/domain\" : uint8 : \n\"device/id\"").empty(),
		"a malformed line");

	// Locations for "Quasar Setup --device" (R-27).
	CHECK(NormalizePciLocation("0000:01:00.0") == "0000:01:00.0", "full");
	CHECK(NormalizePciLocation("01:00.0") == "0000:01:00.0", "no domain");
	CHECK(NormalizePciLocation("0000:2B:1F.7") == "0000:2b:1f.7", "case");
	CHECK(NormalizePciLocation("1:0.0") == "0000:01:00.0", "short");
	CHECK(NormalizePciLocation("").empty()
		&& NormalizePciLocation("01:00").empty()
		&& NormalizePciLocation("01:20.0").empty()
		&& NormalizePciLocation("01:00.8").empty()
		&& NormalizePciLocation("01:00.0x").empty()
		&& NormalizePciLocation(" 01:00.0").empty()
		&& NormalizePciLocation("0x1:00.0").empty()
		&& NormalizePciLocation("1:100:00.0").empty(), "malformed");

	if (sFailures != 0) {
		fprintf(stderr, "detect-test: %d of %d checks failed\n", sFailures,
			sChecks);
		return 1;
	}
	printf("detect-test: %d checks passed\n", sChecks);
	return 0;
}
