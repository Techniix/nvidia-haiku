/*
 * vk-process-phases: which step of vk-external-share stops the GPU.
 *
 * On the RTX 5070 (2026-12-19) vk-external-share hung twice: after the
 * child had signalled the shared semaphore and exited, the parent's wait
 * on it never completed, though the semaphore's memory read 1; then the
 * machine froze. Two explanations fit: the parent's channel cannot see the
 * other process's signal, or the other process's exit (its RM client torn
 * down) leaves the parent's channel unscheduled. This test runs the steps
 * one at a time, each with a small GPU job (a buffer fill) and a 3 s limit,
 * and stops at the first that does not complete:
 *
 *   A  the parent alone (baseline)
 *   E  after another process used the GPU and exited, sharing nothing
 *   B  while a child that signalled a shared semaphore is still running
 *   C  the parent waits on that semaphore (the child still running)
 *   D  after that child exited
 *
 * Every line is flushed as it is printed: run it with its output on the
 * screen, as renga-test.sh does, so a freeze leaves them visible. Run it
 * with NVK_NVRM_HANG_TIMEOUT=0, so a stuck channel is only torn down when
 * the process exits: "exiting with a stuck channel" printed before a
 * freeze means the exit froze the machine.
 *
 *   vk-process-phases            the phases
 *   (--child-plain, --child-share <sem fd> <go fd> <ready fd>: its children)
 *
 * Exit status: 0 every phase completed, 1 failure, 2 a phase did not
 * complete (named in the output), 3 no semaphore descriptors offered.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#define _DEFAULT_SOURCE
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <vulkan/vulkan.h>

static const char *sRole = "parent";

static void
fail(const char *what, VkResult result)
{
	printf("FAIL (%s): %s (VkResult %d)\n", sRole, what, (int)result);
	fflush(stdout);
	exit(1);
}

#define CHECK(call) do { VkResult r_ = (call); \
	if (r_ != VK_SUCCESS) fail(#call, r_); } while (0)

struct gpu {
	VkInstance instance;
	VkPhysicalDevice phys;
	VkDevice dev;
	VkQueue queue;
	VkBuffer buffer;
	VkDeviceMemory memory;
	VkCommandPool pool;
	VkCommandBuffer cmd;
	VkFence fence;
	bool semaphores;
	PFN_vkGetSemaphoreFdKHR getSemaphoreFd;
	PFN_vkImportSemaphoreFdKHR importSemaphoreFd;
};

/* NVK's device (the run sets VK_DRIVER_FILES), a queue, and a 64 KiB
 * buffer with a fill command recorded once. */
