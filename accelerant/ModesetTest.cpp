#include <stdio.h>
#include <string.h>

#include <Application.h>
#include <Screen.h>


int main()
{
	BApplication app("application/x-vnd.Test.ModesetTest");

	BScreen screen;

	display_mode mode {
		.timing = {
			.pixel_clock  = 148500,
			.h_display    =   1920,
			.h_sync_start =   2008,
			.h_sync_end   =   2052,
			.h_total      =   2200,
			.v_display    =   1080,
			.v_sync_start =   1084,
			.v_sync_end   =   1089,
			.v_total      =   1125,
			.flags        = B_POSITIVE_HSYNC | B_POSITIVE_VSYNC,
		},
		.space = B_RGB32,
		.virtual_width = 1920,
		.virtual_height = 1080,
	};
	// The 59.94 Hz variant of the same mode: pass it to SetMode() instead to
	// try a fractional refresh rate.
	[[maybe_unused]] display_mode mode2 {
		.timing = {
			.pixel_clock  = 148350,
			.h_display    =   1920,
			.h_sync_start =   2008,
			.h_sync_end   =   2052,
			.h_total      =   2200,
			.v_display    =   1080,
			.v_sync_start =   1084,
			.v_sync_end   =   1089,
			.v_total      =   1125,
			.flags        = B_POSITIVE_HSYNC | B_POSITIVE_VSYNC,
		},
		.space = B_RGB32,
		.virtual_width = 1920,
		.virtual_height = 1080,
	};
	status_t res = screen.SetMode(&mode, true);
	if (res < B_OK) {
		printf("[!] %s\n", strerror(res));
		return 1;
	}

	printf("[WAIT]"); fgetc(stdin);

	return 0;
}
