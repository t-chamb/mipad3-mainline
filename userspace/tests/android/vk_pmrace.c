/*
 * Does a GPU job ever fail to finish? Submits a small transfer job (a buffer copy)
 * through the system's Vulkan loader, waits for its fence with a timeout, then idles
 * for a time swept around the GPU's runtime-suspend delay, so that submissions keep
 * landing on a GPU that is on its way down or back up. Reports the first job whose
 * fence does not signal and stops with status 2 (leaving the state as it is, for
 * whoever wants to look at the kernel side).
 *
 * usage: vk_pmrace [ITERATIONS] [MIN_IDLE_MS] [MAX_IDLE_MS] [FENCE_TIMEOUT_MS] [SLOW_MS]
 *   SLOW_MS: a job still unfinished after this long counts as stuck: $STALL_CMD is run
 *   as "$STALL_CMD begin TEXT" while it is stuck and "$STALL_CMD end TEXT" once it has
 *   finished or timed out (stallcap.sh), and the test stops with status 3
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { printf("%s: %d (line %d)\n", #x, r_, __LINE__); exit(1); } } while (0)

static double now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

int main(int argc, char **argv)
{
	long iterations = argc > 1 ? atol(argv[1]) : 20000;
	int min_idle = argc > 2 ? atoi(argv[2]) : 20, max_idle = argc > 3 ? atoi(argv[3]) : 90;
	uint64_t timeout_ns = (argc > 4 ? atoll(argv[4]) : 5000) * 1000000ull;
	uint64_t slow_ns = argc > 5 ? atoll(argv[5]) * 1000000ull : UINT64_MAX;
	const char *stall_cmd = getenv("STALL_CMD");
	int last_idle = 0;
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
	float prio = 1.0f;
	VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio };
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci };
	VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 65536,
				   .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT };
	VkCommandPoolCreateInfo pci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
					.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT };
	VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkCommandBufferBeginInfo cbi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	VkBufferCopy region = { .size = 65536 };
	VkPhysicalDevice pd;
	VkInstance inst;
	VkDevice dev;
	VkQueue queue;
	VkBuffer buf[2];
	VkDeviceMemory mem[2];
	VkCommandPool pool;
	VkCommandBuffer cmd;
	VkFence fence;
	uint32_t n = 1;
	double worst = 0;
	long i;

	setvbuf(stdout, NULL, _IOLBF, 0);
	CHECK(vkCreateInstance(&ici, NULL, &inst));
	if (vkEnumeratePhysicalDevices(inst, &n, &pd) < 0 || !n) {
		printf("no Vulkan device\n");
		return 1;
	}
	CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
	vkGetDeviceQueue(dev, 0, 0, &queue);
	for (n = 0; n < 2; n++) {
		VkMemoryRequirements req;
		VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };

		CHECK(vkCreateBuffer(dev, &bci, NULL, &buf[n]));
		vkGetBufferMemoryRequirements(dev, buf[n], &req);
		mai.allocationSize = req.size;
		mai.memoryTypeIndex = __builtin_ctz(req.memoryTypeBits);
		CHECK(vkAllocateMemory(dev, &mai, NULL, &mem[n]));
		CHECK(vkBindBufferMemory(dev, buf[n], mem[n], 0));
	}
	CHECK(vkCreateCommandPool(dev, &pci, NULL, &pool));
	{
		VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
						    .commandPool = pool, .commandBufferCount = 1 };

		CHECK(vkAllocateCommandBuffers(dev, &cai, &cmd));
	}
	CHECK(vkCreateFence(dev, &fci, NULL, &fence));
	srand(getpid());
	printf("%ld jobs, idle %d to %d ms between them, fence timeout %llu ms\n", iterations, min_idle,
	       max_idle, (unsigned long long)(timeout_ns / 1000000));

	for (i = 0; i < iterations; i++) {
		VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd };
		int idle = min_idle + rand() % (max_idle - min_idle + 1);
		double t0, dt;
		VkResult r;

		CHECK(vkBeginCommandBuffer(cmd, &cbi));
		vkCmdCopyBuffer(cmd, buf[i & 1], buf[!(i & 1)], 1, &region);
		CHECK(vkEndCommandBuffer(cmd));
		t0 = now_ms();
		CHECK(vkQueueSubmit(queue, 1, &si, fence));
		r = vkWaitForFences(dev, 1, &fence, VK_TRUE, slow_ns < timeout_ns ? slow_ns : timeout_ns);
		if (r == VK_TIMEOUT && slow_ns < timeout_ns) {
			/* stuck right now: have the kernel side looked at while it lasts */
			char cmd[512];

			printf("JOB %ld STUCK for %.0f ms, submitted at %.3f s (CLOCK_MONOTONIC), idle before it %d ms\n",
			       i, now_ms() - t0, t0 / 1e3, last_idle);
			if (stall_cmd) {
				snprintf(cmd, sizeof(cmd), "%s begin 'job %ld of pid %d'", stall_cmd, i, getpid());
				system(cmd);
			}
			r = vkWaitForFences(dev, 1, &fence, VK_TRUE, timeout_ns);
			dt = now_ms() - t0;
			printf("job %ld: %s after %.0f ms\n", i, r == VK_SUCCESS ? "finished" : "NEVER FINISHED", dt);
			if (stall_cmd) {
				snprintf(cmd, sizeof(cmd), "%s end 'job %ld %s after %.0f ms'", stall_cmd, i,
					 r == VK_SUCCESS ? "finished" : "never finished", dt);
				system(cmd);
			}
			return r == VK_SUCCESS ? 3 : 2;
		}
		dt = now_ms() - t0;
		if (r != VK_SUCCESS) {
			printf("JOB %ld NEVER FINISHED: vkWaitForFences %d after %.0f ms (previous idle %d ms)\n", i, r, dt, idle);
			return 2;
		}
		if (dt > worst) {
			worst = dt;
			if (dt > 100)
				printf("job %ld took %.0f ms\n", i, dt);
		}
		last_idle = idle;
		CHECK(vkResetFences(dev, 1, &fence));
		if (i % 2000 == 1999)
			printf("%ld jobs done, slowest so far %.1f ms\n", i + 1, worst);
		usleep(idle * 1000);
	}
	printf("all %ld jobs finished, slowest %.1f ms\n", iterations, worst);
	return 0;
}
