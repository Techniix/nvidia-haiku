/*
 * quasar-vk-check: does Vulkan find NVK on the NVIDIA GPU? For Quasar
 * Setup's verify (docs/QUASAR-SETUP.md, step d), where Renga has no
 * vulkaninfo (R-29). In the quasar package, beside quasar-gl-check; Setup
 * runs it as its own process, so a hung GPU cannot hang Setup.
 *
 * Asks Renga's Vulkan loader (libvulkan.so.1, loaded at run time) for its
 * physical devices and prints one line for each:
 *   device: <name> | vendor: 0x<id> | driver: <driverName> | api: <x.y.z>
 * then
 *   nvk: yes | no
 *
 * Exit 0 when NVK drives an NVIDIA GPU, 1 when Vulkan works but does not,
 * 2 when there is no Vulkan (no loader, no instance, no device), 3 when the
 * watchdog (20 s) fires.
 *
 * Copyright 2026, Quasar contributors. MIT licence.
 */

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <dlfcn.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NVIDIA_VENDOR_ID	0x10de

static void
Watchdog(int signal)
{
	(void)signal;
	static const char message[] = "nvk: no answer within 20 s\n";
	write(STDOUT_FILENO, message, sizeof(message) - 1);
	_exit(3);
}

int
main(void)
{
	signal(SIGALRM, Watchdog);
	alarm(20);
	setvbuf(stdout, NULL, _IOLBF, 0);

	void *loader = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
	if (loader == NULL)
		loader = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
	if (loader == NULL) {
		printf("nvk: no Vulkan loader (libvulkan.so.1)\n");
		return 2;
	}
	PFN_vkGetInstanceProcAddr getInstanceProcAddr
		= (PFN_vkGetInstanceProcAddr)dlsym(loader, "vkGetInstanceProcAddr");
	if (getInstanceProcAddr == NULL) {
		printf("nvk: the Vulkan loader has no vkGetInstanceProcAddr\n");
		return 2;
	}
	PFN_vkCreateInstance createInstance = (PFN_vkCreateInstance)
		getInstanceProcAddr(NULL, "vkCreateInstance");
	if (createInstance == NULL) {
		printf("nvk: no vkCreateInstance\n");
		return 2;
	}

	VkApplicationInfo application = {
		.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.pApplicationName = "quasar-vk-check",
		.apiVersion = VK_API_VERSION_1_2,
	};
	VkInstanceCreateInfo info = {
		.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
		.pApplicationInfo = &application,
	};
	VkInstance instance;
	VkResult result = createInstance(&info, NULL, &instance);
	if (result != VK_SUCCESS) {
		printf("nvk: vkCreateInstance failed (%d)\n", (int)result);
		return 2;
	}

#define GET(type, name) \
	PFN_##name name = (PFN_##name)getInstanceProcAddr(instance, #name)
	GET(PFN_vkEnumeratePhysicalDevices, vkEnumeratePhysicalDevices);
	GET(PFN_vkGetPhysicalDeviceProperties2, vkGetPhysicalDeviceProperties2);
	GET(PFN_vkDestroyInstance, vkDestroyInstance);
#undef GET
	if (vkEnumeratePhysicalDevices == NULL
		|| vkGetPhysicalDeviceProperties2 == NULL) {
		printf("nvk: the loader lacks Vulkan 1.1 entry points\n");
		return 2;
	}

	uint32_t count = 0;
	vkEnumeratePhysicalDevices(instance, &count, NULL);
	if (count == 0) {
		printf("nvk: Vulkan finds no device\n");
		if (vkDestroyInstance != NULL)
			vkDestroyInstance(instance, NULL);
		return 2;
	}
	VkPhysicalDevice *devices = calloc(count, sizeof(*devices));
	if (devices == NULL)
		return 2;
	vkEnumeratePhysicalDevices(instance, &count, devices);

	int nvk = 0;
	for (uint32_t i = 0; i < count; i++) {
		VkPhysicalDeviceDriverProperties driver = {
			.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
		};
		VkPhysicalDeviceProperties2 properties = {
			.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
			.pNext = &driver,
		};
		vkGetPhysicalDeviceProperties2(devices[i], &properties);
		uint32_t api = properties.properties.apiVersion;
		printf("device: %s | vendor: 0x%04x | driver: %s | api: %u.%u.%u\n",
			properties.properties.deviceName,
			properties.properties.vendorID,
			driver.driverName[0] != '\0' ? driver.driverName : "?",
			VK_API_VERSION_MAJOR(api), VK_API_VERSION_MINOR(api),
			VK_API_VERSION_PATCH(api));
		if (properties.properties.vendorID == NVIDIA_VENDOR_ID
			&& driver.driverID == VK_DRIVER_ID_MESA_NVK)
			nvk = 1;
	}
	free(devices);
	if (vkDestroyInstance != NULL)
		vkDestroyInstance(instance, NULL);

	printf("nvk: %s\n", nvk ? "yes" : "no");
	return nvk ? 0 : 1;
}
