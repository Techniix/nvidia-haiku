/*
 * futex-basic: checks Renga's futex() (R-3, Renga 08402b1570, image
 * 2026.12.14-batch18) the way Mesa uses it, before Quasar's Mesa relies on
 * it for its CPU waits.
 *
 * Mesa's src/util/futex.c calls
 *   futex(addr, FUTEX_WAKE, count, NULL, NULL, 0)
 *   futex(addr, FUTEX_WAIT_BITSET, value, abs_timeout, NULL, FUTEX_BITSET_MATCH_ANY)
 * with an absolute CLOCK_MONOTONIC timeout, and without FUTEX_PRIVATE_FLAG,
 * so the word may be in memory shared with another process (NVK's exported
 * sync pages are). Those are the calls checked first; plain FUTEX_WAIT with a
 * relative timeout, the private variants and FUTEX_CMP_REQUEUE follow.
 *
 * Cases:
 *   value-mismatch   FUTEX_WAIT on a word that differs: -1, EAGAIN, at once
 *   wake-nobody      FUTEX_WAKE with no waiter returns 0
 *   timeout-rel      FUTEX_WAIT, relative 50 ms: ETIMEDOUT after 50 ms or more
 *   timeout-abs      FUTEX_WAIT_BITSET, absolute monotonic deadline 50 ms out
 *   past-deadline    FUTEX_WAIT_BITSET with a deadline already past: ETIMEDOUT
 *   threads          8 threads wait (shared and private ops); FUTEX_WAKE
 *                    INT_MAX wakes all of them; the count returned is checked
 *   wake-one         2 waiters, FUTEX_WAKE 1 wakes exactly one
 *   bitset           a waiter with bitset 0x1 is not woken by WAKE_BITSET 0x2,
 *                    and is by 0x1
 *   requeue          FUTEX_CMP_REQUEUE moves waiters to a second word, which
 *                    then wakes them
 *   processes        a forked child waits on a MAP_SHARED word (no private
 *                    flag), the parent wakes it
 *   pingpong         round trips between two threads on futex words and on a
 *                    pthread mutex and condition variable, for the record:
 *                    the numbers are a baseline, not a pass/fail criterion
 *
 * Exit status 0 when every case passes. Each case has a 5 s watchdog, so a
 * lost wakeup fails instead of hanging the run.
 *
 * Usage: futex-basic [--iterations N]   (pingpong round trips, default 100000)
 */

#define _DEFAULT_SOURCE
#define _GNU_SOURCE

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef __HAIKU__
#	include <sys/futex.h>
#else
#	include <linux/futex.h>
#	include <sys/syscall.h>
static int
futex(uint32_t *uaddr, int op, uint32_t val, const struct timespec *timeout,
	uint32_t *uaddr2, uint32_t val3)
{
	return (int)syscall(SYS_futex, uaddr, op, val, timeout, uaddr2, val3);
}
#endif


static int sFailures;

static uint64_t
now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void
result(const char *name, bool ok, const char *detail)
{
	printf("%-16s %s%s%s\n", name, ok ? "PASS" : "FAIL",
		detail[0] ? "  " : "", detail);
	fflush(stdout);
	if (!ok)
		sFailures++;
}

static void
watchdog(int sig)
{
	(void)sig;
	static const char msg[] = "watchdog: a case did not finish in 5 s "
		"(lost wakeup?)\n";
	ssize_t n = write(STDOUT_FILENO, msg, sizeof(msg) - 1);
	(void)n;
	_exit(3);
}

static void
arm(void)
{
	alarm(5);
}


/* --- single-thread cases ---------------------------------------------- */

static void
case_value_mismatch(void)
{
	uint32_t word = 1;
	struct timespec rel = { 1, 0 };
	uint64_t t0 = now_ns();
	errno = 0;
	int r = futex(&word, FUTEX_WAIT, 0, &rel, NULL, 0);
	int e = errno;
	uint64_t dt = now_ns() - t0;
	char d[128];
	snprintf(d, sizeof(d), "returned %d, errno %s, %.3f ms", r, strerror(e),
		dt / 1e6);
	result("value-mismatch", r == -1 && e == EAGAIN && dt < 100000000ull, d);
}

static void
case_wake_nobody(void)
{
	uint32_t word = 0;
	int r = futex(&word, FUTEX_WAKE, INT_MAX, NULL, NULL, 0);
	char d[64];
	snprintf(d, sizeof(d), "returned %d", r);
	result("wake-nobody", r == 0, d);
}

