/*
 * vk-external-share: device memory and a semaphore shared between two
 * processes through opaque file descriptors (VK_KHR_external_memory_fd,
 * VK_KHR_external_semaphore_fd), as browsers, compositors and Wine share
 * them. NVK on RM exports an RM object on an nvidiactl descriptor, not a
 * dma-buf.
 *
 * The parent allocates host-visible memory, writes a pattern, exports the
 * memory and a binary semaphore, and runs itself again as the child with
 * the descriptors (fork + exec, so the child's Vulkan state is fresh). The
 * child imports both on the same GPU, checks the pattern, writes a reply
 * into the second half and signals the semaphore from its queue. The
 * parent then waits for the semaphore on its own queue and checks the
 * reply.
 *
 * Without VK_KHR_external_semaphore_fd only the memory is shared, and the
 * result says "PASS (memory only)".
 *
 * Exit status: 0 pass, 1 failure, 2 hang (watchdog), 3 external memory
 * descriptors are not offered.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#define _DEFAULT_SOURCE
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <vulkan/vulkan.h>

#define SIZE (1024 * 1024)
#define HALF (SIZE / 2)

static const char *sRole = "parent";

static void
fail(const char *what, VkResult result)
{
	fprintf(stderr, "FAIL (%s): %s (VkResult %d)\n", sRole, what, (int)result);
	exit(1);
}

#define CHECK(call) do { VkResult r_ = (call); \
	if (r_ != VK_SUCCESS) fail(#call, r_); } while (0)

static void
watchdog(int sig)
{
	(void)sig;
	static const char msg[] = "FAIL: no progress for 30 s (hang)\n";
	ssize_t ignored = write(2, msg, sizeof(msg) - 1);
	(void)ignored;
	_exit(2);
}

static uint32_t
pattern(uint32_t i, uint32_t seed)
{
	uint32_t x = i * 2654435761u + seed;
	return x ^ (x >> 13);
}

struct context {
	bool semaphores;	/* VK_KHR_external_semaphore_fd offered */
	VkInstance instance;
	VkPhysicalDevice phys;
	VkDevice dev;
	VkQueue queue;
	PFN_vkGetMemoryFdKHR getMemoryFd;
	PFN_vkGetSemaphoreFdKHR getSemaphoreFd;
	PFN_vkImportSemaphoreFdKHR importSemaphoreFd;
};

/* The first device, or the one whose deviceUUID is uuid. Returns 3 if
 * the device lacks what the test needs. */
static int
open_device(struct context *c, const uint8_t *uuid)
{
	VkApplicationInfo app = {
		.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.pApplicationName = "vk-external-share",
		.apiVersion = VK_API_VERSION_1_1,
	};
	VkInstanceCreateInfo instInfo = {
		.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
		.pApplicationInfo = &app,
	};
	CHECK(vkCreateInstance(&instInfo, NULL, &c->instance));

	VkPhysicalDevice phys[8];
	uint32_t count = 8;
	VkResult r = vkEnumeratePhysicalDevices(c->instance, &count, phys);
	if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || count == 0)
		fail("vkEnumeratePhysicalDevices", r);
	c->phys = VK_NULL_HANDLE;
	for (uint32_t i = 0; i < count; i++) {
		VkPhysicalDeviceIDProperties id = {
			.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES,
		};
		VkPhysicalDeviceProperties2 props = {
			.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
			.pNext = &id,
		};
		vkGetPhysicalDeviceProperties2(phys[i], &props);
		if (uuid == NULL || memcmp(id.deviceUUID, uuid, VK_UUID_SIZE) == 0) {
			c->phys = phys[i];
			printf("%s: device %s\n", sRole, props.properties.deviceName);
			break;
		}
	}
	if (c->phys == VK_NULL_HANDLE)
		fail("the parent's device (deviceUUID) not found", VK_SUCCESS);

	const char *exts[] = {
		VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
		VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,
	};
	VkExtensionProperties available[512];
	uint32_t availableCount = 512;
	vkEnumerateDeviceExtensionProperties(c->phys, NULL, &availableCount,
		available);
	bool found[2] = {false, false};
	for (size_t e = 0; e < 2; e++) {
		for (uint32_t i = 0; i < availableCount; i++)
			found[e] |= strcmp(available[i].extensionName, exts[e]) == 0;
	}
	if (!found[0]) {
		printf("SKIP: %s not offered\n", exts[0]);
		return 3;
	}
	/* Without semaphore descriptors, the memory half still runs. */
	c->semaphores = found[1];
	if (!c->semaphores)
		printf("%s: %s not offered; sharing memory only\n", sRole, exts[1]);

	VkQueueFamilyProperties families[8];
	uint32_t familyCount = 8;
	vkGetPhysicalDeviceQueueFamilyProperties(c->phys, &familyCount, families);
	uint32_t family = UINT32_MAX;
	for (uint32_t i = 0; i < familyCount; i++) {
		if (families[i].queueFlags
				& (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) {
			family = i;
			break;
		}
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
	VkDeviceCreateInfo devInfo = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.queueCreateInfoCount = 1,
		.pQueueCreateInfos = &queueInfo,
		.enabledExtensionCount = c->semaphores ? 2 : 1,
		.ppEnabledExtensionNames = exts,
	};
	CHECK(vkCreateDevice(c->phys, &devInfo, NULL, &c->dev));
	vkGetDeviceQueue(c->dev, family, 0, &c->queue);
	c->getMemoryFd = (PFN_vkGetMemoryFdKHR)
		vkGetDeviceProcAddr(c->dev, "vkGetMemoryFdKHR");
	c->getSemaphoreFd = (PFN_vkGetSemaphoreFdKHR)
		vkGetDeviceProcAddr(c->dev, "vkGetSemaphoreFdKHR");
	c->importSemaphoreFd = (PFN_vkImportSemaphoreFdKHR)
		vkGetDeviceProcAddr(c->dev, "vkImportSemaphoreFdKHR");
	if (!c->getMemoryFd || (c->semaphores
			&& (!c->getSemaphoreFd || !c->importSemaphoreFd)))
		fail("fd entry points missing", VK_SUCCESS);
	return 0;
}

