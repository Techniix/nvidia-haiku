/*
 * Checks the vertical retrace semaphore for the hardware run
 * (renga-test.sh): waits on BScreen::WaitForRetrace() repeatedly and
 * compares the time between retraces with the refresh period of the first
 * display's mode. Read only: it sets no mode.
 *
 * The semaphore exists with "Sync drawing to the screen's refresh" on in
 * the Graphics preferences (vertical_retrace; accelerant/NvRetrace.cpp),
 * from the next desktop start.
 *
 *   retrace-probe
 *
 * Exit: 0 the retraces come at the mode's refresh rate (median within
 * 10 %), 1 they do not or too many waits timed out, 3 no retrace
 * semaphore (the switch is off, or the driver has none).
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include <Application.h>
#include <OS.h>
#include <Screen.h>


static const int kWaits = 120;
// The accelerant makes its vblank request only once a thread waits, and
// looks for waiters every 100 ms (NvRetrace::kIdlePoll); a wait before
// that ends by its timeout.
static const bigtime_t kTimeout = 100000;
static const int kMaxTimeouts = 5;


int
main()
{
	BApplication app("application/x-vnd.Quasar-retrace-probe");
	BScreen screen(B_MAIN_SCREEN_ID);
	if (!screen.IsValid()) {
		printf("retrace-probe: no screen\n");
		return 1;
	}

	display_mode mode;
	if (screen.GetMode(&mode) != B_OK || mode.timing.h_total == 0
			|| mode.timing.v_total == 0 || mode.timing.pixel_clock == 0) {
		printf("retrace-probe: the display mode has no timing\n");
		return 1;
	}
	const double refresh = mode.timing.pixel_clock * 1000.0
		/ ((double)mode.timing.h_total * mode.timing.v_total);
	const double period = 1000000.0 / refresh;
	printf("mode: %ux%u at %.2f Hz (a retrace every %.0f us)\n",
		mode.virtual_width, mode.virtual_height, refresh, period);

	status_t status = screen.WaitForRetrace(kTimeout);
	if (status != B_OK && status != B_TIMED_OUT) {
		printf("no retrace semaphore (%s): \"Sync drawing to the screen's "
			"refresh\" is off in the Graphics preferences, the desktop was "
			"not restarted since, or the driver has none\n", strerror(status));
		return 3;
	}

	std::vector<bigtime_t> intervals;
	int timeouts = 0;
	bigtime_t last = status == B_OK ? system_time() : 0;
	for (int i = 0; i < kWaits; i++) {
		status = screen.WaitForRetrace(kTimeout);
		const bigtime_t now = system_time();
		if (status == B_TIMED_OUT) {
			timeouts++;
			last = 0;
			continue;
		}
		if (status != B_OK) {
			printf("retrace-probe: WaitForRetrace: %s\n", strerror(status));
			return 1;
		}
		if (last != 0)
			intervals.push_back(now - last);
		last = now;
	}

	printf("%d waits: %zu intervals, %d timed out\n", kWaits,
		intervals.size(), timeouts);
	if (intervals.size() < kWaits / 2) {
		printf("retrace-probe: too few retraces\n");
		return 1;
	}
	std::sort(intervals.begin(), intervals.end());
	const bigtime_t median = intervals[intervals.size() / 2];
	printf("interval: median %lld us, min %lld us, max %lld us (%.2f Hz)\n",
		(long long)median, (long long)intervals.front(),
		(long long)intervals.back(), 1000000.0 / median);

	bool ok = true;
	if (median < period * 0.9 || median > period * 1.1) {
		printf("retrace-probe: the median is not the mode's period\n");
		ok = false;
	}
	if (timeouts > kMaxTimeouts) {
		printf("retrace-probe: more than %d waits timed out\n", kMaxTimeouts);
		ok = false;
	}
	return ok ? 0 : 1;
}
