/*
 * Copyright 2026, Quasar contributors. MIT licence.
 */
#include "NvDdc.h"

#include <errno.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>

#include "nv-haiku.h"


namespace {

// DDC/CI addresses (7-bit) and the 8-bit forms the checksums use.
const uint8 kDdcCiAddress = 0x37;		// the display (0x6E/0x6F on the wire)
const uint8 kEdidAddress = 0x50;
const uint8 kDisplayWrite = 0x6E;		// destination of host messages
const uint8 kHostVirtual = 0x50;		// checksum seed of display replies
const uint8 kHostSource = 0x51;			// source byte of host messages

// Opcodes.
const uint8 kGetVcp = 0x01;
const uint8 kGetVcpReply = 0x02;
const uint8 kSetVcp = 0x03;

// DDC/CI 1.1 timing: wait 40 ms for a reply, 50 ms between commands.
const bigtime_t kReplyDelay = 40000;
const bigtime_t kCommandGap = 50000;

const size_t kEdidBlock = 128;

}	// namespace


size_t
NvDdc::EncodeGetVcp(uint8 code, uint8 *out)
{
	out[0] = kHostSource;
	out[1] = 0x80 | 2;
	out[2] = kGetVcp;
	out[3] = code;
	uint8 sum = kDisplayWrite;
	for (int i = 0; i < 4; i++)
		sum ^= out[i];
	out[4] = sum;
	return 5;
}


size_t
NvDdc::EncodeSetVcp(uint8 code, uint16 value, uint8 *out)
{
	out[0] = kHostSource;
	out[1] = 0x80 | 4;
	out[2] = kSetVcp;
	out[3] = code;
	out[4] = value >> 8;
	out[5] = value & 0xff;
	uint8 sum = kDisplayWrite;
	for (int i = 0; i < 6; i++)
		sum ^= out[i];
	out[6] = sum;
	return 7;
}


// 6E 88 02 rc code type maxH maxL curH curL checksum. rc 0: supported.
bool
NvDdc::DecodeGetVcpReply(const uint8 *reply, size_t size, uint8 code,
	uint16 &current, uint16 &maximum)
{
	if (size < 11 || reply[0] != kDisplayWrite || reply[1] != (0x80 | 8)
		|| reply[2] != kGetVcpReply || reply[3] != 0 || reply[4] != code)
		return false;
	uint8 sum = kHostVirtual;
	for (int i = 0; i < 10; i++)
		sum ^= reply[i];
	if (sum != reply[10])
		return false;
	maximum = (uint16)(reply[6] << 8 | reply[7]);
	current = (uint16)(reply[8] << 8 | reply[9]);
	return true;
}


status_t
NvDdc::Transfer(uint32 adapter, uint8 address, bool write, uint8 *data,
	uint16 length)
{
	if (length == 0 || length > NV_HAIKU_I2C_MAX_DATA)
		return B_BAD_VALUE;
	nv_haiku_i2c_transfer transfer {};
	transfer.adapter = adapter;
	transfer.address = address;
	transfer.write = write ? 1 : 0;
	transfer.length = length;
	if (write)
		memcpy(transfer.data, data, length);
	if (ioctl(fDevFd, (uint32)NV_HAIKU_BASE + NV_HAIKU_I2C_TRANSFER, &transfer,
			sizeof(transfer)) < 0)
		return errno != 0 ? errno : B_IO_ERROR;
	if (!write)
		memcpy(data, transfer.data, length);
	return B_OK;
}


status_t
NvDdc::ReadEdid(uint32 adapter, uint8 *edid)
{
	uint8 offset = 0;
	status_t status = Transfer(adapter, kEdidAddress, true, &offset, 1);
	if (status != B_OK)
		return status;
	return Transfer(adapter, kEdidAddress, false, edid, kEdidBlock);
}