/* A host-visible, coherent memory type the buffer may use. */
static uint32_t
host_type(VkPhysicalDevice phys, uint32_t allowed)
{
	VkPhysicalDeviceMemoryProperties mem;
	vkGetPhysicalDeviceMemoryProperties(phys, &mem);
	const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
		| VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	for (uint32_t i = 0; i < mem.memoryTypeCount; i++) {
		if ((allowed & (1u << i))
				&& (mem.memoryTypes[i].propertyFlags & want) == want)
			return i;
	}
	return UINT32_MAX;
}

static int
child(int memFd, int semFd, uint32_t typeIndex, uint64_t size,
	const uint8_t *uuid)
{
	sRole = "child";
	struct context c;
	int skip = open_device(&c, uuid);
	if (skip != 0)
		fail("the child's device lacks the extensions", VK_SUCCESS);

	VkImportMemoryFdInfoKHR import = {
		.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
		.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
		.fd = memFd,	/* owned by the driver on success */
	};
	VkMemoryAllocateInfo allocInfo = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.pNext = &import,
		.allocationSize = size,
		.memoryTypeIndex = typeIndex,
	};
	VkDeviceMemory memory;
	CHECK(vkAllocateMemory(c.dev, &allocInfo, NULL, &memory));
	uint32_t *words;
	CHECK(vkMapMemory(c.dev, memory, 0, SIZE, 0, (void **)&words));
	for (uint32_t i = 0; i < HALF / 4; i++) {
		if (words[i] != pattern(i, 1)) {
			fprintf(stderr, "FAIL (child): word %u is %#x, the parent wrote "
				"%#x\n", i, words[i], pattern(i, 1));
			exit(1);
		}
	}
	for (uint32_t i = 0; i < HALF / 4; i++)
		words[HALF / 4 + i] = pattern(i, 2);
	vkUnmapMemory(c.dev, memory);
	printf("child: read the parent's pattern, wrote the reply\n");

	VkSemaphore semaphore = VK_NULL_HANDLE;
	if (semFd < 0)
		goto done;
	if (!c.semaphores)
		fail("the parent sent a semaphore the child cannot import", VK_SUCCESS);
	VkSemaphoreCreateInfo semInfo = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
	};
	CHECK(vkCreateSemaphore(c.dev, &semInfo, NULL, &semaphore));
	VkImportSemaphoreFdInfoKHR importSem = {
		.sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
		.semaphore = semaphore,
		.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
		.fd = semFd,
	};
	CHECK(c.importSemaphoreFd(c.dev, &importSem));
	VkSubmitInfo submit = {
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
		.signalSemaphoreCount = 1,
		.pSignalSemaphores = &semaphore,
	};
	CHECK(vkQueueSubmit(c.queue, 1, &submit, VK_NULL_HANDLE));
	CHECK(vkQueueWaitIdle(c.queue));
	printf("child: signalled the shared semaphore\n");

