/*
 * vk-wayland-present: a Vulkan swapchain on a Wayland window, presented
 * many times, then recreated with oldSwapchain and presented again.
 *
 * It checks Mesa's Wayland presentation for NVK on Haiku. Mesa there is
 * built without libdrm, so GPU devices present through wl_shm (CPU images);
 * before Mesa e3ddc32d swapchain creation reached an unreachable image type.
 * It runs against any Vulkan driver; by default it uses the first GPU and
 * skips CPU devices (lavapipe) unless --allow-cpu is given.
 *
 *   vk-wayland-present [--frames N] [--allow-cpu]
 *
 * Exit status: 0 pass, 1 failure, 2 hang (watchdog), 3 no Wayland display,
 * no suitable device or no presentation support (not a failure of the
 * driver under test).
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"

#define VK_USE_PLATFORM_WAYLAND_KHR
#include <vulkan/vulkan.h>

#define WIDTH 256
#define HEIGHT 256
#define MAX_IMAGES 8

static struct wl_compositor *sCompositor;
static struct xdg_wm_base *sWmBase;
static bool sConfigured;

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

static void
wm_base_ping(void *data, struct xdg_wm_base *base, uint32_t serial)
{
	(void)data;
	xdg_wm_base_pong(base, serial);
}

static const struct xdg_wm_base_listener sWmBaseListener = {
	.ping = wm_base_ping,
};

static void
registry_global(void *data, struct wl_registry *registry, uint32_t name,
	const char *interface, uint32_t version)
{
	(void)data;
	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		sCompositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, version < 4 ? version : 4);
	} else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
		sWmBase = wl_registry_bind(registry, name, &xdg_wm_base_interface, 1);
		xdg_wm_base_add_listener(sWmBase, &sWmBaseListener, NULL);
	}
}

static void
registry_global_remove(void *data, struct wl_registry *registry,
	uint32_t name)
{
	(void)data; (void)registry; (void)name;
}

static const struct wl_registry_listener sRegistryListener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

static void
xdg_surface_configure(void *data, struct xdg_surface *surface, uint32_t serial)
{
	(void)data;
	xdg_surface_ack_configure(surface, serial);
	sConfigured = true;
}

static const struct xdg_surface_listener sXdgSurfaceListener = {
	.configure = xdg_surface_configure,
};

static void
toplevel_configure(void *data, struct xdg_toplevel *toplevel, int32_t w,
	int32_t h, struct wl_array *states)
{
	(void)data; (void)toplevel; (void)w; (void)h; (void)states;
}

static void
toplevel_close(void *data, struct xdg_toplevel *toplevel)
{
	(void)data; (void)toplevel;
}

static const struct xdg_toplevel_listener sToplevelListener = {
	.configure = toplevel_configure,
	.close = toplevel_close,
};

struct chain {
	VkSwapchainKHR swapchain;
	uint32_t count;
	VkImage images[MAX_IMAGES];
};

static void
create_chain(VkPhysicalDevice phys, VkDevice dev, VkSurfaceKHR surface,
	VkSurfaceFormatKHR format, VkSwapchainKHR old, struct chain *c)
{
	VkSurfaceCapabilitiesKHR caps;
	CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys, surface, &caps));

	uint32_t count = caps.minImageCount + 1;
	if (caps.maxImageCount != 0 && count > caps.maxImageCount)
		count = caps.maxImageCount;
	if (count > MAX_IMAGES)
		count = MAX_IMAGES;

	VkExtent2D extent = caps.currentExtent;
	if (extent.width == UINT32_MAX)
		extent = (VkExtent2D){ WIDTH, HEIGHT };

	VkSwapchainCreateInfoKHR info = {
		.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
		.surface = surface,
		.minImageCount = count,
		.imageFormat = format.format,
		.imageColorSpace = format.colorSpace,
		.imageExtent = extent,
		.imageArrayLayers = 1,
		.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT
			| VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
		.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
		.compositeAlpha = (caps.supportedCompositeAlpha
				& VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
			? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
			: VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
		/* FIFO is the one mode every implementation supports, and the
		 * one that waits on the compositor's frame callbacks. */
		.presentMode = VK_PRESENT_MODE_FIFO_KHR,
		.clipped = VK_TRUE,
		.oldSwapchain = old,
	};
	CHECK(vkCreateSwapchainKHR(dev, &info, NULL, &c->swapchain));

	c->count = MAX_IMAGES;
	CHECK(vkGetSwapchainImagesKHR(dev, c->swapchain, &c->count, c->images));
	printf("swapchain: %u images, %ux%u, format %d\n", c->count,
		extent.width, extent.height, (int)format.format);
}

