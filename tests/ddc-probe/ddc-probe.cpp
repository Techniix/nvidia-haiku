/*
 * Read-only check of the GPU's I2C adapters and DDC/CI, for the hardware
 * run (renga-test.sh): lists the adapters RM registered, reads the EDID on
 * each, and asks each display for its brightness (DDC/CI Get VCP 0x10).
 * Never writes a VCP value.
 *
 *   ddc-probe [device]     (default /dev/graphics/nvidia0)
 *
 * Exit: 0 at least one adapter answered (a display with an EDID), 1 an
 * ioctl failed, 3 no adapter has a display (nothing to check).
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <OS.h>

#include "nv-haiku.h"
#include "NvDdc.h"


static int sFd = -1;


static status_t
Transfer(uint32 adapter, uint8 address, bool write, uint8 *data, uint16 length)
{
	nv_haiku_i2c_transfer t {};
	t.adapter = adapter;
	t.address = address;
	t.write = write ? 1 : 0;
	t.length = length;
	if (write)
		memcpy(t.data, data, length);
	if (ioctl(sFd, (uint32)NV_HAIKU_BASE + NV_HAIKU_I2C_TRANSFER, &t, sizeof(t)) < 0)
		return errno;
	if (!write)
		memcpy(data, t.data, length);
	return B_OK;
}


int
main(int argc, char **argv)
{
	const char *device = argc > 1 ? argv[1] : "/dev/graphics/nvidia0";
	sFd = open(device, O_RDWR | O_CLOEXEC);
	if (sFd < 0) {
		printf("FAIL: open %s: %s\n", device, strerror(errno));
		return 1;
	}
	nv_haiku_i2c_adapters list {};
	if (ioctl(sFd, (uint32)NV_HAIKU_BASE + NV_HAIKU_I2C_GET_ADAPTERS, &list,
			sizeof(list)) < 0) {
		printf("FAIL: NV_HAIKU_I2C_GET_ADAPTERS: %s\n", strerror(errno));
		return 1;
	}
	printf("%u adapter slot(s)\n", list.count);
	int displays = 0;
	for (uint32 i = 0; i < list.count && i < NV_HAIKU_I2C_MAX_ADAPTERS; i++) {
		if (list.port[i] == NV_HAIKU_I2C_NO_PORT)
			continue;
		printf("adapter %u: RM I2C port %u\n", i, list.port[i]);
		uint8 offset = 0, edid[128];
		status_t status = Transfer(i, 0x50, true, &offset, 1);
		if (status == B_OK)
			status = Transfer(i, 0x50, false, edid, sizeof(edid));
		if (status != B_OK) {
			printf("  no EDID (%s): nothing on this port\n", strerror(status));
			continue;
		}
		static const uint8 header[8] = {0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0};
		uint8 sum = 0;
		for (uint8 b : edid)
			sum += b;
		bool valid = memcmp(edid, header, 8) == 0 && sum == 0;
		printf("  EDID %s, manufacturer %c%c%c, product %#06x\n",
			valid ? "valid" : "INVALID (header or checksum)",
			'@' + ((edid[8] >> 2) & 0x1f), '@' + (((edid[8] & 3) << 3) | (edid[9] >> 5)),
			'@' + (edid[9] & 0x1f), edid[10] | edid[11] << 8);
		if (!valid)
			continue;
		displays++;

		uint8 request[8];
		size_t size = NvDdc::EncodeGetVcp(NvDdc::kVcpBrightness, request);
		status = Transfer(i, 0x37, true, request, (uint16)size);
		if (status != B_OK) {
			printf("  DDC/CI: request not acknowledged (%s)\n", strerror(status));
			continue;
		}
		snooze(40000);
		uint8 reply[11];
		status = Transfer(i, 0x37, false, reply, sizeof(reply));
		uint16 current, maximum;
		if (status != B_OK) {
			printf("  DDC/CI: no reply (%s)\n", strerror(status));
		} else if (NvDdc::DecodeGetVcpReply(reply, sizeof(reply),
				NvDdc::kVcpBrightness, current, maximum)) {
			printf("  DDC/CI brightness %u of %u\n", current, maximum);
		} else {
			printf("  DDC/CI: no usable reply:");
			for (uint8 b : reply)
				printf(" %02x", b);
			printf("\n");
		}
		snooze(50000);
	}
	close(sFd);
	if (displays == 0) {
		printf("SKIP: no adapter has a display\n");
		return 3;
	}
	printf("PASS: %d display(s) found on I2C\n", displays);
	return 0;
}
