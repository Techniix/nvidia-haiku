#pragma once

#include "nv-include.h"

/* True when a message of this NV_DBG_* level should reach the syslog. */
bool nv_haiku_should_log(NvU32 level);

/* True when the "verbose" driver setting is on: the driver's own progress
 * messages are printed too. */
bool nv_haiku_verbose();

/* The driver's own progress messages: printed only with "verbose", so a
 * normal boot and normal use leave nothing in the syslog but errors and
 * what the driver found (devices, firmware). */
#define NV_HAIKU_TRACE(...) \
	do { \
		if (nv_haiku_verbose()) \
			dprintf("nvidia_gsp: " __VA_ARGS__); \
	} while (0)

/* Read only the "verbose" switch, for the messages before RM reads its
 * registry (module and driver start-up). */
void nv_haiku_load_verbose();

/* Read the nvidia_gsp driver settings file (see os-haiku-misc.cpp). */
void nv_haiku_load_settings();