static void
record_clear(VkCommandBuffer cmd, VkImage image, uint32_t frame)
{
	VkCommandBufferBeginInfo begin = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
	};
	CHECK(vkBeginCommandBuffer(cmd, &begin));

	VkImageSubresourceRange range = {
		VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	VkImageMemoryBarrier toDst = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
		.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
		.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = image,
		.subresourceRange = range,
	};
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &toDst);

	float t = (float)(frame % 120) / 119.0f;
	VkClearColorValue color = { .float32 = { t, 0.25f, 1.0f - t, 1.0f } };
	vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		&color, 1, &range);

	VkImageMemoryBarrier toPresent = toDst;
	toPresent.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	toPresent.dstAccessMask = 0;
	toPresent.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
	toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
		VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1,
		&toPresent);

	CHECK(vkEndCommandBuffer(cmd));
}

/* Presents `frames` frames on `c`, with one frame in flight per slot. */
static void
present_frames(VkDevice dev, VkQueue queue, VkCommandPool pool,
	struct chain *c, uint32_t frames, uint32_t *frameCounter)
{
	enum { SLOTS = 2 };
	VkCommandBuffer cmds[SLOTS];
	VkSemaphore acquired[SLOTS], rendered[MAX_IMAGES];
	VkFence done[SLOTS];

	VkCommandBufferAllocateInfo alloc = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = pool,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = SLOTS,
	};
	CHECK(vkAllocateCommandBuffers(dev, &alloc, cmds));

	VkSemaphoreCreateInfo semInfo = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
	VkFenceCreateInfo fenceInfo = {
		.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
		.flags = VK_FENCE_CREATE_SIGNALED_BIT,
	};
	for (int i = 0; i < SLOTS; i++) {
		CHECK(vkCreateSemaphore(dev, &semInfo, NULL, &acquired[i]));
		CHECK(vkCreateFence(dev, &fenceInfo, NULL, &done[i]));
	}
	/* One render semaphore per image: a present's wait on it may still be
	 * pending when the slot comes round again. */
	for (uint32_t i = 0; i < c->count; i++)
		CHECK(vkCreateSemaphore(dev, &semInfo, NULL, &rendered[i]));

	for (uint32_t f = 0; f < frames; f++) {
		alarm(30);
		uint32_t s = f % SLOTS;
		CHECK(vkWaitForFences(dev, 1, &done[s], VK_TRUE, UINT64_MAX));
		CHECK(vkResetFences(dev, 1, &done[s]));

		uint32_t index;
		VkResult r = vkAcquireNextImageKHR(dev, c->swapchain, UINT64_MAX,
			acquired[s], VK_NULL_HANDLE, &index);
		if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR)
			fail("vkAcquireNextImageKHR", r);

		CHECK(vkResetCommandBuffer(cmds[s], 0));
		record_clear(cmds[s], c->images[index], (*frameCounter)++);

		VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		VkSubmitInfo submit = {
			.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
			.waitSemaphoreCount = 1,
			.pWaitSemaphores = &acquired[s],
			.pWaitDstStageMask = &stage,
			.commandBufferCount = 1,
			.pCommandBuffers = &cmds[s],
			.signalSemaphoreCount = 1,
			.pSignalSemaphores = &rendered[index],
		};
		CHECK(vkQueueSubmit(queue, 1, &submit, done[s]));

		VkPresentInfoKHR present = {
			.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
			.waitSemaphoreCount = 1,
			.pWaitSemaphores = &rendered[index],
			.swapchainCount = 1,
			.pSwapchains = &c->swapchain,
			.pImageIndices = &index,
		};
		r = vkQueuePresentKHR(queue, &present);
		if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR)
			fail("vkQueuePresentKHR", r);
	}
	alarm(30);
	CHECK(vkDeviceWaitIdle(dev));
	alarm(0);

	for (int i = 0; i < SLOTS; i++) {
		vkDestroySemaphore(dev, acquired[i], NULL);
		vkDestroyFence(dev, done[i], NULL);
	}
	for (uint32_t i = 0; i < c->count; i++)
		vkDestroySemaphore(dev, rendered[i], NULL);
	vkFreeCommandBuffers(dev, pool, SLOTS, cmds);
}

