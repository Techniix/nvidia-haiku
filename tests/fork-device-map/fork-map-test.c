/*
 * fork-map-test: does a program's write to device memory still reach the
 * device after the program called fork()? (HANDOVER-LOCAL known problem
 * 2a: vk-external-share hung the RTX 5070 because it did not.)
 *
 * The test driver (fork_map.c) maps a physical page as nvidia_gsp maps GPU
 * memory. For each way of mapping it, the program writes a value, forks a
 * child that exits at once (as vk-external-share's child execs), writes a
 * second value, and asks the driver what the physical page holds.
 *
 *   without B_SHARED_AREA  nvidia_gsp before 3204db68b9
 *   with B_SHARED_AREA     nvidia_gsp from 3204db68b9
 *
 *   fork-map-test shared   one fork with the shared mapping
 *   fork-map-test plain    one fork with the unshared mapping, then exit:
 *                          on Renga e5060875 the exit panics the kernel
 *                          (tests/fork-device-map/run.sh runs it last)
 *
 * A second argument, "spawn", starts /bin/true with posix_spawn() and one
 * file action instead of calling fork(), as OBS starts obs-ffmpeg-mux
 * (libobs/util/pipe-posix.c). Renga's libroot takes vfork(), which is
 * _kern_fork(), whenever there is a file action or an attribute, so the
 * mapping goes through the same copy (HANDOVER known problem 1, R-30).
 *
 * Exit: 0 writes after fork() reach the page, 1 they do not, 2 setup
 * failed.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <fcntl.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "fork_map.h"

static int sFd;
static int sSpawn;
extern char **environ;

static uint32_t
physical_value(void)
{
	uint32_t value = 0;
	if (ioctl(sFd, FORK_MAP_READ, &value, sizeof(value)) != 0)
		return 0xdeadbeef;
	return value;
}

/* True when the write after fork() reached the physical page. */
static int
after_fork_reaches(unsigned op, const char *what)
{
	volatile uint32_t *map = NULL;
	if (ioctl(sFd, FORK_MAP_CLEAR, NULL, 0) != 0
			|| ioctl(sFd, op, &map, sizeof(map)) != 0 || map == NULL) {
		printf("%s: could not map the page\n", what);
		return -1;
	}
	map[0] = 0x1111;
	uint32_t before = physical_value();
	pid_t pid;
	if (sSpawn) {
		/* One file action, as OBS gives its pipe ends: libroot then forks. */
		posix_spawn_file_actions_t actions;
		posix_spawn_file_actions_init(&actions);
		posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
		char *args[] = { (char *)"true", NULL };
		int error = posix_spawn(&pid, "/bin/true", &actions, NULL, args,
			environ);
		posix_spawn_file_actions_destroy(&actions);
		if (error != 0) {
			printf("%s: posix_spawn() failed: %s\n", what, strerror(error));
			return -1;
		}
	} else {
		pid = fork();
		if (pid == 0)
			_exit(0);
	}
	int status;
	waitpid(pid, &status, 0);
	physical_value();	/* a syslog line: the child's exit went through */
	map[0] = 0x2222;
	uint32_t after = physical_value();
	printf("%s: before the child the page holds %#x (wrote 0x1111); after"
		" it, %#x (wrote 0x2222; the program reads %#x)\n", what,
		before, after, map[0]);
	return before == 0x1111 && after == 0x2222;
}

int
main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	int shared;
	if (argc == 3 && strcmp(argv[2], "spawn") == 0)
		sSpawn = 1;
	else if (argc == 3 && strcmp(argv[2], "fork") != 0)
		argc = 0;
	if ((argc == 2 || argc == 3) && strcmp(argv[1], "shared") == 0)
		shared = 1;
	else if ((argc == 2 || argc == 3) && strcmp(argv[1], "plain") == 0)
		shared = 0;
	else {
		fprintf(stderr, "usage: %s shared|plain [fork|spawn]\n", argv[0]);
		return 2;
	}
	sFd = open(FORK_MAP_DEVICE, O_RDWR);
	if (sFd < 0) {
		perror(FORK_MAP_DEVICE);
		return 2;
	}
	const char *what = shared
		? (sSpawn ? "with B_SHARED_AREA, posix_spawn()" : "with B_SHARED_AREA")
		: (sSpawn ? "without B_SHARED_AREA, posix_spawn()"
			: "without B_SHARED_AREA");
	int reaches = after_fork_reaches(shared ? FORK_MAP_MAP_SHARED : FORK_MAP_MAP,
		what);
	if (reaches < 0)
		return 2;
	printf("%s, writes after the child %s the device\n", what,
		reaches ? "still reach" : "NO LONGER reach");
	printf("exiting\n");
	return reaches ? 0 : 1;
}
