/* Lists the Vulkan device extensions the system's loader reports for the first device. */
#include <stdio.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>

int main(void)
{
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	VkPhysicalDeviceProperties props;
	VkExtensionProperties *ext;
	VkPhysicalDevice pd;
	VkInstance inst;
	uint32_t n = 1, i;

	if (vkCreateInstance(&ici, NULL, &inst) || vkEnumeratePhysicalDevices(inst, &n, &pd) < 0 || !n) {
		printf("no Vulkan device\n");
		return 1;
	}
	vkGetPhysicalDeviceProperties(pd, &props);
	printf("%s, API %u.%u.%u, driver version %u\n", props.deviceName, VK_VERSION_MAJOR(props.apiVersion),
	       VK_VERSION_MINOR(props.apiVersion), VK_VERSION_PATCH(props.apiVersion), props.driverVersion);
	vkEnumerateDeviceExtensionProperties(pd, NULL, &n, NULL);
	ext = calloc(n, sizeof(*ext));
	vkEnumerateDeviceExtensionProperties(pd, NULL, &n, ext);
	for (i = 0; i < n; i++)
		printf("%s\n", ext[i].extensionName);
	return 0;
}
