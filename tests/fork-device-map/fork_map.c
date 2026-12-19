/*
 * quasar_fork_map: a test driver for tests/fork-device-map (Renga, build
 * VM only; never packaged). It owns one page of physical memory and maps
 * it into the calling program the way nvidia_gsp maps GPU memory
 * (vm_map_physical_memory(), a device cache), with or without
 * B_SHARED_AREA, and reads the page back from the kernel side. That tells
 * whether a program's write after fork() reached the physical page, as a
 * write to GPU memory must reach the GPU.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <Drivers.h>
#include <KernelExport.h>
#include <OS.h>
#include <string.h>

/* From Renga's private kernel headers (C linkage there; the headers
 * themselves need C++). */
area_id vm_map_physical_memory(team_id team, const char *name, void **address,
	uint32 addressSpec, addr_t size, uint32 protection,
	phys_addr_t physicalAddress, bool alreadyWired);
team_id team_get_current_team_id(void);
#include <vm_defs.h>	/* B_SHARED_AREA */

#include "fork_map.h"

int32 api_version = B_CUR_DRIVER_API_VERSION;

static const char *sDevices[] = { FORK_MAP_DEVICE + 5, NULL };	/* misc/... */
static area_id sArea = -1;
static volatile uint32 *sPage;
static phys_addr_t sPhysical;


status_t
init_hardware(void)
{
	return B_OK;
}


status_t
init_driver(void)
{
	sArea = create_area("quasar fork_map page", (void **)&sPage, B_ANY_KERNEL_ADDRESS,
		B_PAGE_SIZE, B_CONTIGUOUS, B_KERNEL_READ_AREA | B_KERNEL_WRITE_AREA);
	if (sArea < B_OK)
		return sArea;
	physical_entry entry;
	status_t status = get_memory_map((void *)sPage, B_PAGE_SIZE, &entry, 1);
	if (status != B_OK) {
		delete_area(sArea);
		return status;
	}
	sPhysical = entry.address;
	memset((void *)sPage, 0, B_PAGE_SIZE);
	return B_OK;
}


void
uninit_driver(void)
{
	delete_area(sArea);
}


const char **
publish_devices(void)
{
	return sDevices;
}


static status_t
fm_open(const char *name, uint32 flags, void **cookie)
{
	*cookie = NULL;
	return B_OK;
}


static status_t
fm_close(void *cookie)
{
	return B_OK;
}


static status_t
fm_free(void *cookie)
{
	return B_OK;
}


static status_t
fm_control(void *cookie, uint32 op, void *data, size_t length)
{
	switch (op) {
		case FORK_MAP_CLEAR:
			sPage[0] = 0;
			return B_OK;
		case FORK_MAP_READ: {
			uint32 value = sPage[0];
			/* In the syslog, which survives a panic (previous_syslog):
			 * shows which exit panicked. */
			dprintf("quasar_fork_map: team %" B_PRId32 " reads %#" B_PRIx32 "\n",
				team_get_current_team_id(), value);
			return user_memcpy(data, &value, sizeof(value));
		}
		case FORK_MAP_MAP:
		case FORK_MAP_MAP_SHARED: {
			/* As nvidia_gsp's NV_HAIKU_MAP, non-control-device path. */
			void *address = NULL;
			uint32 protection = B_READ_AREA | B_WRITE_AREA;
			if (op == FORK_MAP_MAP_SHARED)
				protection |= B_SHARED_AREA;
			area_id area = vm_map_physical_memory(team_get_current_team_id(),
				"quasar fork_map", &address, B_ANY_ADDRESS, B_PAGE_SIZE,
				protection, sPhysical, false);
			if (area < B_OK)
				return area;
			return user_memcpy(data, &address, sizeof(address));
		}
	}
	return B_DEV_INVALID_IOCTL;
}


static status_t
fm_read(void *cookie, off_t position, void *data, size_t *length)
{
	*length = 0;
	return B_OK;
}


static status_t
fm_write(void *cookie, off_t position, const void *data, size_t *length)
{
	*length = 0;
	return B_OK;
}


static device_hooks sHooks = {
	fm_open, fm_close, fm_free, fm_control, fm_read, fm_write,
	NULL, NULL, NULL, NULL
};


device_hooks *
find_device(const char *name)
{
	return &sHooks;
}