static void
case_timeout_rel(void)
{
	uint32_t word = 0;
	struct timespec rel = { 0, 50000000 };
	uint64_t t0 = now_ns();
	errno = 0;
	int r = futex(&word, FUTEX_WAIT, 0, &rel, NULL, 0);
	int e = errno;
	uint64_t dt = now_ns() - t0;
	char d[128];
	snprintf(d, sizeof(d), "returned %d, errno %s, %.3f ms", r, strerror(e),
		dt / 1e6);
	result("timeout-rel", r == -1 && e == ETIMEDOUT && dt >= 49000000ull
		&& dt < 1000000000ull, d);
}

static struct timespec
deadline_in(uint64_t ns)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	uint64_t t = (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec + ns;
	ts.tv_sec = t / 1000000000ull;
	ts.tv_nsec = t % 1000000000ull;
	return ts;
}

static void
case_timeout_abs(void)
{
	uint32_t word = 0;
	struct timespec abs = deadline_in(50000000ull);
	uint64_t t0 = now_ns();
	errno = 0;
	int r = futex(&word, FUTEX_WAIT_BITSET, 0, &abs, NULL,
		FUTEX_BITSET_MATCH_ANY);
	int e = errno;
	uint64_t dt = now_ns() - t0;
	char d[128];
	snprintf(d, sizeof(d), "returned %d, errno %s, %.3f ms (Mesa's wait)", r,
		strerror(e), dt / 1e6);
	result("timeout-abs", r == -1 && e == ETIMEDOUT && dt >= 49000000ull
		&& dt < 1000000000ull, d);
}

static void
case_past_deadline(void)
{
	uint32_t word = 0;
	struct timespec abs = { 0, 1 };	/* long past on CLOCK_MONOTONIC */
	uint64_t t0 = now_ns();
	errno = 0;
	int r = futex(&word, FUTEX_WAIT_BITSET, 0, &abs, NULL,
		FUTEX_BITSET_MATCH_ANY);
	int e = errno;
	uint64_t dt = now_ns() - t0;
	char d[128];
	snprintf(d, sizeof(d), "returned %d, errno %s, %.3f ms", r, strerror(e),
		dt / 1e6);
	result("past-deadline", r == -1 && e == ETIMEDOUT && dt < 100000000ull, d);
}


/* --- threads ----------------------------------------------------------- */

struct waiter {
	pthread_t thread;
	uint32_t *word;
	int op;
	uint32_t expect;
	uint32_t bitset;
	atomic_int *started;
	atomic_int woken;
	int ret, err;
};

static void *
waiter_main(void *arg)
{
	struct waiter *w = arg;
	atomic_fetch_add(w->started, 1);
	errno = 0;
	if ((w->op & ~FUTEX_PRIVATE_FLAG) == FUTEX_WAIT_BITSET) {
		struct timespec abs = deadline_in(4000000000ull);
		w->ret = futex(w->word, w->op, w->expect, &abs, NULL, w->bitset);
	} else {
		struct timespec rel = { 4, 0 };
		w->ret = futex(w->word, w->op, w->expect, &rel, NULL, 0);
	}
	w->err = errno;
	atomic_store(&w->woken, 1);
	return NULL;
}

/* Waits until every waiter has called futex(); a short sleep after "started"
   covers the gap between the counter and the call itself. A waiter that gets
   there after the word changed returns EAGAIN, which the cases accept. */
static void
wait_started(atomic_int *started, int n)
{
	while (atomic_load(started) < n)
		usleep(100);
	usleep(20000);
}

static void
start_waiters(struct waiter *w, int n, uint32_t *word, int op,
	uint32_t bitset, atomic_int *started)
{
	for (int i = 0; i < n; i++) {
		memset(&w[i], 0, sizeof(w[i]));
		w[i].word = word;
		w[i].op = op;
		w[i].expect = *word;
		w[i].bitset = bitset;
		w[i].started = started;
		pthread_create(&w[i].thread, NULL, waiter_main, &w[i]);
	}
	wait_started(started, n);
}

static int
count_woken(struct waiter *w, int n)
{
	int c = 0;
	for (int i = 0; i < n; i++)
		c += atomic_load(&w[i].woken);
	return c;
}

static bool
all_ok(struct waiter *w, int n)
{
	for (int i = 0; i < n; i++) {
		if (w[i].ret != 0 && !(w[i].ret == -1 && w[i].err == EAGAIN))
			return false;
	}
	return true;
}

