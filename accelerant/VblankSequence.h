#pragma once

/*
 * The sequence (vblank count) of <GpuPresent.h> events, from RM's per-head
 * vblank counter (NvPresent::Sequence()).
 *
 * RM's counter is 32 bits and counts vblank interrupts. A read keeps the
 * interrupt on for the next kKeepAliveVblanks vblanks
 * (VBLANK_INFO_GATHER_KEEPALIVE_SECONDS), so while reads come at least that
 * often it counts every vblank. After a longer idle stretch it goes on from
 * where it stopped. As Linux's DRM core does for drivers without a hardware
 * frame counter (drm_update_vblank_count()), the vblanks missed then are
 * estimated from the time that went by and the head's vblank period, which
 * is measured while counting is live. The sequence never goes back.
 * With variable refresh (VRR) the period is the average of the frames
 * just shown, and an idle display slows down, so an estimate after an
 * idle stretch is approximate there; Linux's estimate has the same limit.
 *
 * Plain C++, for tests/vblank-sequence.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <stdint.h>


class VblankSequence {
public:
	// RM keeps its vblank interrupt on for 60 x 5 vblanks after a read.
	static constexpr uint32_t kKeepAliveVblanks = 300;
	// Reads further apart than this may have missed vblanks; nearer ones
	// cannot (a margin below kKeepAliveVblanks).
	static constexpr uint32_t kLiveVblanks = 250;
	// The period is measured over at least this many live vblanks.
	static constexpr uint32_t kPeriodSpan = 60;
	// Until the period is known, reads this far apart (in microseconds)
	// may have missed vblanks: 300 vblanks at 600 Hz.
	static constexpr int64_t kUnknownPeriodLive = 500000;

	// The sequence for RM's counter \a counter read at \a now (system_time()).
	uint64_t Advance(uint32_t counter, int64_t now)
	{
		if (!fStarted) {
			fStarted = true;
			fSequence = counter;
			Rebase(counter, now);
			fCounter = counter;
			fTime = now;
			return fSequence;
		}

		const uint32_t delta = counter - fCounter;	// wraps as RM's does
		const int64_t elapsed = now > fTime ? now - fTime : 0;
		const bool live = fPeriod > 0
			? elapsed <= (int64_t)kLiveVblanks * fPeriod
			: elapsed <= kUnknownPeriodLive;

		uint64_t step = delta;
		if (!live) {
			if (fPeriod > 0) {
				const uint64_t byTime = (uint64_t)(elapsed / fPeriod);
				if (byTime > (uint64_t)delta + 1)
					step = byTime;
			}
			Rebase(counter, now);
		} else {
			const uint32_t span = counter - fBaseCounter;
			if (span >= kPeriodSpan) {
				fPeriod = (now - fBaseTime) / span;
				Rebase(counter, now);
			}
		}

		fSequence += step;
		fCounter = counter;
		fTime = now;
		return fSequence;
	}

	// The last sequence given out, for a read that failed.
	uint64_t Last() const {return fSequence;}
	// The measured vblank period in microseconds, 0 until known.
	int64_t Period() const {return fPeriod;}

private:
	void Rebase(uint32_t counter, int64_t now)
	{
		fBaseCounter = counter;
		fBaseTime = now;
	}

	bool fStarted = false;
	uint64_t fSequence = 0;
	uint32_t fCounter = 0;
	int64_t fTime = 0;
	int64_t fPeriod = 0;
	uint32_t fBaseCounter = 0;
	int64_t fBaseTime = 0;
};
