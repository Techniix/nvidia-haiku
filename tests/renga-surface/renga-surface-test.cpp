/*
 * Mesa's Renga GpuSurface swapchain (mesa-nvk src/vulkan/wsi/
 * wsi_common_renga_surface.cpp) end to end, on any Vulkan driver.
 *
 *   renga-surface-test [device name part]
 *
 * Opens a 256x256 window, creates a headless swapchain with the view chained
 * (wsi_renga_swapchain_view), clears frames red, green, then blue, and
 * checks:
 *   - the swapchain is created (exit 2 when app_server has no GpuSurface:
 *     Renga images before GPU step 3a);
 *   - 30 FIFO presents complete;
 *   - vkWaitForPresentKHR returns for the last present, when the driver
 *     offers present wait;
 *   - the screen shows blue in the middle of the view;
 *   - resizing the window makes the swapchain suboptimal.
 * Exit 0 pass, 1 fail, 2 no GpuSurface here, 3 no (matching) Vulkan
 * device.
 *
 * Runs in QEMU with lavapipe (VK_ICD_FILENAMES or the device name
 * "llvmpipe") as well as on NVK.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <Application.h>
#include <Bitmap.h>
#include <Screen.h>
#include <View.h>
#include <Window.h>

#include <vulkan/vulkan.h>


/* Mesa's wsi_common_renga.h: private until the Renga surface extension. */
#define WSI_RENGA_STRUCTURE_TYPE_SWAPCHAIN_VIEW ((VkStructureType)0x52474103)
struct wsi_renga_swapchain_view {
	VkStructureType sType;
	const void *pNext;
	void *view;
};


static const uint32_t kSize = 256;
static int sFailures = 0;


static void
check(bool ok, const char *what)
{
	printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok)
		sFailures++;
}


static bool
has_extension(VkPhysicalDevice device, const char *name)
{
	uint32_t count = 0;
	vkEnumerateDeviceExtensionProperties(device, NULL, &count, NULL);
	VkExtensionProperties *list = new VkExtensionProperties[count];
	vkEnumerateDeviceExtensionProperties(device, NULL, &count, list);
	bool found = false;
	for (uint32_t i = 0; i < count && !found; i++)
		found = strcmp(list[i].extensionName, name) == 0;
	delete[] list;
	return found;
}


struct Context {
	VkInstance instance = VK_NULL_HANDLE;
	VkPhysicalDevice physical = VK_NULL_HANDLE;
	VkDevice device = VK_NULL_HANDLE;
	VkQueue queue = VK_NULL_HANDLE;
	uint32_t family = 0;
	bool presentWait = false;
	VkSurfaceKHR surface = VK_NULL_HANDLE;
	VkSwapchainKHR swapchain = VK_NULL_HANDLE;
	VkCommandPool pool = VK_NULL_HANDLE;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkFence acquired = VK_NULL_HANDLE;
	VkSemaphore rendered[8] = {};
	VkImage images[8] = {};
	uint32_t imageCount = 0;
	uint64_t presentId = 0;
};


static bool
create_device(Context &c, const char *wanted)
{
	const char *instanceExtensions[] = { "VK_KHR_surface",
		"VK_EXT_headless_surface" };
	VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
	app.apiVersion = VK_API_VERSION_1_1;
	VkInstanceCreateInfo info = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
	info.pApplicationInfo = &app;
	info.enabledExtensionCount = 2;
	info.ppEnabledExtensionNames = instanceExtensions;
	if (vkCreateInstance(&info, NULL, &c.instance) != VK_SUCCESS)
		return false;

	uint32_t count = 8;
	VkPhysicalDevice devices[8];
	// On failure (a driver that finds no GPU) count is not set.
	VkResult enumerated = vkEnumeratePhysicalDevices(c.instance, &count, devices);
	if (enumerated != VK_SUCCESS && enumerated != VK_INCOMPLETE) {
		printf("vkEnumeratePhysicalDevices: %d\n", enumerated);
		count = 0;
	}
	for (uint32_t i = 0; i < count && c.physical == VK_NULL_HANDLE; i++) {
		VkPhysicalDeviceProperties props;
		vkGetPhysicalDeviceProperties(devices[i], &props);
		if (wanted == NULL || strstr(props.deviceName, wanted) != NULL) {
			c.physical = devices[i];
			printf("device: %s\n", props.deviceName);
		}
	}
	if (c.physical == VK_NULL_HANDLE)
		return false;

	c.presentWait = has_extension(c.physical, "VK_KHR_present_id")
		&& has_extension(c.physical, "VK_KHR_present_wait");
	const char *deviceExtensions[] = { "VK_KHR_swapchain",
		"VK_KHR_present_id", "VK_KHR_present_wait" };
	VkPhysicalDevicePresentWaitFeaturesKHR waitFeatures
		= { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR };
	waitFeatures.presentWait = VK_TRUE;
	VkPhysicalDevicePresentIdFeaturesKHR idFeatures
		= { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR };
	idFeatures.presentId = VK_TRUE;
	idFeatures.pNext = &waitFeatures;

	float priority = 1.0f;
	VkDeviceQueueCreateInfo queue = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
	queue.queueFamilyIndex = 0;
	queue.queueCount = 1;
	queue.pQueuePriorities = &priority;
	VkDeviceCreateInfo deviceInfo = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
	deviceInfo.pNext = c.presentWait ? &idFeatures : NULL;
	deviceInfo.queueCreateInfoCount = 1;
	deviceInfo.pQueueCreateInfos = &queue;
	deviceInfo.enabledExtensionCount = c.presentWait ? 3 : 1;
	deviceInfo.ppEnabledExtensionNames = deviceExtensions;
	if (vkCreateDevice(c.physical, &deviceInfo, NULL, &c.device) != VK_SUCCESS)
		return false;
	vkGetDeviceQueue(c.device, 0, 0, &c.queue);

	VkCommandPoolCreateInfo poolInfo = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	vkCreateCommandPool(c.device, &poolInfo, NULL, &c.pool);
	VkCommandBufferAllocateInfo cmdInfo = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cmdInfo.commandPool = c.pool;
	cmdInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cmdInfo.commandBufferCount = 1;
	vkAllocateCommandBuffers(c.device, &cmdInfo, &c.cmd);
	VkFenceCreateInfo fenceInfo = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	vkCreateFence(c.device, &fenceInfo, NULL, &c.fence);
	vkCreateFence(c.device, &fenceInfo, NULL, &c.acquired);
	return true;
}