static void
case_threads(const char *name, int waitOp, int wakeOp)
{
	enum { N = 8 };
	static uint32_t word;
	struct waiter w[N];
	atomic_int started = 0;
	word = 0;
	start_waiters(w, N, &word, waitOp, FUTEX_BITSET_MATCH_ANY, &started);
	__atomic_store_n(&word, 1, __ATOMIC_SEQ_CST);
	uint64_t t0 = now_ns();
	int r = futex(&word, wakeOp, INT_MAX, NULL, NULL, 0);
	for (int i = 0; i < N; i++)
		pthread_join(w[i].thread, NULL);
	uint64_t dt = now_ns() - t0;
	char d[160];
	snprintf(d, sizeof(d), "wake returned %d, %d of %d woken, all back in "
		"%.3f ms", r, count_woken(w, N), N, dt / 1e6);
	result(name, r >= 0 && r <= N && count_woken(w, N) == N && all_ok(w, N)
		&& dt < 1000000000ull, d);
}

static void
case_wake_one(void)
{
	static uint32_t word;
	struct waiter w[2];
	atomic_int started = 0;
	word = 0;
	start_waiters(w, 2, &word, FUTEX_WAIT, 0, &started);
	int r1 = futex(&word, FUTEX_WAKE, 1, NULL, NULL, 0);
	usleep(50000);
	int woken1 = count_woken(w, 2);
	int r2 = futex(&word, FUTEX_WAKE, 1, NULL, NULL, 0);
	for (int i = 0; i < 2; i++)
		pthread_join(w[i].thread, NULL);
	char d[160];
	snprintf(d, sizeof(d), "first wake returned %d and woke %d, second "
		"returned %d", r1, woken1, r2);
	result("wake-one", r1 == 1 && woken1 == 1 && r2 == 1 && all_ok(w, 2), d);
}

static void
case_bitset(void)
{
	static uint32_t word;
	struct waiter w[1];
	atomic_int started = 0;
	word = 0;
	start_waiters(w, 1, &word, FUTEX_WAIT_BITSET, 0x1, &started);
	int r1 = futex(&word, FUTEX_WAKE_BITSET, INT_MAX, NULL, NULL, 0x2);
	usleep(50000);
	int early = count_woken(w, 1);
	int r2 = futex(&word, FUTEX_WAKE_BITSET, INT_MAX, NULL, NULL, 0x1);
	pthread_join(w[0].thread, NULL);
	char d[160];
	snprintf(d, sizeof(d), "wake 0x2 returned %d (woken: %d), wake 0x1 "
		"returned %d", r1, early, r2);
	result("bitset", r1 == 0 && early == 0 && r2 == 1 && w[0].ret == 0, d);
}

static void
case_requeue(void)
{
	enum { N = 4 };
	static uint32_t from, to;
	struct waiter w[N];
	atomic_int started = 0;
	from = 0;
	to = 0;
	start_waiters(w, N, &from, FUTEX_WAIT, 0, &started);
	/* Wake one, move the rest (the count to move goes in "timeout"). */
	int r = futex(&from, FUTEX_CMP_REQUEUE, 1,
		(const struct timespec *)(uintptr_t)INT_MAX, &to, 0);
	usleep(50000);
	int afterRequeue = count_woken(w, N);
	int r2 = futex(&to, FUTEX_WAKE, INT_MAX, NULL, NULL, 0);
	for (int i = 0; i < N; i++)
		pthread_join(w[i].thread, NULL);
	char d[200];
	snprintf(d, sizeof(d), "CMP_REQUEUE returned %d (woken %d), wake on the "
		"second word returned %d", r, afterRequeue, r2);
	result("requeue", r == N && afterRequeue == 1 && r2 == N - 1
		&& all_ok(w, N), d);
}


/* --- processes --------------------------------------------------------- */

static void
case_processes(void)
{
	uint32_t *shared = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
		MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (shared == MAP_FAILED) {
		result("processes", false, "mmap(MAP_SHARED) failed");
		return;
	}
	shared[0] = 0;	/* the futex word */
	shared[1] = 0;	/* the child sets it just before waiting */
	pid_t pid = fork();
	if (pid == 0) {
		__atomic_store_n(&shared[1], 1, __ATOMIC_SEQ_CST);
		struct timespec abs = deadline_in(4000000000ull);
		int r = futex(&shared[0], FUTEX_WAIT_BITSET, 0, &abs, NULL,
			FUTEX_BITSET_MATCH_ANY);
		if (r == 0 || (r == -1 && errno == EAGAIN))
			_exit(__atomic_load_n(&shared[0], __ATOMIC_SEQ_CST) == 1 ? 0 : 2);
		_exit(1);
	}
	while (__atomic_load_n(&shared[1], __ATOMIC_SEQ_CST) == 0)
		usleep(100);
	usleep(20000);
	__atomic_store_n(&shared[0], 1, __ATOMIC_SEQ_CST);
	uint64_t t0 = now_ns();
	int r = futex(&shared[0], FUTEX_WAKE, INT_MAX, NULL, NULL, 0);
	int status = 0;
	waitpid(pid, &status, 0);
	uint64_t dt = now_ns() - t0;
	char d[160];
	snprintf(d, sizeof(d), "wake returned %d, child exit %d, %.3f ms", r,
		WIFEXITED(status) ? WEXITSTATUS(status) : -1, dt / 1e6);
	result("processes", r == 1 && WIFEXITED(status)
		&& WEXITSTATUS(status) == 0 && dt < 1000000000ull, d);
	munmap(shared, 4096);
}