static void
open_gpu(struct gpu *g)
{
	memset(g, 0, sizeof(*g));
	VkApplicationInfo app = {
		.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.apiVersion = VK_API_VERSION_1_1,
	};
	VkInstanceCreateInfo instInfo = {
		.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
		.pApplicationInfo = &app,
	};
	CHECK(vkCreateInstance(&instInfo, NULL, &g->instance));
	uint32_t count = 1;
	VkResult r = vkEnumeratePhysicalDevices(g->instance, &count, &g->phys);
	if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || count == 0)
		fail("no Vulkan device", r);

	VkExtensionProperties available[512];
	uint32_t availableCount = 512;
	vkEnumerateDeviceExtensionProperties(g->phys, NULL, &availableCount,
		available);
	for (uint32_t i = 0; i < availableCount; i++) {
		g->semaphores |= strcmp(available[i].extensionName,
			VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME) == 0;
	}

	VkQueueFamilyProperties families[8];
	uint32_t familyCount = 8;
	vkGetPhysicalDeviceQueueFamilyProperties(g->phys, &familyCount, families);
	uint32_t family = UINT32_MAX;
	for (uint32_t i = 0; i < familyCount && family == UINT32_MAX; i++) {
		if (families[i].queueFlags
				& (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT))
			family = i;
	}
	if (family == UINT32_MAX)
		fail("no graphics or compute queue", VK_SUCCESS);
	float priority = 1.0f;
	VkDeviceQueueCreateInfo queueInfo = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = family,
		.queueCount = 1,
		.pQueuePriorities = &priority,
	};
	const char *ext = VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME;
	VkDeviceCreateInfo devInfo = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.queueCreateInfoCount = 1,
		.pQueueCreateInfos = &queueInfo,
		.enabledExtensionCount = g->semaphores ? 1 : 0,
		.ppEnabledExtensionNames = &ext,
	};
	CHECK(vkCreateDevice(g->phys, &devInfo, NULL, &g->dev));
	vkGetDeviceQueue(g->dev, family, 0, &g->queue);
	if (g->semaphores) {
		g->getSemaphoreFd = (PFN_vkGetSemaphoreFdKHR)
			vkGetDeviceProcAddr(g->dev, "vkGetSemaphoreFdKHR");
		g->importSemaphoreFd = (PFN_vkImportSemaphoreFdKHR)
			vkGetDeviceProcAddr(g->dev, "vkImportSemaphoreFdKHR");
	}

	VkBufferCreateInfo bufInfo = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = 65536,
		.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
	};
	CHECK(vkCreateBuffer(g->dev, &bufInfo, NULL, &g->buffer));
	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements(g->dev, g->buffer, &req);
	uint32_t type = 0;
	while (type < 32 && !(req.memoryTypeBits & (1u << type)))
		type++;
	VkMemoryAllocateInfo alloc = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = req.size,
		.memoryTypeIndex = type,
	};
	CHECK(vkAllocateMemory(g->dev, &alloc, NULL, &g->memory));
	CHECK(vkBindBufferMemory(g->dev, g->buffer, g->memory, 0));

	VkCommandPoolCreateInfo poolInfo = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.queueFamilyIndex = family,
	};
	CHECK(vkCreateCommandPool(g->dev, &poolInfo, NULL, &g->pool));
	VkCommandBufferAllocateInfo cmdInfo = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = g->pool,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = 1,
	};
	CHECK(vkAllocateCommandBuffers(g->dev, &cmdInfo, &g->cmd));
	VkCommandBufferBeginInfo begin = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
	};
	CHECK(vkBeginCommandBuffer(g->cmd, &begin));
	vkCmdFillBuffer(g->cmd, g->buffer, 0, VK_WHOLE_SIZE, 0x51515151);
	CHECK(vkEndCommandBuffer(g->cmd));
	VkFenceCreateInfo fenceInfo = {
		.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
	};
	CHECK(vkCreateFence(g->dev, &fenceInfo, NULL, &g->fence));
}

static void
close_gpu(struct gpu *g)
{
	vkDestroyFence(g->dev, g->fence, NULL);
	vkDestroyCommandPool(g->dev, g->pool, NULL);
	vkDestroyBuffer(g->dev, g->buffer, NULL);
	vkFreeMemory(g->dev, g->memory, NULL);
	vkDestroyDevice(g->dev, NULL);
	vkDestroyInstance(g->instance, NULL);
}

/* The fill, optionally after a semaphore wait (and signalling one);
 * true when it completed within 3 s. */
static bool
run_job(struct gpu *g, VkSemaphore wait, VkSemaphore signal)
{
	VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
	VkSubmitInfo submit = {
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
		.waitSemaphoreCount = wait != VK_NULL_HANDLE ? 1 : 0,
		.pWaitSemaphores = &wait,
		.pWaitDstStageMask = &stage,
		.commandBufferCount = 1,
		.pCommandBuffers = &g->cmd,
		.signalSemaphoreCount = signal != VK_NULL_HANDLE ? 1 : 0,
		.pSignalSemaphores = &signal,
	};
	CHECK(vkResetFences(g->dev, 1, &g->fence));
	CHECK(vkQueueSubmit(g->queue, 1, &submit, g->fence));
	VkResult r = vkWaitForFences(g->dev, 1, &g->fence, VK_TRUE, 3000000000ull);
	if (r == VK_TIMEOUT)
		return false;
	CHECK(r);
	return true;
}

/* A phase: its line, then the job; on a stall, the verdict and exit 2
 * without tearing the device down (the process exit does). */
static void
phase(struct gpu *g, const char *name, const char *what, VkSemaphore wait)
{
	printf("phase %s: %s ... ", name, what);
	fflush(stdout);
	if (run_job(g, wait, VK_NULL_HANDLE)) {
		printf("done\n");
		fflush(stdout);
		return;
	}
	printf("NOT DONE after 3 s\n");
	printf("RESULT: phase %s stops the GPU (%s)\n", name, what);
	printf("exiting with a stuck channel; if the machine freezes now, the "
		"exit froze it\n");
	fflush(stdout);
	exit(2);
}

static int
child_plain(void)
{
	sRole = "plain child";
	struct gpu g;
	open_gpu(&g);
	bool done = run_job(&g, VK_NULL_HANDLE, VK_NULL_HANDLE);
	printf("plain child: its own job %s; exiting\n", done ? "done" : "NOT DONE");
	fflush(stdout);
	close_gpu(&g);
	return done ? 0 : 2;
}