int
main(int argc, char **argv)
{
	uint32_t frames = 300;
	bool allowCpu = false;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc)
			frames = (uint32_t)strtoul(argv[++i], NULL, 0);
		else if (strcmp(argv[i], "--allow-cpu") == 0)
			allowCpu = true;
		else {
			fprintf(stderr,
				"usage: %s [--frames N] [--allow-cpu]\n", argv[0]);
			return 1;
		}
	}
	signal(SIGALRM, watchdog);
	setvbuf(stdout, NULL, _IOLBF, 0);

	struct wl_display *display = wl_display_connect(NULL);
	if (display == NULL) {
		printf("SKIP: no Wayland display (%s)\n", strerror(errno));
		return 3;
	}
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &sRegistryListener, NULL);
	wl_display_roundtrip(display);
	if (sCompositor == NULL || sWmBase == NULL) {
		printf("SKIP: the compositor has no wl_compositor or xdg_wm_base\n");
		return 3;
	}

	struct wl_surface *wlSurface = wl_compositor_create_surface(sCompositor);
	struct xdg_surface *xdgSurface
		= xdg_wm_base_get_xdg_surface(sWmBase, wlSurface);
	xdg_surface_add_listener(xdgSurface, &sXdgSurfaceListener, NULL);
	struct xdg_toplevel *toplevel = xdg_surface_get_toplevel(xdgSurface);
	xdg_toplevel_add_listener(toplevel, &sToplevelListener, NULL);
	xdg_toplevel_set_title(toplevel, "vk-wayland-present");
	wl_surface_commit(wlSurface);
	alarm(30);
	while (!sConfigured) {
		if (wl_display_dispatch(display) < 0) {
			fprintf(stderr, "FAIL: Wayland connection lost\n");
			return 1;
		}
	}
	alarm(0);

	const char *instanceExts[] = {
		VK_KHR_SURFACE_EXTENSION_NAME,
		VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME,
	};
	VkApplicationInfo app = {
		.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.pApplicationName = "vk-wayland-present",
		.apiVersion = VK_API_VERSION_1_1,
	};
	VkInstanceCreateInfo instInfo = {
		.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
		.pApplicationInfo = &app,
		.enabledExtensionCount = 2,
		.ppEnabledExtensionNames = instanceExts,
	};
	VkInstance instance;
	VkResult r = vkCreateInstance(&instInfo, NULL, &instance);
	if (r == VK_ERROR_EXTENSION_NOT_PRESENT
		|| r == VK_ERROR_INCOMPATIBLE_DRIVER) {
		printf("SKIP: no Vulkan driver with VK_KHR_wayland_surface (%d)\n",
			(int)r);
		return 3;
	}
	CHECK(r);

	VkPhysicalDevice physList[8];
	uint32_t physCount = 8;
	r = vkEnumeratePhysicalDevices(instance, &physCount, physList);
	if (r != VK_SUCCESS && r != VK_INCOMPLETE)
		fail("vkEnumeratePhysicalDevices", r);

	VkPhysicalDevice phys = VK_NULL_HANDLE;
	uint32_t family = 0;
	for (uint32_t i = 0; i < physCount && phys == VK_NULL_HANDLE; i++) {
		VkPhysicalDeviceProperties props;
		vkGetPhysicalDeviceProperties(physList[i], &props);
		if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU && !allowCpu)
			continue;
		VkQueueFamilyProperties families[8];
		uint32_t familyCount = 8;
		vkGetPhysicalDeviceQueueFamilyProperties(physList[i], &familyCount,
			families);
		for (uint32_t q = 0; q < familyCount; q++) {
			if ((families[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0)
				continue;
			if (!vkGetPhysicalDeviceWaylandPresentationSupportKHR(
					physList[i], q, display))
				continue;
			phys = physList[i];
			family = q;
			printf("device: %s, queue family %u\n", props.deviceName, q);
			break;
		}
	}
	if (phys == VK_NULL_HANDLE) {
		printf("SKIP: no %sdevice presents to this Wayland display\n",
			allowCpu ? "" : "GPU ");
		return 3;
	}

	VkWaylandSurfaceCreateInfoKHR surfInfo = {
		.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
		.display = display,
		.surface = wlSurface,
	};
	VkSurfaceKHR surface;
	CHECK(vkCreateWaylandSurfaceKHR(instance, &surfInfo, NULL, &surface));

	VkBool32 supported = VK_FALSE;
	CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(phys, family, surface,
		&supported));
	if (!supported)
		fail("vkGetPhysicalDeviceSurfaceSupportKHR said no after "
			"vkGetPhysicalDeviceWaylandPresentationSupportKHR said yes",
			VK_SUCCESS);

	VkSurfaceFormatKHR formats[32];
	uint32_t formatCount = 32;
	r = vkGetPhysicalDeviceSurfaceFormatsKHR(phys, surface, &formatCount,
		formats);
	if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || formatCount == 0)
		fail("vkGetPhysicalDeviceSurfaceFormatsKHR", r);
	VkSurfaceFormatKHR format = formats[0];
	for (uint32_t i = 0; i < formatCount; i++) {
		if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM) {
			format = formats[i];
			break;
		}
	}

	float priority = 1.0f;
	VkDeviceQueueCreateInfo queueInfo = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = family,
		.queueCount = 1,
		.pQueuePriorities = &priority,
	};
	const char *deviceExts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
	VkDeviceCreateInfo devInfo = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.queueCreateInfoCount = 1,
		.pQueueCreateInfos = &queueInfo,
		.enabledExtensionCount = 1,
		.ppEnabledExtensionNames = deviceExts,
	};
	VkDevice dev;
	CHECK(vkCreateDevice(phys, &devInfo, NULL, &dev));
	VkQueue queue;
	vkGetDeviceQueue(dev, family, 0, &queue);

	VkCommandPoolCreateInfo poolInfo = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		.queueFamilyIndex = family,
	};
	VkCommandPool pool;
	CHECK(vkCreateCommandPool(dev, &poolInfo, NULL, &pool));

	uint32_t frameCounter = 0;
	struct chain first, second;
	create_chain(phys, dev, surface, format, VK_NULL_HANDLE, &first);
	present_frames(dev, queue, pool, &first, frames, &frameCounter);
	printf("presented %u frames\n", frames);

	/* Recreate with oldSwapchain, as on a resize. */
	create_chain(phys, dev, surface, format, first.swapchain, &second);
	vkDestroySwapchainKHR(dev, first.swapchain, NULL);
	present_frames(dev, queue, pool, &second, frames / 2, &frameCounter);
	printf("presented %u frames on the recreated swapchain\n", frames / 2);

	vkDestroySwapchainKHR(dev, second.swapchain, NULL);
	vkDestroyCommandPool(dev, pool, NULL);
	vkDestroyDevice(dev, NULL);
	vkDestroySurfaceKHR(instance, surface, NULL);
	vkDestroyInstance(instance, NULL);

	xdg_toplevel_destroy(toplevel);
	xdg_surface_destroy(xdgSurface);
	wl_surface_destroy(wlSurface);
	wl_display_disconnect(display);

	printf("PASS\n");
	return 0;
}
