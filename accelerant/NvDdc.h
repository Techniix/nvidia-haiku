/*
 * Monitor control over DDC/CI (VESA DDC/CI 1.1, MCCS): the brightness of
 * an external display, through the I2C adapters the kernel driver exposes
 * for RM's I2C ports (NV_HAIKU_I2C_*, as nvidia.ko's i2c adapters on
 * Linux, which ddcutil uses). RM sends DisplayPort transfers over the AUX
 * channel.
 *
 * The adapter is found by the display's EDID: each adapter's EDID (address
 * 0x50) is compared with the one NVKMS reports, so a command never goes to
 * another display. A changed EDID (another monitor) starts the search again.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */
#pragma once

#include <OS.h>

#include <stddef.h>
#include <stdint.h>

#include <vector>


class NvDdc {
public:
	// devFd: the GPU device (the accelerant's), which answers
	// NV_HAIKU_I2C_GET_ADAPTERS and NV_HAIKU_I2C_TRANSFER.
	explicit NvDdc(int devFd): fDevFd(devFd) {}

	// edid: the display's EDID from NVKMS. Brightness is 0..1 of the
	// monitor's own range (VCP 0x10, its maximum from the monitor).
	status_t GetBrightness(const uint8 *edid, size_t edidSize, float *brightness);
	status_t SetBrightness(const uint8 *edid, size_t edidSize, float brightness);

	// DDC/CI wire format, for tests: a host-to-display message to 0x37 and
	// the check of a Get VCP Feature reply.
	static size_t EncodeGetVcp(uint8 code, uint8 *out);
	static size_t EncodeSetVcp(uint8 code, uint16 value, uint8 *out);
	static bool DecodeGetVcpReply(const uint8 *reply, size_t size, uint8 code,
		uint16 &current, uint16 &maximum);

	static const uint8 kVcpBrightness = 0x10;

private:
	status_t Find(const uint8 *edid, size_t edidSize);
	status_t Transfer(uint32 adapter, uint8 address, bool write, uint8 *data,
		uint16 length);
	status_t ReadEdid(uint32 adapter, uint8 *edid);
	status_t GetVcp(uint8 code, uint16 &current, uint16 &maximum);
	status_t SetVcp(uint8 code, uint16 value);
	void Pace(bigtime_t gap);

	int fDevFd;
	int32 fAdapter = -1;			// -1: not searched (or EDID changed)
	std::vector<uint8> fEdid;		// the EDID fAdapter was found for
	bool fNoDisplay = false;		// searched, nothing matched fEdid
	bigtime_t fNextCommand = 0;		// DDC/CI: no command before this
	uint16 fMaximum = 0;			// the monitor's brightness maximum
	// The value last written and until when a read answers with it: see
	// GetBrightness().
	uint16 fWritten = 0;
	bigtime_t fWrittenUntil = 0;

public:
	// How long a read after a write answers with the written value.
	static const bigtime_t kWrittenValueTime = 500000;
};
