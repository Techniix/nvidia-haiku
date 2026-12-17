/*
 * SYNC_FD export and import of Vulkan semaphores and fences on NVK's RM back
 * end (Quasar R-18: the kernel's semaphore-surface fences,
 * docs/gpu-fences.md). One process, one queue, no window.
 *
 *  1. A semaphore signalled by a submit is exported as a sync_file; the
 *     descriptor becomes readable and its fence status is "signalled".
 *  2. That sync_file is imported into another semaphore; a submit waiting
 *     on it signals a fence, which must complete.
 *  3. A fence exported as a sync_file after a submit.
 *  4. A semaphore destroyed right after its export: the sync_file must
 *     still signal without an error (the kernel context outlives it).
 *
 * Exit status: 0 pass, 1 fail, 2 setup failure, 3 skipped (the driver
 * offers no SYNC_FD export, e.g. an older Quasar kernel driver).
 *
 * Build: cc -O2 -Wall -o vk-sync-fd vk-sync-fd.c -lvulkan
 */
#include <errno.h>
#include <inttypes.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#if defined(__has_include)
#if __has_include(<linux/sync_file.h>)
#include <linux/sync_file.h>
#define HAVE_SYNC_FILE_H 1
#endif
#endif
#ifndef HAVE_SYNC_FILE_H
/* Linux's layout and number, which Renga's syncobj module answers. */
struct sync_file_info {
	char		name[32];
	int32_t		status;
	uint32_t	flags;
	uint32_t	num_fences;
	uint32_t	pad;
	uint64_t	sync_fence_info;
};
#define SYNC_IOC_FILE_INFO \
	((3u << 30) | ((uint32_t)sizeof(struct sync_file_info) << 16) | ('>' << 8) | 4)
#endif

#define CHECK_VK(expr) do { \
	VkResult r_ = (expr); \
	if (r_ != VK_SUCCESS) { \
		fprintf(stderr, "setup failed: %s = %d (line %d)\n", #expr, r_, __LINE__); \
		exit(2); \
	} \
} while (0)

static const uint64_t kTimeoutNs = UINT64_C(10) * 1000000000u;

static VkDevice gDev;
static VkQueue gQueue;
static PFN_vkGetSemaphoreFdKHR pGetSemaphoreFd;
static PFN_vkImportSemaphoreFdKHR pImportSemaphoreFd;
static PFN_vkGetFenceFdKHR pGetFenceFd;
static int gFailures;

static void
fail(const char *what)
{
	printf("FAIL: %s\n", what);
	fflush(stdout);
	gFailures++;
}

/* 1 readable within timeoutMs, 0 not, -1 error. */
static int
fd_ready(int fd, int timeoutMs)
{
	struct pollfd p = { .fd = fd, .events = POLLIN };
	int r = poll(&p, 1, timeoutMs);
	if (r < 0)
		return -1;
	return r > 0 && (p.revents & POLLIN) ? 1 : 0;
}

/* The sync_file's status: 1 signalled, 0 active, < 0 an error. */
static int
fd_status(int fd)
{
	struct sync_file_info info;
	memset(&info, 0, sizeof(info));
	if (ioctl(fd, SYNC_IOC_FILE_INFO, &info, sizeof(info)) < 0)
		return -1000 - errno;
	return info.status;
}

static void
submit(VkSemaphore wait, VkSemaphore signal, VkFence fence)
{
	VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkSubmitInfo si = {
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
		.waitSemaphoreCount = wait != VK_NULL_HANDLE,
		.pWaitSemaphores = &wait,
		.pWaitDstStageMask = &stage,
		.signalSemaphoreCount = signal != VK_NULL_HANDLE,
		.pSignalSemaphores = &signal,
	};
	CHECK_VK(vkQueueSubmit(gQueue, 1, &si, fence));
}

static VkSemaphore
create_semaphore(bool exportable, bool timeline)
{
	/* Timeline semaphores cannot be SYNC_FD-exportable. */
	VkExportSemaphoreCreateInfo export = {
		.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
		.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
	};
	VkSemaphoreTypeCreateInfo type = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
		.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
	};
	VkSemaphoreCreateInfo sci = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
		.pNext = exportable ? (void *)&export : timeline ? (void *)&type : NULL,
	};
	VkSemaphore sem;
	CHECK_VK(vkCreateSemaphore(gDev, &sci, NULL, &sem));
	return sem;
}

