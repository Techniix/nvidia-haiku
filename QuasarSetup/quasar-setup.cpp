/*
 * quasar-setup: Quasar Setup's command line (docs/QUASAR-SETUP.md, M-36).
 *
 *   quasar-setup detect      the NVIDIA GPUs and whether Quasar supports them
 *   quasar-setup scan [--root <folder>]
 *                            what earlier drivers left, and what Setup does
 *                            with each (nothing is changed)
 *
 * install, verify, repair and remove follow (docs/QUASAR-SETUP.md, "Order of
 * work"). Exit codes, as proposed to Renga in R-27:
 *   0  done (detect: at least one supported GPU)
 *   1  a check or step failed
 *   2  no supported GPU
 *   3  Quasar is not installed
 *   4  refused (by the user or a policy)
 *   64 wrong usage
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <cstdio>
#include <cstring>
#include <string>

#include "GpuDetect.h"
#include "LeftoverScan.h"


enum {
	kExitOk = 0,
	kExitFailed = 1,
	kExitNoSupportedGpu = 2,
	kExitNotInstalled = 3,
	kExitRefused = 4,
	kExitUsage = 64,
};


static std::string
CommandOutput(const char *command)
{
	std::string output;
	FILE *pipe = popen(command, "r");
	if (pipe == nullptr)
		return output;
	char buffer[4096];
	size_t length;
	while ((length = fread(buffer, 1, sizeof(buffer), pipe)) > 0)
		output.append(buffer, length);
	pclose(pipe);
	return output;
}


static int
Detect()
{
	std::string tree = CommandOutput("/bin/listdev -d 2>/dev/null");
	if (tree.empty()) {
		fprintf(stderr, "quasar-setup: listdev printed nothing\n");
		return kExitFailed;
	}
	std::vector<NvidiaGpu> gpus = FindNvidiaGpus(ParseListdevTree(tree));
	if (gpus.empty()) {
		printf("No NVIDIA GPU found.\n");
		return kExitNoSupportedGpu;
	}
	bool anySupported = false;
	for (const NvidiaGpu &gpu : gpus) {
		printf("%s  %s (10de:%04x): %s\n", gpu.pci.Location().c_str(),
			gpu.model.c_str(), gpu.pci.deviceId,
			gpu.supported ? "supported" : "not supported");
		if (!gpu.supported)
			printf("    %s\n", gpu.reason.c_str());
		anySupported |= gpu.supported;
	}
	printf("Supported list: %zu GPUs, NVIDIA open kernel modules %s.\n",
		SupportedGpuCount(), SupportedGpusRelease());
	return anySupported ? kExitOk : kExitNoSupportedGpu;
}


static int
Scan(const char *root)
{
	std::vector<Leftover> found = ScanForLeftovers(root);
	if (found.empty()) {
		printf("Nothing found: no earlier driver, no Quasar.\n");
		return kExitNotInstalled;
	}
	bool installed = false;
	for (const Leftover &l : found) {
		printf("%-22s %s\n    %s; %s\n", LeftoverKindName(l.kind),
			l.path.c_str(), l.detail.c_str(), LeftoverActionName(l.action));
		installed |= l.kind == LeftoverKind::InstalledQuasar;
	}
	return installed ? kExitOk : kExitNotInstalled;
}


static void
Usage(FILE *to)
{
	fprintf(to,
		"Quasar Setup, for Quasar, graphics driver for NVIDIA GPUs.\n"
		"\n"
		"usage: quasar-setup detect\n"
		"       quasar-setup scan [--root <folder>]\n"
		"\n"
		"  detect   list the NVIDIA GPUs and whether Quasar supports them\n"
		"  scan     list what earlier drivers left and what Setup would do\n"
		"           with each; changes nothing (exit 3: Quasar not installed)\n"
		"\n"
		"Exit codes: 0 done, 1 failed, 2 no supported GPU, 3 Quasar not\n"
		"installed, 4 refused, 64 wrong usage.\n"
		"\n"
		"NVIDIA and GeForce are trademarks of NVIDIA Corporation. Quasar is\n"
		"an independent project, not affiliated with or endorsed by NVIDIA.\n");
}


int
main(int argc, char **argv)
{
	if (argc == 2 && strcmp(argv[1], "detect") == 0)
		return Detect();
	if (argc >= 2 && strcmp(argv[1], "scan") == 0) {
		if (argc == 2)
			return Scan("/");
		if (argc == 4 && strcmp(argv[2], "--root") == 0)
			return Scan(argv[3]);
	}
	if (argc == 2 && (strcmp(argv[1], "--help") == 0
			|| strcmp(argv[1], "-h") == 0)) {
		Usage(stdout);
		return kExitOk;
	}
	Usage(stderr);
	return kExitUsage;
}
