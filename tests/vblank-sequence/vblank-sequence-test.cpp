/*
 * Host test of accelerant/VblankSequence.h against a model of RM's vblank
 * counter: vblanks every `period` microseconds; RM's 32-bit counter goes up
 * at a vblank only while its interrupt is on, which a read keeps on for the
 * next 300 vblanks. The sequence must follow the true vblank count: exactly
 * while reads come often, within one vblank after idle stretches, never
 * backwards.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <stdio.h>
#include <stdlib.h>

#include "VblankSequence.h"


static int sFailures = 0;
static int sChecks = 0;
#define CHECK(cond, ...) do { \
	sChecks++; \
	if (!(cond)) { \
		sFailures++; \
		fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
		fprintf(stderr, __VA_ARGS__); \
		fputc('\n', stderr); \
	} \
} while (0)


// A head and RM's counter for it.
struct Rm {
	int64_t period;			// microseconds
	int64_t start;			// time of vblank 0
	uint32_t counter;		// RM's counter
	int64_t counted = -1;	// the last vblank RM has handled
	int64_t aliveUntil = -1;	// RM's interrupt is on through this vblank

	Rm(int64_t period, uint32_t counter, int64_t start = 1000000)
		: period(period), start(start), counter(counter) {}

	int64_t VblankAt(int64_t now) const	// the last vblank at or before now
		{ return now < start ? -1 : (now - start) / period; }

	// A read at \a now: the vblanks since the last one counted while the
	// interrupt was on, then the interrupt kept on.
	uint32_t Read(int64_t now)
	{
		int64_t last = VblankAt(now);
		for (int64_t v = counted + 1; v <= last; v++) {
			if (v <= aliveUntil)
				counter++;
		}
		counted = last;
		aliveUntil = last + VblankSequence::kKeepAliveVblanks;
		return counter;
	}
};


int
main()
{
	{
		// 60 Hz, a read every frame for 10 s: exact, and the period found.
		Rm rm(16667, 1000);
		VblankSequence seq;
		int64_t now = rm.start + 3000;
		uint64_t first = seq.Advance(rm.Read(now), now);
		int64_t firstVblank = rm.VblankAt(now);
		bool exact = true;
		uint64_t previous = first;
		for (int i = 0; i < 600; i++) {
			now += rm.period;
			uint64_t s = seq.Advance(rm.Read(now), now);
			exact &= s - first == (uint64_t)(rm.VblankAt(now) - firstVblank);
			exact &= s >= previous;
			previous = s;
		}
		CHECK(exact, "every frame");
		CHECK(llabs(seq.Period() - rm.period) <= 2, "period %lld",
			(long long)seq.Period());

		// A minute idle: RM counted 300 more vblanks, then stopped.
		now += 60 * 1000000;
		uint64_t s = seq.Advance(rm.Read(now), now);
		int64_t real = rm.VblankAt(now) - firstVblank;
		CHECK(llabs((int64_t)(s - first) - real) <= 1,
			"after a minute idle: %llu, real %lld",
			(unsigned long long)(s - first), (long long)real);

		// And exact again afterwards.
		uint64_t base = s;
		int64_t baseVblank = rm.VblankAt(now);
		exact = true;
		for (int i = 0; i < 120; i++) {
			now += rm.period;
			s = seq.Advance(rm.Read(now), now);
			exact &= s - base == (uint64_t)(rm.VblankAt(now) - baseVblank);
		}
		CHECK(exact, "every frame after the gap");
	}

	{
		// Reads at odd times between vblanks, every 1 to 200 vblanks (always
		// live): exact; 144 Hz.
		Rm rm(6944, 5);
		VblankSequence seq;
		int64_t now = rm.start + 100;
		uint64_t first = seq.Advance(rm.Read(now), now);
		int64_t firstVblank = rm.VblankAt(now);
		bool exact = true;
		srand(7);
		for (int i = 0; i < 2000; i++) {
			now += (rand() % 200 + 1) * rm.period / 1 + rand() % 3000 - 1500;
			uint64_t s = seq.Advance(rm.Read(now), now);
			exact &= s - first == (uint64_t)(rm.VblankAt(now) - firstVblank);
		}
		CHECK(exact, "irregular live reads");
		CHECK(llabs(seq.Period() - rm.period) <= 2, "period %lld",
			(long long)seq.Period());
	}

	{
		// RM's counter wraps; reads every frame.
		Rm rm(16667, 0xffffff00u);
		VblankSequence seq;
		int64_t now = rm.start + 10;
		uint64_t first = seq.Advance(rm.Read(now), now);
		uint64_t s = first;
		for (int i = 0; i < 1000; i++) {
			now += rm.period;
			s = seq.Advance(rm.Read(now), now);
		}
		CHECK(rm.counter < 0x1000 && s - first == 1000,
			"wrap: counter %#x, %llu", rm.counter,
			(unsigned long long)(s - first));
	}

	{
		// Idle before the period is known: no estimate, but never backwards;
		// the next idle stretch is estimated once the period is known.
		Rm rm(16667, 0);
		VblankSequence seq;
		int64_t now = rm.start + 10;
		uint64_t first = seq.Advance(rm.Read(now), now);
		now += 30 * 1000000;
		uint64_t s = seq.Advance(rm.Read(now), now);
		CHECK(s == first + VblankSequence::kKeepAliveVblanks && seq.Period() == 0,
			"unknown period: %llu", (unsigned long long)(s - first));
		for (int i = 0; i < 100; i++) {
			now += rm.period;
			s = seq.Advance(rm.Read(now), now);
		}
		CHECK(seq.Period() != 0, "period learnt");
		uint64_t before = s;
		int64_t beforeVblank = rm.VblankAt(now);
		now += 20 * 1000000;
		s = seq.Advance(rm.Read(now), now);
		int64_t real = rm.VblankAt(now) - beforeVblank;
		CHECK(llabs((int64_t)(s - before) - real) <= 1, "estimated: %llu, "
			"real %lld", (unsigned long long)(s - before), (long long)real);
	}

	{
		// The mode changes from 60 to 120 Hz: the period follows, and a later
		// idle stretch is estimated at the new rate.
		Rm rm(16667, 0);
		VblankSequence seq;
		int64_t now = rm.start + 10;
		seq.Advance(rm.Read(now), now);
		for (int i = 0; i < 200; i++) {
			now += rm.period;
			seq.Advance(rm.Read(now), now);
		}
		// New timing from here: vblank 0 of the new mode at `now`.
		Rm fast(8333, rm.counter, now);
		fast.aliveUntil = 300;
		fast.counted = 0;
		for (int i = 0; i < 300; i++) {
			now += fast.period;
			seq.Advance(fast.Read(now), now);
		}
		CHECK(llabs(seq.Period() - fast.period) <= 2, "period after the "
			"change %lld", (long long)seq.Period());
		uint64_t before = seq.Last();
		int64_t beforeVblank = fast.VblankAt(now);
		now += 10 * 1000000;
		uint64_t s = seq.Advance(fast.Read(now), now);
		int64_t real = fast.VblankAt(now) - beforeVblank;
		CHECK(llabs((int64_t)(s - before) - real) <= 1, "120 Hz gap: %llu, "
			"real %lld", (unsigned long long)(s - before), (long long)real);
	}

	{
		// Reads out of order in time (two threads): never backwards.
		VblankSequence seq;
		uint64_t a = seq.Advance(100, 2000000);
		uint64_t b = seq.Advance(100, 1999000);
		uint64_t c = seq.Advance(101, 2016000);
		CHECK(b >= a && c >= b, "%llu %llu %llu", (unsigned long long)a,
			(unsigned long long)b, (unsigned long long)c);
	}

	if (sFailures != 0) {
		fprintf(stderr, "vblank-sequence-test: %d of %d checks failed\n",
			sFailures, sChecks);
		return 1;
	}
	printf("vblank-sequence-test: %d checks passed\n", sChecks);
	return 0;
}
