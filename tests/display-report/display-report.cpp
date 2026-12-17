/*
 * Read-only report of the connected displays, for the hardware run
 * (renga-test.sh): what the Graphics preferences' Displays page shows,
 * from the same code (GraphicsPrefs/DisplayInfo.cpp). It opens its own
 * NVKMS device and frees it; it never takes the display or sets a mode.
 *
 *   display-report [device id]     (default 0, the first GPU)
 *
 * Exit: 0 at least one display is connected, 1 NVKMS could not be read,
 * 3 no display is connected.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <cstdio>
#include <cstdlib>

#include "DisplayInfo.h"


int
main(int argc, char **argv)
{
	uint32_t deviceId = argc > 1 ? (uint32_t)strtoul(argv[1], nullptr, 0) : 0;
	DisplaySummary summary = QueryDisplays(deviceId);
	if (!summary.error.empty()) {
		printf("display-report: %s\n", summary.error.c_str());
		return 1;
	}
	printf("%zu connected display(s) on device %u\n", summary.displays.size(),
		deviceId);
	for (const DisplayInfo &d : summary.displays) {
		printf("\n%s\n", d.name.empty() ? "(no name)" : d.name.c_str());
		if (d.internal)
			printf("  built-in panel\n");
		if (d.widthCm != 0 && d.heightCm != 0)
			printf("  size:            %u x %u cm\n", d.widthCm, d.heightCm);
		printf("  bits per colour: now %s, at most %s\n",
			d.currentBpc > 0 ? FormatBpc(d.currentBpc).c_str() : "off",
			FormatBpc(d.maxBpc).c_str());
		printf("  HDR:             %s\n", d.hdr ? "supported" : "not supported");
		printf("  variable refresh: %s\n", FormatVrr(d.vrr));
	}
	return summary.displays.empty() ? 3 : 0;
}
