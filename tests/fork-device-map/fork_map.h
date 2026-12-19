/* The test driver's interface (tests/fork-device-map). MIT licence. */
#ifndef QUASAR_FORK_MAP_H
#define QUASAR_FORK_MAP_H

#include <Drivers.h>

#define FORK_MAP_DEVICE "/dev/misc/quasar_fork_map"

enum {
	FORK_MAP_CLEAR = B_DEVICE_OP_CODES_END + 0x5100,
	FORK_MAP_READ,			/* uint32: the page's first word, read by the kernel */
	FORK_MAP_MAP,			/* void*: the page mapped without B_SHARED_AREA */
	FORK_MAP_MAP_SHARED,	/* void*: the page mapped with B_SHARED_AREA */
};

#endif
