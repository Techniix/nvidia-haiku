#pragma once

#include <OS.h>
#include <drivers/Drivers.h>


#define NVIDIA_CONTROL_DEVICE_NAME "nvidiactl"
#define NVIDIA_DEVICE_NAME "graphics/nvidia"


enum {
	NV_HAIKU_BASE = B_DEVICE_OP_CODES_END + 1,
};

enum {
	NV_HAIKU_GET_COOKIE = 0, // kernel only
	NV_HAIKU_MAP,
	NV_HAIKU_I2C_GET_ADAPTERS,	// nv_haiku_i2c_adapters
	NV_HAIKU_I2C_TRANSFER,		// nv_haiku_i2c_transfer
	NV_HAIKU_GET_GPU_ID,		// uint32: RM's gpu_id of this GPU device
};


typedef struct {
	char name[B_OS_NAME_LENGTH];
	void *address;
	uint32 addressSpec;
	uint32 protection;
} nv_haiku_map_params;

// I2C on the GPU device (not nvidiactl), as Linux's nvidia.ko exposes RM's
// I2C ports as i2c adapters: for DDC/CI monitor control (brightness) from
// the accelerant. An adapter is an RM I2C port; RM sends DisplayPort ones
// over the DP AUX channel. Data goes to or comes from data[0..length).
#define NV_HAIKU_I2C_MAX_ADAPTERS 16
#define NV_HAIKU_I2C_MAX_DATA 256
#define NV_HAIKU_I2C_NO_PORT 0xffffffffU

typedef struct {
	uint32 count;		/* slots filled in below */
	uint32 port[NV_HAIKU_I2C_MAX_ADAPTERS];	/* NV_HAIKU_I2C_NO_PORT: free */
} nv_haiku_i2c_adapters;

typedef struct {
	uint32 adapter;		/* slot in nv_haiku_i2c_adapters */
	uint8 address;		/* 7-bit I2C address */
	uint8 write;		/* 1: send data, 0: read into data */
	uint16 length;		/* 1 .. NV_HAIKU_I2C_MAX_DATA */
	uint8 data[NV_HAIKU_I2C_MAX_DATA];
} nv_haiku_i2c_transfer;
