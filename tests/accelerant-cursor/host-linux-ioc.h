// Host builds of the present test only: Renga's <drm/drm_syncobj.h> encodes
// its requests with Renga's <linux/ioctl.h> macros (_LINUX_IOWR); on a Linux
// host glibc's <linux/ioctl.h> is found first, and has the same encoding
// under Linux's names.
#include <linux/ioctl.h>
#ifndef _LINUX_IOWR
#define _LINUX_IOWR(type, nr, size)	_IOWR(type, nr, size)
#define _LINUX_IOW(type, nr, size)	_IOW(type, nr, size)
#endif