done:
	if (semaphore != VK_NULL_HANDLE)
		vkDestroySemaphore(c.dev, semaphore, NULL);
	vkFreeMemory(c.dev, memory, NULL);
	vkDestroyDevice(c.dev, NULL);
	vkDestroyInstance(c.instance, NULL);
	return 0;
}

int
main(int argc, char **argv)
{
	signal(SIGALRM, watchdog);
	alarm(30);

	if (argc == 7 && strcmp(argv[1], "--child") == 0) {
		uint8_t uuid[VK_UUID_SIZE];
		for (unsigned i = 0; i < VK_UUID_SIZE; i++) {
			unsigned v;
			if (sscanf(argv[6] + 2 * i, "%2x", &v) != 1)
				return 1;
			uuid[i] = (uint8_t)v;
		}
		return child(atoi(argv[2]), atoi(argv[3]),
			(uint32_t)strtoul(argv[4], NULL, 10),
			strtoull(argv[5], NULL, 10), uuid);
	}

	struct context c;
	int skip = open_device(&c, NULL);
	if (skip != 0)
		return skip;

	VkPhysicalDeviceExternalBufferInfo bufferQuery = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,
		.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT
			| VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
	};
	VkExternalBufferProperties bufferProps = {
		.sType = VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES,
	};
	vkGetPhysicalDeviceExternalBufferProperties(c.phys, &bufferQuery,
		&bufferProps);
	const VkExternalMemoryFeatureFlags memNeed
		= VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT
		| VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
	if ((bufferProps.externalMemoryProperties.externalMemoryFeatures
			& memNeed) != memNeed) {
		printf("SKIP: opaque-fd buffer memory not exportable and importable "
			"(features %#x)\n",
			bufferProps.externalMemoryProperties.externalMemoryFeatures);
		return 3;
	}
	bool shareSemaphore = c.semaphores;
	VkPhysicalDeviceExternalSemaphoreInfo semQuery = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
		.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
	};
	VkExternalSemaphoreProperties semProps = {
		.sType = VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES,
	};
	const VkExternalSemaphoreFeatureFlags semNeed
		= VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT
		| VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT;
	if (shareSemaphore) {
		vkGetPhysicalDeviceExternalSemaphoreProperties(c.phys, &semQuery,
			&semProps);
		if ((semProps.externalSemaphoreFeatures & semNeed) != semNeed) {
			printf("parent: opaque-fd semaphores not exportable and "
				"importable (features %#x); sharing memory only\n",
				semProps.externalSemaphoreFeatures);
			shareSemaphore = false;
		}
	}

	/* A buffer, only to find the memory types external memory may use. */
	VkExternalMemoryBufferCreateInfo externalBuffer = {
		.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
		.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
	};
	VkBufferCreateInfo bufferInfo = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.pNext = &externalBuffer,
		.size = SIZE,
		.usage = bufferQuery.usage,
	};
	VkBuffer buffer;
	CHECK(vkCreateBuffer(c.dev, &bufferInfo, NULL, &buffer));
	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements(c.dev, buffer, &req);
	uint32_t typeIndex = host_type(c.phys, req.memoryTypeBits);
	if (typeIndex == UINT32_MAX) {
		printf("SKIP: no host-visible memory type for external buffers\n");
		return 3;
	}

	VkExportMemoryAllocateInfo exportInfo = {
		.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
		.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
	};
	VkMemoryAllocateInfo allocInfo = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.pNext = &exportInfo,
		.allocationSize = req.size,
		.memoryTypeIndex = typeIndex,
	};
	VkDeviceMemory memory;
	CHECK(vkAllocateMemory(c.dev, &allocInfo, NULL, &memory));
	CHECK(vkBindBufferMemory(c.dev, buffer, memory, 0));
	uint32_t *words;
	CHECK(vkMapMemory(c.dev, memory, 0, SIZE, 0, (void **)&words));
	for (uint32_t i = 0; i < HALF / 4; i++) {
		words[i] = pattern(i, 1);
		words[HALF / 4 + i] = 0;
	}

	VkMemoryGetFdInfoKHR getFd = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
		.memory = memory,
		.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT,
	};
	int memFd = -1;
	CHECK(c.getMemoryFd(c.dev, &getFd, &memFd));

	VkSemaphore semaphore = VK_NULL_HANDLE;
	int semFd = -1;
	if (shareSemaphore) {
		VkExportSemaphoreCreateInfo exportSem = {
			.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
			.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
		};
		VkSemaphoreCreateInfo semInfo = {
			.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
			.pNext = &exportSem,
		};
		CHECK(vkCreateSemaphore(c.dev, &semInfo, NULL, &semaphore));
		VkSemaphoreGetFdInfoKHR getSemFd = {
			.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
			.semaphore = semaphore,
			.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT,
		};
		CHECK(c.getSemaphoreFd(c.dev, &getSemFd, &semFd));
	}
	printf("parent: exported memory (fd %d, %llu bytes, type %u) and a "
		"semaphore (fd %d)\n", memFd, (unsigned long long)req.size,
		typeIndex, semFd);

	VkPhysicalDeviceIDProperties id = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES,
	};
	VkPhysicalDeviceProperties2 props = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
		.pNext = &id,
	};
	vkGetPhysicalDeviceProperties2(c.phys, &props);
	char uuid[2 * VK_UUID_SIZE + 1];
	for (unsigned i = 0; i < VK_UUID_SIZE; i++)
		snprintf(uuid + 2 * i, 3, "%02x", id.deviceUUID[i]);

	char memArg[16], semArg[16], typeArg[16], sizeArg[32];
	snprintf(memArg, sizeof(memArg), "%d", memFd);
	snprintf(semArg, sizeof(semArg), "%d", semFd);
	snprintf(typeArg, sizeof(typeArg), "%u", typeIndex);
	snprintf(sizeArg, sizeof(sizeArg), "%llu", (unsigned long long)req.size);
	fflush(stdout);
	pid_t pid = fork();
	if (pid < 0)
		fail("fork", VK_SUCCESS);
	if (pid == 0) {
		/* Drivers export descriptors with close-on-exec set; a program
		 * handing them to another one clears it (or sends them over a
		 * socket). */
		fcntl(memFd, F_SETFD, 0);
		if (semFd >= 0)
			fcntl(semFd, F_SETFD, 0);
		execl(argv[0], argv[0], "--child", memArg, semArg, typeArg, sizeArg,
			uuid, (char *)NULL);
		perror("exec");
		_exit(1);
	}
	close(memFd);
	if (semFd >= 0)
		close(semFd);
	int status = 0;
	if (waitpid(pid, &status, 0) != pid)
		fail("waitpid", VK_SUCCESS);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		fprintf(stderr, "FAIL: the child failed (status %#x)\n", status);
		return WIFEXITED(status) && WEXITSTATUS(status) == 2 ? 2 : 1;
	}

	/* The child's signal, waited for on this process's queue. */
	VkFence fence = VK_NULL_HANDLE;
	if (shareSemaphore) {
		VkFenceCreateInfo fenceInfo = {
			.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
		};
		CHECK(vkCreateFence(c.dev, &fenceInfo, NULL, &fence));
		VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		VkSubmitInfo submit = {
			.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
			.waitSemaphoreCount = 1,
			.pWaitSemaphores = &semaphore,
			.pWaitDstStageMask = &stage,
		};
		CHECK(vkQueueSubmit(c.queue, 1, &submit, fence));
		VkResult r = vkWaitForFences(c.dev, 1, &fence, VK_TRUE, 10000000000ull);
		if (r == VK_TIMEOUT) {
			fprintf(stderr, "FAIL: the child's semaphore signal never arrived\n");
			return 2;
		}
		CHECK(r);
	}

	for (uint32_t i = 0; i < HALF / 4; i++) {
		if (words[HALF / 4 + i] != pattern(i, 2)) {
			fprintf(stderr, "FAIL: reply word %u is %#x, the child wrote "
				"%#x\n", i, words[HALF / 4 + i], pattern(i, 2));
			return 1;
		}
	}
	printf("parent: the child's reply arrived%s\nPASS%s\n",
		shareSemaphore ? ", and its semaphore signal" : "",
		shareSemaphore ? "" : " (memory only)");

	if (fence != VK_NULL_HANDLE)
		vkDestroyFence(c.dev, fence, NULL);
	if (semaphore != VK_NULL_HANDLE)
		vkDestroySemaphore(c.dev, semaphore, NULL);
	vkUnmapMemory(c.dev, memory);
	vkDestroyBuffer(c.dev, buffer, NULL);
	vkFreeMemory(c.dev, memory, NULL);
	vkDestroyDevice(c.dev, NULL);
	vkDestroyInstance(c.instance, NULL);
	return 0;
}