static VkResult
create_swapchain(Context &c, BView *view)
{
	VkHeadlessSurfaceCreateInfoEXT surfaceInfo
		= { VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT };
	auto createHeadless = (PFN_vkCreateHeadlessSurfaceEXT)
		vkGetInstanceProcAddr(c.instance, "vkCreateHeadlessSurfaceEXT");
	if (createHeadless == NULL
		|| createHeadless(c.instance, &surfaceInfo, NULL, &c.surface)
			!= VK_SUCCESS)
		return VK_ERROR_INITIALIZATION_FAILED;

	wsi_renga_swapchain_view chained = { WSI_RENGA_STRUCTURE_TYPE_SWAPCHAIN_VIEW,
		NULL, view };
	VkSwapchainCreateInfoKHR info = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
	info.pNext = &chained;
	info.surface = c.surface;
	info.minImageCount = 3;
	info.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
	info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
	info.imageExtent = { kSize, kSize };
	info.imageArrayLayers = 1;
	info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT
		| VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	info.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
	info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
	info.clipped = VK_TRUE;
	VkResult result = vkCreateSwapchainKHR(c.device, &info, NULL, &c.swapchain);
	if (result != VK_SUCCESS)
		return result;

	c.imageCount = 8;
	vkGetSwapchainImagesKHR(c.device, c.swapchain, &c.imageCount, c.images);
	VkSemaphoreCreateInfo semInfo = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
	for (uint32_t i = 0; i < c.imageCount; i++)
		vkCreateSemaphore(c.device, &semInfo, NULL, &c.rendered[i]);
	return VK_SUCCESS;
}


static void
barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from,
	VkImageLayout to)
{
	VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
	b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	b.oldLayout = from;
	b.newLayout = to;
	b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = image;
	b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
		VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}


/* One frame of `color`; the result of acquire or present, whichever is not
 * VK_SUCCESS first. */