// Each adapter whose EDID block 0 is the display's. Adapters without a
// display answer nothing, which is an error from RM.
status_t
NvDdc::Find(const uint8 *edid, size_t edidSize)
{
	if (edid == nullptr || edidSize < kEdidBlock)
		return B_ENTRY_NOT_FOUND;
	std::vector<uint8> wanted(edid, edid + kEdidBlock);
	if (wanted == fEdid) {
		if (fAdapter >= 0)
			return B_OK;
		if (fNoDisplay)
			return B_ENTRY_NOT_FOUND;
	}
	fEdid = wanted;
	fAdapter = -1;
	fNoDisplay = false;
	fMaximum = 0;
	fWrittenUntil = 0;

	nv_haiku_i2c_adapters list {};
	if (ioctl(fDevFd, (uint32)NV_HAIKU_BASE + NV_HAIKU_I2C_GET_ADAPTERS, &list,
			sizeof(list)) < 0) {
		fNoDisplay = true;
		return B_ENTRY_NOT_FOUND;
	}
	uint32 count = std::min<uint32>(list.count, NV_HAIKU_I2C_MAX_ADAPTERS);
	for (uint32 i = 0; i < count; i++) {
		if (list.port[i] == NV_HAIKU_I2C_NO_PORT)
			continue;
		uint8 block[kEdidBlock];
		if (ReadEdid(i, block) != B_OK)
			continue;
		if (memcmp(block, wanted.data(), kEdidBlock) == 0) {
			fAdapter = (int32)i;
			return B_OK;
		}
	}
	fNoDisplay = true;
	return B_ENTRY_NOT_FOUND;
}


void
NvDdc::Pace(bigtime_t gap)
{
	bigtime_t now = system_time();
	if (now < fNextCommand)
		snooze(fNextCommand - now);
	fNextCommand = system_time() + gap;
}


status_t
NvDdc::GetVcp(uint8 code, uint16 &current, uint16 &maximum)
{
	// One retry: displays drop a request now and then.
	status_t status = B_IO_ERROR;
	for (int attempt = 0; attempt < 2; attempt++) {
		uint8 request[8];
		size_t size = EncodeGetVcp(code, request);
		Pace(kCommandGap);
		status = Transfer(fAdapter, kDdcCiAddress, true, request, (uint16)size);
		if (status != B_OK)
			continue;
		snooze(kReplyDelay);
		uint8 reply[11];
		status = Transfer(fAdapter, kDdcCiAddress, false, reply, sizeof(reply));
		if (status != B_OK)
			continue;
		if (DecodeGetVcpReply(reply, sizeof(reply), code, current, maximum))
			return B_OK;
		status = B_IO_ERROR;	// null message, unsupported or garbled
	}
	return status;
}


status_t
NvDdc::SetVcp(uint8 code, uint16 value)
{
	uint8 request[8];
	size_t size = EncodeSetVcp(code, value, request);
	Pace(kCommandGap);
	return Transfer(fAdapter, kDdcCiAddress, true, request, (uint16)size);
}


status_t
NvDdc::GetBrightness(const uint8 *edid, size_t edidSize, float *brightness)
{
	if (brightness == nullptr)
		return B_BAD_VALUE;
	status_t status = Find(edid, edidSize);
	if (status != B_OK)
		return status;
	// app_server reads the brightness back right after each write
	// (Desktop::SetBrightness, to store it), and a slider writes on every
	// move: a DDC/CI read then would cost about 90 ms more per step, and
	// a monitor still applying the write may answer with its old value,
	// which would be stored. Shortly after a write that the monitor took,
	// the written value is the answer.
	if (fMaximum != 0 && system_time() < fWrittenUntil) {
		*brightness = std::min(1.0f, (float)fWritten / fMaximum);
		return B_OK;
	}
	uint16 current, maximum;
	status = GetVcp(kVcpBrightness, current, maximum);
	if (status != B_OK)
		return status;
	if (maximum == 0)
		return B_NOT_SUPPORTED;
	fMaximum = maximum;
	*brightness = std::min(1.0f, (float)current / maximum);
	return B_OK;
}


status_t
NvDdc::SetBrightness(const uint8 *edid, size_t edidSize, float brightness)
{
	if (!(brightness >= 0.0f && brightness <= 1.0f))
		return B_BAD_VALUE;
	status_t status = Find(edid, edidSize);
	if (status != B_OK)
		return status;
	if (fMaximum == 0) {
		uint16 current, maximum;
		status = GetVcp(kVcpBrightness, current, maximum);
		if (status != B_OK)
			return status;
		if (maximum == 0)
			return B_NOT_SUPPORTED;
		fMaximum = maximum;
	}
	uint16 value = (uint16)std::lround(brightness * fMaximum);
	fWrittenUntil = 0;
	status = SetVcp(kVcpBrightness, value);
	if (status == B_OK) {
		fWritten = value;
		fWrittenUntil = system_time() + kWrittenValueTime;
	}
	return status;
}