static int
child_share(int semFd, int goFd, int readyFd)
{
	sRole = "sharing child";
	struct gpu g;
	open_gpu(&g);
	VkSemaphoreCreateInfo semInfo = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
	};
	VkSemaphore semaphore;
	CHECK(vkCreateSemaphore(g.dev, &semInfo, NULL, &semaphore));
	VkImportSemaphoreFdInfoKHR import = {
		.sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
		.semaphore = semaphore,
		.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
		.fd = semFd,
	};
	CHECK(g.importSemaphoreFd(g.dev, &import));
	bool done = run_job(&g, VK_NULL_HANDLE, semaphore);
	printf("sharing child: signalled the shared semaphore (%s); waiting for "
		"the parent\n", done ? "done" : "NOT DONE");
	fflush(stdout);
	char c = done ? 'y' : 'n';
	if (write(readyFd, &c, 1) != 1)
		return 1;
	/* Stay alive, with the device open, until the parent says so. */
	if (read(goFd, &c, 1) != 1)
		return 1;
	vkDestroySemaphore(g.dev, semaphore, NULL);
	close_gpu(&g);
	printf("sharing child: exiting\n");
	fflush(stdout);
	return 0;
}

int
main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc == 2 && strcmp(argv[1], "--child-plain") == 0)
		return child_plain();
	if (argc == 5 && strcmp(argv[1], "--child-share") == 0)
		return child_share(atoi(argv[2]), atoi(argv[3]), atoi(argv[4]));

	struct gpu g;
	open_gpu(&g);
	if (!g.semaphores) {
		printf("SKIP: %s not offered\n", VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
		return 3;
	}
	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(g.phys, &props);
	printf("device: %s\n", props.deviceName);

	phase(&g, "A", "the parent alone", VK_NULL_HANDLE);

	pid_t pid = fork();
	if (pid < 0)
		fail("fork", VK_SUCCESS);
	if (pid == 0) {
		execl(argv[0], argv[0], "--child-plain", (char *)NULL);
		_exit(1);
	}
	int status = 0;
	if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status)
			|| WEXITSTATUS(status) != 0) {
		printf("FAIL: the plain child failed (status %#x)\n", status);
		return 1;
	}
	phase(&g, "E", "after another process used the GPU and exited", VK_NULL_HANDLE);

	VkExportSemaphoreCreateInfo exportInfo = {
		.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
		.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
	};
	VkSemaphoreCreateInfo semInfo = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
		.pNext = &exportInfo,
	};
	VkSemaphore semaphore;
	CHECK(vkCreateSemaphore(g.dev, &semInfo, NULL, &semaphore));
	VkSemaphoreGetFdInfoKHR getFd = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
		.semaphore = semaphore,
		.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
	};
	int semFd = -1;
	CHECK(g.getSemaphoreFd(g.dev, &getFd, &semFd));
	int go[2], ready[2];
	if (pipe(go) != 0 || pipe(ready) != 0)
		fail("pipe", VK_SUCCESS);
	char semArg[16], goArg[16], readyArg[16];
	snprintf(semArg, sizeof(semArg), "%d", semFd);
	snprintf(goArg, sizeof(goArg), "%d", go[0]);
	snprintf(readyArg, sizeof(readyArg), "%d", ready[1]);
	pid = fork();
	if (pid < 0)
		fail("fork", VK_SUCCESS);
	if (pid == 0) {
		fcntl(semFd, F_SETFD, 0);
		execl(argv[0], argv[0], "--child-share", semArg, goArg, readyArg,
			(char *)NULL);
		_exit(1);
	}
	close(semFd);
	close(go[0]);
	close(ready[1]);
	char c = 0;
	if (read(ready[0], &c, 1) != 1 || c != 'y') {
		printf("FAIL: the sharing child did not signal (%c)\n", c ? c : '-');
		return 1;
	}
	phase(&g, "B", "a child signalled a shared semaphore and runs on", VK_NULL_HANDLE);
	phase(&g, "C", "the parent waits on that semaphore", semaphore);

	if (write(go[1], "x", 1) != 1)
		fail("write", VK_SUCCESS);
	if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status)
			|| WEXITSTATUS(status) != 0) {
		printf("FAIL: the sharing child failed (status %#x)\n", status);
		return 1;
	}
	phase(&g, "D", "after that child exited", VK_NULL_HANDLE);

	vkDestroySemaphore(g.dev, semaphore, NULL);
	close_gpu(&g);
	printf("PASS: every phase completed\n");
	return 0;
}