static VkResult
frame(Context &c, const VkClearColorValue &color)
{
	uint32_t index;
	VkResult acquire = vkAcquireNextImageKHR(c.device, c.swapchain,
		1000000000ull, VK_NULL_HANDLE, c.acquired, &index);
	if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR)
		return acquire;
	vkWaitForFences(c.device, 1, &c.acquired, VK_TRUE, UINT64_MAX);
	vkResetFences(c.device, 1, &c.acquired);

	vkResetCommandBuffer(c.cmd, 0);
	VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	vkBeginCommandBuffer(c.cmd, &begin);
	barrier(c.cmd, c.images[index], VK_IMAGE_LAYOUT_UNDEFINED,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	vkCmdClearColorImage(c.cmd, c.images[index],
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
	barrier(c.cmd, c.images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
	vkEndCommandBuffer(c.cmd);

	VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	submit.commandBufferCount = 1;
	submit.pCommandBuffers = &c.cmd;
	submit.signalSemaphoreCount = 1;
	submit.pSignalSemaphores = &c.rendered[index];
	vkQueueSubmit(c.queue, 1, &submit, c.fence);

	uint64_t id = ++c.presentId;
	VkPresentIdKHR presentId = { VK_STRUCTURE_TYPE_PRESENT_ID_KHR };
	presentId.swapchainCount = 1;
	presentId.pPresentIds = &id;
	VkPresentInfoKHR present = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
	present.pNext = c.presentWait ? &presentId : NULL;
	present.waitSemaphoreCount = 1;
	present.pWaitSemaphores = &c.rendered[index];
	present.swapchainCount = 1;
	present.pSwapchains = &c.swapchain;
	present.pImageIndices = &index;
	VkResult result = vkQueuePresentKHR(c.queue, &present);

	vkWaitForFences(c.device, 1, &c.fence, VK_TRUE, UINT64_MAX);
	vkResetFences(c.device, 1, &c.fence);
	return result != VK_SUCCESS ? result : acquire;
}


/* The screen's pixel at the middle of `view`, as 0xRRGGBB. */
static uint32_t
screen_pixel(BView *view)
{
	BPoint middle(kSize / 2, kSize / 2);
	if (view->LockLooper()) {
		view->ConvertToScreen(&middle);
		view->UnlockLooper();
	}
	BBitmap *shot = NULL;
	BRect rect(middle.x, middle.y, middle.x, middle.y);
	if (BScreen().GetBitmap(&shot, false, &rect) != B_OK || shot == NULL)
		return 0xffffffff;
	const uint8 *bits = (const uint8 *)shot->Bits();	// B_RGB32: B, G, R, A
	uint32_t pixel = (bits[2] << 16) | (bits[1] << 8) | bits[0];
	delete shot;
	return pixel;
}


int
main(int argc, char **argv)
{
	BApplication app("application/x-vnd.Quasar-renga-surface-test");
	BWindow *window = new BWindow(BRect(100, 100, 100 + kSize - 1,
		100 + kSize - 1), "renga-surface-test", B_TITLED_WINDOW,
		B_NOT_ZOOMABLE | B_QUIT_ON_WINDOW_CLOSE);
	BView *view = new BView(window->Bounds(), "surface", B_FOLLOW_ALL,
		B_WILL_DRAW);
	view->SetViewColor(B_TRANSPARENT_COLOR);
	window->AddChild(view);
	window->Show();
	snooze(200000);

	Context c;
	if (!create_device(c, argc > 1 ? argv[1] : NULL)) {
		printf("no Vulkan device%s%s\n", argc > 1 ? " matching " : "",
			argc > 1 ? argv[1] : "");
		return 3;
	}

	VkResult created = create_swapchain(c, view);
	if (created == VK_ERROR_INITIALIZATION_FAILED) {
		printf("skip: no GpuSurface here (app_server before Renga GPU step "
			"3a, or Mesa built without it)\n");
		return 2;
	}
	check(created == VK_SUCCESS, "swapchain on the view");
	if (created != VK_SUCCESS)
		return 1;

	const VkClearColorValue colors[3] = {
		{ { 1.0f, 0.0f, 0.0f, 1.0f } },
		{ { 0.0f, 1.0f, 0.0f, 1.0f } },
		{ { 0.0f, 0.0f, 1.0f, 1.0f } },
	};
	bool presented = true;
	for (int i = 0; i < 30 && presented; i++) {
		VkResult result = frame(c, colors[i / 10]);
		presented = result == VK_SUCCESS;
		if (!presented)
			printf("frame %d: VkResult %d\n", i, result);
	}
	check(presented, "30 FIFO presents");

	if (c.presentWait) {
		auto waitForPresent = (PFN_vkWaitForPresentKHR)
			vkGetDeviceProcAddr(c.device, "vkWaitForPresentKHR");
		VkResult waited = waitForPresent(c.device, c.swapchain, c.presentId,
			1000000000ull);
		check(waited == VK_SUCCESS, "vkWaitForPresentKHR for the last present");
	} else {
		printf("skip: the device has no present wait\n");
	}

	snooze(100000);
	uint32_t pixel = screen_pixel(view);
	printf("screen at the view's middle: %06x\n", pixel);
	check(pixel == 0x0000ff, "the screen shows the last frame (blue)");

	if (window->Lock()) {
		window->ResizeTo(kSize + 63, kSize + 63);
		window->Unlock();
	}
	bool suboptimal = false;
	for (int i = 0; i < 60 && !suboptimal; i++) {
		VkResult result = frame(c, colors[2]);
		suboptimal = result == VK_SUBOPTIMAL_KHR;
		if (result != VK_SUCCESS && !suboptimal)
			break;
		snooze(16000);
	}
	check(suboptimal, "a resized view makes the swapchain suboptimal");

	vkDeviceWaitIdle(c.device);
	vkDestroySwapchainKHR(c.device, c.swapchain, NULL);
	for (uint32_t i = 0; i < c.imageCount; i++)
		vkDestroySemaphore(c.device, c.rendered[i], NULL);
	vkDestroyFence(c.device, c.fence, NULL);
	vkDestroyFence(c.device, c.acquired, NULL);
	vkDestroyCommandPool(c.device, c.pool, NULL);
	vkDestroySurfaceKHR(c.instance, c.surface, NULL);
	vkDestroyDevice(c.device, NULL);
	vkDestroyInstance(c.instance, NULL);
	if (window->Lock())
		window->Quit();

	printf("%s: %d failed\n", sFailures == 0 ? "PASS" : "FAIL", sFailures);
	return sFailures == 0 ? 0 : 1;
}