/* --- ping-pong --------------------------------------------------------- */

static long sIterations = 100000;
static uint32_t sPing;
static pthread_mutex_t sLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sCond = PTHREAD_COND_INITIALIZER;
static long sTurn;

static void *
futex_ponger(void *arg)
{
	(void)arg;
	for (long i = 0; i < sIterations; i++) {
		uint32_t want = (uint32_t)(2 * i + 1);
		uint32_t v;
		while ((v = __atomic_load_n(&sPing, __ATOMIC_ACQUIRE)) != want)
			futex(&sPing, FUTEX_WAIT_PRIVATE, v, NULL, NULL, 0);
		__atomic_store_n(&sPing, want + 1, __ATOMIC_RELEASE);
		futex(&sPing, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
	}
	return NULL;
}

static void *
cond_ponger(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&sLock);
	for (long i = 0; i < sIterations; i++) {
		while (sTurn != 2 * i + 1)
			pthread_cond_wait(&sCond, &sLock);
		sTurn++;
		pthread_cond_broadcast(&sCond);
	}
	pthread_mutex_unlock(&sLock);
	return NULL;
}

static void
case_pingpong(void)
{
	pthread_t t;
	sPing = 0;
	pthread_create(&t, NULL, futex_ponger, NULL);
	uint64_t t0 = now_ns();
	for (long i = 0; i < sIterations; i++) {
		__atomic_store_n(&sPing, (uint32_t)(2 * i + 1), __ATOMIC_RELEASE);
		futex(&sPing, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
		uint32_t want = (uint32_t)(2 * i + 2);
		uint32_t v;
		while ((v = __atomic_load_n(&sPing, __ATOMIC_ACQUIRE)) != want)
			futex(&sPing, FUTEX_WAIT_PRIVATE, v, NULL, NULL, 0);
	}
	pthread_join(t, NULL);
	double futexUs = (now_ns() - t0) / 1e3 / sIterations;

	sTurn = 0;
	pthread_create(&t, NULL, cond_ponger, NULL);
	t0 = now_ns();
	pthread_mutex_lock(&sLock);
	for (long i = 0; i < sIterations; i++) {
		sTurn = 2 * i + 1;
		pthread_cond_broadcast(&sCond);
		while (sTurn != 2 * i + 2)
			pthread_cond_wait(&sCond, &sLock);
	}
	pthread_mutex_unlock(&sLock);
	pthread_join(t, NULL);
	double condUs = (now_ns() - t0) / 1e3 / sIterations;

	char d[200];
	snprintf(d, sizeof(d), "%ld round trips: futex %.2f us, pthread "
		"mutex+cond %.2f us per round trip", sIterations, futexUs, condUs);
	result("pingpong", true, d);
}


int
main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--iterations") == 0 && i + 1 < argc)
			sIterations = atol(argv[++i]);
		else {
			fprintf(stderr, "usage: %s [--iterations N]\n", argv[0]);
			return 2;
		}
	}
	signal(SIGALRM, watchdog);
	setvbuf(stdout, NULL, _IOLBF, 0);

	arm(); case_value_mismatch();
	arm(); case_wake_nobody();
	arm(); case_timeout_rel();
	arm(); case_timeout_abs();
	arm(); case_past_deadline();
	arm(); case_threads("threads", FUTEX_WAIT_BITSET, FUTEX_WAKE);
	arm(); case_threads("threads-private", FUTEX_WAIT_PRIVATE,
		FUTEX_WAKE_PRIVATE);
	arm(); case_wake_one();
	arm(); case_bitset();
	arm(); case_requeue();
	arm(); case_processes();
	alarm(120); case_pingpong();
	alarm(0);

	printf("%s: %d failure%s\n", sFailures ? "FAILED" : "passed", sFailures,
		sFailures == 1 ? "" : "s");
	return sFailures ? 1 : 0;
}
