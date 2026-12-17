#pragma once

extern "C" {
#include <nvidia-modeset-os-interface.h>
}


// Handles nvkms_event_queue_changed() for a KAPI client; false if
// pOpenKernel is not one (then it is a user client's NvHaikuKmsDeviceHandle).
bool nv_haiku_kapi_event_queue_changed(nvkms_per_open_handle_t *pOpenKernel,
	NvBool eventsAvailable);

// Stops the KAPI event thread; at driver unload, after NVKMS is unloaded.
void nv_haiku_kapi_fini();
