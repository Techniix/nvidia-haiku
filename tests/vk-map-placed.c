/*
 * vk-map-placed: VK_EXT_map_memory_placed on every host-visible memory type.
 *
 * For each type: reserve an address range, map a buffer's memory at it
 * (VK_MEMORY_MAP_PLACED_BIT_EXT), write a pattern there, let the GPU copy the
 * buffer into a second one and read the copy back; unmap with
 * VK_MEMORY_UNMAP_RESERVE_BIT_EXT, check that the range is still reserved
 * (nothing else is mapped into it), and place it again, 20 times. This is
 * how Wine's WoW64 maps GPU memory below 4 GiB for 32-bit programs.
 *
 * Exit status: 0 pass, 1 failure, 2 hang (watchdog), 3 the extension or
 * its features are not offered.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#define _DEFAULT_SOURCE /* mincore() and MAP_ANONYMOUS with -std=c11 on Linux */
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifdef __HAIKU__
#include <OS.h>
#endif

#include <vulkan/vulkan.h>

#define SIZE (256 * 1024)
#define ROUNDS 20

static void
fail(const char *what, VkResult result)
{
	fprintf(stderr, "FAIL: %s (VkResult %d)\n", what, (int)result);
	exit(1);
}

#define CHECK(call) do { VkResult r_ = (call); \
	if (r_ != VK_SUCCESS) fail(#call, r_); } while (0)

static void
watchdog(int sig)
{
	(void)sig;
	static const char msg[] = "FAIL: no progress for 30 s (hang)\n";
	write(2, msg, sizeof(msg) - 1);
	_exit(2);
}

/* True if [address, +size) is still a reservation: mapped, so that the
 * allocator will not hand it out, and inaccessible. */
static bool
is_reserved(void *address, size_t size)
{
#ifdef __HAIKU__
	area_id area = area_for(address);
	if (area < 0)
		return false;
	area_info info;
	if (get_area_info(area, &info) != B_OK)
		return false;
	return (uint8_t *)info.address <= (uint8_t *)address
		&& (uint8_t *)info.address + info.size >= (uint8_t *)address + size
		&& (info.protection & (B_READ_AREA | B_WRITE_AREA)) == 0;
#else
	/* mincore() fails with ENOMEM on unmapped pages. */
	unsigned char vec[SIZE / 4096 + 1];
	return mincore(address, size, vec) == 0;
#endif
}

int
main(void)
{
	signal(SIGALRM, watchdog);
	setvbuf(stdout, NULL, _IOLBF, 0);

	VkApplicationInfo app = {
		.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.pApplicationName = "vk-map-placed",
		.apiVersion = VK_API_VERSION_1_1,
	};
	VkInstanceCreateInfo instInfo = {
		.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
		.pApplicationInfo = &app,
	};
	VkInstance instance;
	CHECK(vkCreateInstance(&instInfo, NULL, &instance));

	VkPhysicalDevice phys;
	uint32_t physCount = 1;
	VkResult r = vkEnumeratePhysicalDevices(instance, &physCount, &phys);
	if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || physCount == 0)
		fail("vkEnumeratePhysicalDevices", r);

	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(phys, &props);
	printf("device: %s\n", props.deviceName);

	VkPhysicalDeviceMapMemoryPlacedFeaturesEXT placedFeatures = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT,
	};
	VkPhysicalDeviceFeatures2 features = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
		.pNext = &placedFeatures,
	};
	vkGetPhysicalDeviceFeatures2(phys, &features);
	if (!placedFeatures.memoryMapPlaced || !placedFeatures.memoryUnmapReserve) {
		printf("SKIP: VK_EXT_map_memory_placed not offered "
			"(memoryMapPlaced %u, memoryUnmapReserve %u)\n",
			placedFeatures.memoryMapPlaced,
			placedFeatures.memoryUnmapReserve);
		return 3;
	}

	VkPhysicalDeviceMapMemoryPlacedPropertiesEXT placedProps = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_PROPERTIES_EXT,
	};
	VkPhysicalDeviceProperties2 props2 = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
		.pNext = &placedProps,
	};
	vkGetPhysicalDeviceProperties2(phys, &props2);
	size_t align = placedProps.minPlacedMemoryMapAlignment;
	printf("minPlacedMemoryMapAlignment: %zu\n", align);
	if (align == 0 || (align & (align - 1)) != 0)
		fail("minPlacedMemoryMapAlignment is not a power of two", VK_SUCCESS);

	VkQueueFamilyProperties families[8];
	uint32_t familyCount = 8;
	vkGetPhysicalDeviceQueueFamilyProperties(phys, &familyCount, families);
	uint32_t family = UINT32_MAX;
	for (uint32_t i = 0; i < familyCount; i++) {
		if (families[i].queueFlags
				& (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT
					| VK_QUEUE_TRANSFER_BIT)) {
			family = i;
			break;
		}
	}
	if (family == UINT32_MAX)
		fail("no queue family can copy", VK_SUCCESS);

	float priority = 1.0f;
	VkDeviceQueueCreateInfo queueInfo = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = family,
		.queueCount = 1,
		.pQueuePriorities = &priority,
	};
	const char *exts[] = {
		VK_KHR_MAP_MEMORY_2_EXTENSION_NAME,
		VK_EXT_MAP_MEMORY_PLACED_EXTENSION_NAME,
	};
	VkPhysicalDeviceMapMemoryPlacedFeaturesEXT enable = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT,
		.memoryMapPlaced = VK_TRUE,
		.memoryUnmapReserve = VK_TRUE,
	};
	VkDeviceCreateInfo devInfo = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.pNext = &enable,
		.queueCreateInfoCount = 1,
		.pQueueCreateInfos = &queueInfo,
		.enabledExtensionCount = 2,
		.ppEnabledExtensionNames = exts,
	};
	VkDevice dev;
	CHECK(vkCreateDevice(phys, &devInfo, NULL, &dev));
	VkQueue queue;
	vkGetDeviceQueue(dev, family, 0, &queue);

	PFN_vkMapMemory2KHR mapMemory2 = (PFN_vkMapMemory2KHR)
		vkGetDeviceProcAddr(dev, "vkMapMemory2KHR");
	PFN_vkUnmapMemory2KHR unmapMemory2 = (PFN_vkUnmapMemory2KHR)
		vkGetDeviceProcAddr(dev, "vkUnmapMemory2KHR");
	if (mapMemory2 == NULL || unmapMemory2 == NULL)
		fail("vkMapMemory2KHR or vkUnmapMemory2KHR missing", VK_SUCCESS);

	VkCommandPoolCreateInfo poolInfo = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		.queueFamilyIndex = family,
	};
	VkCommandPool pool;
	CHECK(vkCreateCommandPool(dev, &poolInfo, NULL, &pool));
	VkCommandBufferAllocateInfo cmdInfo = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = pool,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = 1,
	};
	VkCommandBuffer cmd;
	CHECK(vkAllocateCommandBuffers(dev, &cmdInfo, &cmd));
	VkFenceCreateInfo fenceInfo = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkFence fence;
	CHECK(vkCreateFence(dev, &fenceInfo, NULL, &fence));

	VkPhysicalDeviceMemoryProperties memProps;
	vkGetPhysicalDeviceMemoryProperties(phys, &memProps);

	VkBufferCreateInfo bufInfo = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = SIZE,
		.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT
			| VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
	};

	int tested = 0;
	for (uint32_t type = 0; type < memProps.memoryTypeCount; type++) {
		VkMemoryPropertyFlags flags = memProps.memoryTypes[type].propertyFlags;
		const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
			| VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
		if ((flags & want) != want)
			continue;

		VkBuffer src, dst;
		CHECK(vkCreateBuffer(dev, &bufInfo, NULL, &src));
		CHECK(vkCreateBuffer(dev, &bufInfo, NULL, &dst));
		VkMemoryRequirements req;
		vkGetBufferMemoryRequirements(dev, src, &req);
		if ((req.memoryTypeBits & (1u << type)) == 0) {
			vkDestroyBuffer(dev, src, NULL);
			vkDestroyBuffer(dev, dst, NULL);
			continue;
		}

		VkMemoryAllocateInfo allocInfo = {
			.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
			.allocationSize = req.size,
			.memoryTypeIndex = type,
		};
		VkDeviceMemory srcMem, dstMem;
		CHECK(vkAllocateMemory(dev, &allocInfo, NULL, &srcMem));
		CHECK(vkAllocateMemory(dev, &allocInfo, NULL, &dstMem));
		CHECK(vkBindBufferMemory(dev, src, srcMem, 0));
		CHECK(vkBindBufferMemory(dev, dst, dstMem, 0));

		size_t span = (req.size + align - 1) & ~(align - 1);
		/* Over-reserve so that an aligned span fits, then keep only it. */
		uint8_t *raw = mmap(NULL, span + align, PROT_NONE,
			MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
		if (raw == MAP_FAILED)
			fail("mmap reservation", VK_SUCCESS);
		uint8_t *place = (uint8_t *)(((uintptr_t)raw + align - 1)
			& ~(uintptr_t)(align - 1));
		if (place > raw)
			munmap(raw, place - raw);
		if (raw + span + align > place + span)
			munmap(place + span, raw + span + align - (place + span));

		printf("memory type %u (flags 0x%x): %zu bytes placed at %p\n",
			type, (unsigned)flags, span, (void *)place);

		for (int round = 0; round < ROUNDS; round++) {
			alarm(30);
			VkMemoryMapPlacedInfoEXT placed = {
				.sType = VK_STRUCTURE_TYPE_MEMORY_MAP_PLACED_INFO_EXT,
				.pPlacedAddress = place,
			};
			VkMemoryMapInfoKHR mapInfo = {
				.sType = VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR,
				.pNext = &placed,
				.flags = VK_MEMORY_MAP_PLACED_BIT_EXT,
				.memory = srcMem,
				.offset = 0,
				.size = VK_WHOLE_SIZE,
			};
			void *ptr = NULL;
			CHECK(mapMemory2(dev, &mapInfo, &ptr));
			if (ptr != place) {
				fprintf(stderr, "FAIL: placed map returned %p, not %p\n",
					ptr, (void *)place);
				return 1;
			}
			uint32_t *words = ptr;
			for (size_t i = 0; i < SIZE / 4; i++)
				words[i] = (uint32_t)(i * 2654435761u) ^ (uint32_t)round;

			CHECK(vkResetCommandBuffer(cmd, 0));
			VkCommandBufferBeginInfo begin = {
				.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
				.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
			};
			CHECK(vkBeginCommandBuffer(cmd, &begin));
			VkBufferCopy region = { 0, 0, SIZE };
			vkCmdCopyBuffer(cmd, src, dst, 1, &region);
			VkMemoryBarrier toHost = {
				.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
				.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
				.dstAccessMask = VK_ACCESS_HOST_READ_BIT,
			};
			vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, NULL, 0, NULL);
			CHECK(vkEndCommandBuffer(cmd));
			VkSubmitInfo submit = {
				.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
				.commandBufferCount = 1,
				.pCommandBuffers = &cmd,
			};
			CHECK(vkQueueSubmit(queue, 1, &submit, fence));
			CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX));
			CHECK(vkResetFences(dev, 1, &fence));

			void *check = NULL;
			CHECK(vkMapMemory(dev, dstMem, 0, VK_WHOLE_SIZE, 0, &check));
			const uint32_t *got = check;
			for (size_t i = 0; i < SIZE / 4; i++) {
				uint32_t want = (uint32_t)(i * 2654435761u) ^ (uint32_t)round;
				if (got[i] != want) {
					fprintf(stderr, "FAIL: type %u round %d word %zu: "
						"0x%08x, expected 0x%08x\n", type, round, i,
						got[i], want);
					return 1;
				}
			}
			vkUnmapMemory(dev, dstMem);

			VkMemoryUnmapInfoKHR unmapInfo = {
				.sType = VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO_KHR,
				.flags = VK_MEMORY_UNMAP_RESERVE_BIT_EXT,
				.memory = srcMem,
			};
			CHECK(unmapMemory2(dev, &unmapInfo));
			if (!is_reserved(place, span)) {
				fprintf(stderr, "FAIL: type %u round %d: the range is not "
					"reserved after VK_MEMORY_UNMAP_RESERVE_BIT_EXT\n",
					type, round);
				return 1;
			}
		}
		alarm(0);
		printf("memory type %u: %d placed maps, GPU copy checked\n", type,
			ROUNDS);

		munmap(place, span);
		vkDestroyBuffer(dev, src, NULL);
		vkDestroyBuffer(dev, dst, NULL);
		vkFreeMemory(dev, srcMem, NULL);
		vkFreeMemory(dev, dstMem, NULL);
		tested++;
	}

	vkDestroyFence(dev, fence, NULL);
	vkDestroyCommandPool(dev, pool, NULL);
	vkDestroyDevice(dev, NULL);
	vkDestroyInstance(instance, NULL);

	if (tested == 0)
		fail("no host-visible, host-coherent memory type for buffers",
			VK_SUCCESS);
	printf("PASS (%d memory types)\n", tested);
	return 0;
}
