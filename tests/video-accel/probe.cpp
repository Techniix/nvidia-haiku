/*
 * Loads the "nvk" Media Kit video back end the way libmedia's roster does
 * and prints what it offers.
 *
 *   probe [path/to/nvk.so]   (default: the installed add-on)
 *
 * Exit 0: it found a device and listed its codecs; 3: no device (no NVIDIA
 * GPU with Vulkan Video decode, or "Hardware video decoding" off), which is
 * the expected result in QEMU; 1: a failure (the add-on did not load, or a
 * wrong interface version was accepted).
 */

#include <media/VideoAcceleration.h>

#include <image.h>
#include <stdio.h>

using namespace BPrivate;

int
main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1]
		: "/boot/system/add-ons/media/video_accelerators/nvk.so";
	image_id image = load_add_on(path);
	if (image < 0) {
		fprintf(stderr, "probe: cannot load %s\n", path);
		return 1;
	}
	instantiate_video_accelerator_func instantiate;
	if (get_image_symbol(image, "instantiate_video_accelerator",
			B_SYMBOL_TYPE_TEXT, (void **)&instantiate) != B_OK) {
		fprintf(stderr, "probe: no instantiate_video_accelerator\n");
		return 1;
	}
	if (instantiate(B_VIDEO_ACCELERATION_VERSION + 1) != NULL) {
		fprintf(stderr, "probe: a wrong interface version was accepted\n");
		return 1;
	}
	VideoAccelerator *accelerator = instantiate(B_VIDEO_ACCELERATION_VERSION);
	if (accelerator == NULL) {
		printf("probe: no device (expected without an NVIDIA GPU or with "
			"hardware video decoding off)\n");
		unload_add_on(image);
		return 3;
	}
	printf("probe: %s on %s (%s)\n", accelerator->Name(),
		accelerator->DeviceName(),
		accelerator->IsHardware() ? "hardware" : "software");
	for (int32 i = 0; i < accelerator->CountCapabilities(); i++) {
		const VideoAccelCapability *c = accelerator->CapabilityAt(i);
		printf("  %-28s decode=%d up to %dx%d formats=0x%x\n",
			VideoAcceleratorRoster::ProfileName(c->profile),
			(c->entrypoints & B_VIDEO_ACCEL_DECODE) != 0,
			(int)c->maxWidth, (int)c->maxHeight, (unsigned)c->formats);
	}
	delete accelerator;
	unload_add_on(image);
	return 0;
}