static int
export_semaphore(VkSemaphore sem)
{
	VkSemaphoreGetFdInfoKHR gfi = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
		.semaphore = sem,
		.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
	};
	int fd = -1;
	CHECK_VK(pGetSemaphoreFd(gDev, &gfi, &fd));
	return fd;
}

static bool
wait_fence(VkFence fence, const char *what)
{
	VkResult r = vkWaitForFences(gDev, 1, &fence, VK_TRUE, kTimeoutNs);
	if (r == VK_SUCCESS)
		return true;
	printf("FAIL: %s: vkWaitForFences %d\n", what, r);
	fflush(stdout);
	gFailures++;
	return false;
}

static void
expect_signalled(int fd, const char *what)
{
	char buf[160];
	int ready = fd_ready(fd, (int)(kTimeoutNs / 1000000));
	if (ready != 1) {
		snprintf(buf, sizeof(buf), "%s: sync_file not readable (%d)", what, ready);
		fail(buf);
		return;
	}
	int status = fd_status(fd);
	if (status != 1) {
		snprintf(buf, sizeof(buf), "%s: sync_file status %d, wanted 1", what, status);
		fail(buf);
	}
}

int
main(void)
{
	VkApplicationInfo app = {
		.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.pApplicationName = "vk-sync-fd",
		.apiVersion = VK_API_VERSION_1_2,
	};
	VkInstanceCreateInfo ici = {
		.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
		.pApplicationInfo = &app,
	};
	VkInstance instance;
	CHECK_VK(vkCreateInstance(&ici, NULL, &instance));

	uint32_t count = 1;
	VkPhysicalDevice pdev;
	VkResult r = vkEnumeratePhysicalDevices(instance, &count, &pdev);
	if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || count == 0) {
		fprintf(stderr, "setup failed: no Vulkan device\n");
		return 2;
	}
	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(pdev, &props);
	printf("device: %s\n", props.deviceName);

	VkPhysicalDeviceExternalSemaphoreInfo esi = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
		.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
	};
	VkExternalSemaphoreProperties esp = {
		.sType = VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES,
	};
	vkGetPhysicalDeviceExternalSemaphoreProperties(pdev, &esi, &esp);
	VkPhysicalDeviceExternalFenceInfo efi = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_FENCE_INFO,
		.handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
	};
	VkExternalFenceProperties efp = {
		.sType = VK_STRUCTURE_TYPE_EXTERNAL_FENCE_PROPERTIES,
	};
	vkGetPhysicalDeviceExternalFenceProperties(pdev, &efi, &efp);
	const VkExternalSemaphoreFeatureFlags both =
		VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT |
		VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT;
	if ((esp.externalSemaphoreFeatures & both) != both) {
		printf("SKIP: SYNC_FD semaphores not offered (features 0x%x)\n",
		       esp.externalSemaphoreFeatures);
		return 3;
	}
	bool fenceExport = efp.externalFenceFeatures &
		VK_EXTERNAL_FENCE_FEATURE_EXPORTABLE_BIT;

	float prio = 1.0f;
	VkDeviceQueueCreateInfo qci = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = 0,
		.queueCount = 1,
		.pQueuePriorities = &prio,
	};
	const char *exts[] = {
		"VK_KHR_external_semaphore_fd",
		"VK_KHR_external_fence_fd",
	};
	VkPhysicalDeviceTimelineSemaphoreFeatures tsf = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES,
		.timelineSemaphore = VK_TRUE,
	};
	VkDeviceCreateInfo dci = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.pNext = &tsf,
		.queueCreateInfoCount = 1,
		.pQueueCreateInfos = &qci,
		.enabledExtensionCount = 2,
		.ppEnabledExtensionNames = exts,
	};
	CHECK_VK(vkCreateDevice(pdev, &dci, NULL, &gDev));
	vkGetDeviceQueue(gDev, 0, 0, &gQueue);
	pGetSemaphoreFd = (PFN_vkGetSemaphoreFdKHR)
		vkGetDeviceProcAddr(gDev, "vkGetSemaphoreFdKHR");
	pImportSemaphoreFd = (PFN_vkImportSemaphoreFdKHR)
		vkGetDeviceProcAddr(gDev, "vkImportSemaphoreFdKHR");
	pGetFenceFd = (PFN_vkGetFenceFdKHR)
		vkGetDeviceProcAddr(gDev, "vkGetFenceFdKHR");
	if (!pGetSemaphoreFd || !pImportSemaphoreFd || !pGetFenceFd) {
		fprintf(stderr, "setup failed: external fd entry points missing\n");
		return 2;
	}

	VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkFence fence;
	CHECK_VK(vkCreateFence(gDev, &fci, NULL, &fence));

	/* 1 and 2: export, then import into another semaphore. */
	for (int round = 0; round < 20; round++) {
		VkSemaphore a = create_semaphore(true, false);
		submit(VK_NULL_HANDLE, a, VK_NULL_HANDLE);
		int fd = export_semaphore(a);
		expect_signalled(fd, "export of a signalled semaphore");

		VkSemaphore b = create_semaphore(false, false);
		VkImportSemaphoreFdInfoKHR ifi = {
			.sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
			.semaphore = b,
			.flags = VK_SEMAPHORE_IMPORT_TEMPORARY_BIT,
			.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
			.fd = fd,
		};
		CHECK_VK(pImportSemaphoreFd(gDev, &ifi));  /* takes fd */
		submit(b, VK_NULL_HANDLE, fence);
		bool ok = wait_fence(fence, "GPU wait on an imported sync_file");
		CHECK_VK(vkResetFences(gDev, 1, &fence));
		vkDestroySemaphore(gDev, b, NULL);
		vkDestroySemaphore(gDev, a, NULL);
		if (!ok)
			_exit(1);  /* don't tear down a stuck device */
	}
	printf("export/import: %s\n", gFailures ? "failed" : "ok");

	/* 3: fence export. */
	if (fenceExport) {
		VkExportFenceCreateInfo efci = {
			.sType = VK_STRUCTURE_TYPE_EXPORT_FENCE_CREATE_INFO,
			.handleTypes = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
		};
		VkFenceCreateInfo xfci = {
			.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
			.pNext = &efci,
		};
		VkFence xf;
		CHECK_VK(vkCreateFence(gDev, &xfci, NULL, &xf));
		submit(VK_NULL_HANDLE, VK_NULL_HANDLE, xf);
		VkFenceGetFdInfoKHR gfi = {
			.sType = VK_STRUCTURE_TYPE_FENCE_GET_FD_INFO_KHR,
			.fence = xf,
			.handleType = VK_EXTERNAL_FENCE_HANDLE_TYPE_SYNC_FD_BIT,
		};
		int fd = -1;
		CHECK_VK(pGetFenceFd(gDev, &gfi, &fd));
		expect_signalled(fd, "fence export");
		close(fd);
		vkDestroyFence(gDev, xf, NULL);
		printf("fence export: done\n");
	} else {
		printf("fence export: not offered, skipped\n");
	}

	/* 4: the semaphore is destroyed right after its export; the sync_file
	 * must still signal without an error. */
	for (int round = 0; round < 20; round++) {
		VkSemaphore a = create_semaphore(true, false);
		submit(VK_NULL_HANDLE, a, VK_NULL_HANDLE);
		int fd = export_semaphore(a);
		vkDestroySemaphore(gDev, a, NULL);
		expect_signalled(fd, "export, semaphore destroyed at once");
		close(fd);
	}
	printf("destroy after export: done\n");

	CHECK_VK(vkQueueWaitIdle(gQueue));
	vkDestroyFence(gDev, fence, NULL);
	vkDestroyDevice(gDev, NULL);
	vkDestroyInstance(instance, NULL);

	if (gFailures != 0) {
		printf("vk-sync-fd: %d failures\n", gFailures);
		return 1;
	}
	printf("vk-sync-fd: all checks passed\n");
	return 0;
}
