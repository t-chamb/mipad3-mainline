/*
 * Android: what does the system's Vulkan loader hand out? Creates an instance through
 * libvulkan.so, lists the physical devices with their DRM node numbers (zink picks its
 * device by matching those against the render node EGL opened) and tries to create a
 * logical device on each.
 */
#include <stdio.h>
#include <string.h>
#include <vulkan/vulkan.h>

int main(void)
{
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	VkPhysicalDevice pd[8];
	VkInstance inst;
	uint32_t n = 8, i;
	VkResult r;

	r = vkCreateInstance(&ici, NULL, &inst);
	printf("vkCreateInstance: %d\n", r);
	if (r)
		return 1;
	r = vkEnumeratePhysicalDevices(inst, &n, pd);
	printf("vkEnumeratePhysicalDevices: %d, %u device(s)\n", r, n);
	for (i = 0; i < n && r >= 0; i++) {
		VkPhysicalDeviceDrmPropertiesEXT drm = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT };
		VkPhysicalDeviceProperties2 p = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &drm };
		VkExtensionProperties ext[512];
		uint32_t ne = 512, j, has_drm = 0, has_anb = 0, has_ahb = 0;
		float prio = 1.0f;
		VkDeviceQueueCreateInfo q = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio };
		VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &q };
		VkDevice dev;

		vkGetPhysicalDeviceProperties2(pd[i], &p);
		vkEnumerateDeviceExtensionProperties(pd[i], NULL, &ne, ext);
		for (j = 0; j < ne; j++) {
			has_drm |= !strcmp(ext[j].extensionName, "VK_EXT_physical_device_drm");
			has_anb |= !strcmp(ext[j].extensionName, "VK_ANDROID_native_buffer");
			has_ahb |= !strcmp(ext[j].extensionName, "VK_ANDROID_external_memory_android_hardware_buffer");
		}
		printf("%u: %s, type %d, api %u.%u.%u, %u extensions (physical_device_drm %u, native_buffer %u, AHB %u)\n",
		       i, p.properties.deviceName, p.properties.deviceType,
		       VK_VERSION_MAJOR(p.properties.apiVersion), VK_VERSION_MINOR(p.properties.apiVersion),
		       VK_VERSION_PATCH(p.properties.apiVersion), ne, has_drm, has_anb, has_ahb);
		printf("   drm: primary %d (%lld:%lld), render %d (%lld:%lld)\n",
		       drm.hasPrimary, (long long)drm.primaryMajor, (long long)drm.primaryMinor,
		       drm.hasRender, (long long)drm.renderMajor, (long long)drm.renderMinor);
		r = vkCreateDevice(pd[i], &dci, NULL, &dev);
		printf("   vkCreateDevice: %d\n", r);
		if (!r)
			vkDestroyDevice(dev, NULL);
	}
	vkDestroyInstance(inst, NULL);
	return 0;
}
