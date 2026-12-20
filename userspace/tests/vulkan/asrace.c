/*
 * asrace: reproducer for the compute stores the PowerVR driver loses on the GX6250 (see
 * android/mesa-26.3-cappu/NOTES.txt, patch 0007), first seen as pixels that vkplanes'
 * texelFetch check never got.
 *
 * One iteration is vkplanes' test_single(R8G8 960x540 pitch 1920 offset 0) shape:
 *   image (explicit LINEAR layout) filled by the CPU, to_general, copy image->buffer and
 *   check, then a compute dispatch that texelFetches every texel into a host-visible
 *   buffer O (memset 0xcd by the CPU first), vkQueueWaitIdle, check O; then a copy
 *   buffer->image and check.
 * Unlike vkplanes it checks every word of O, maps the bad ones (as 32-byte row
 * segments of 8 pixels, one workgroup row), and reads O again after delays to tell
 * late writes from lost ones.
 *
 * usage: asrace [options]
 *   -n N     iterations in this process (default 1)
 *   -m MODE  v: vkplanes sequence (default); c: compute only (pattern shader, no image,
 *            no copies); t: texelFetch only (image + dispatch, no copies)
 *   -w WAIT  i: vkQueueWaitIdle (default); f: a VkFence on the submit + vkWaitForFences;
 *            b: both (fence, then vkQueueWaitIdle)
 *   -P       create the compute pipeline once (default: per dispatch, as vkplanes)
 *   -B       allocate O once and reuse it (default: per iteration, as vkplanes)
 *   -W w -H h  dispatch size (default 960x540)
 *   -t       write trace_marker lines (tracefs) around submit / wait / check
 *   -x       on the first failure: stop tracing (tracing_on 0) and exit 3
 *   -s US    sleep US microseconds between iterations
 *   -q       quiet: only failures and the summary
 * Exit: 0 all good, 1 any failure, 2 setup error, 3 stopped at a failure (-x).
 */
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <vulkan/vulkan.h>

#define VKC(x)                                                                         \
	do {                                                                           \
		VkResult _r = (x);                                                     \
		if (_r != VK_SUCCESS) {                                                \
			printf("FATAL %s = %d (line %d)\n", #x, _r, __LINE__);         \
			exit(2);                                                       \
		}                                                                      \
	} while (0)

static const uint32_t tex_spv[] =
#include "comp.spv.inc" /* vkplanes' texelFetch shader, same SPIR-V */
	;
static const uint32_t pat_spv[] =
#include "pat.spv.inc"
	;
static const uint32_t lay_spv[] =
#include "lay.spv.inc"
	;

static VkInstance inst;
static VkPhysicalDevice pdev;
static VkDevice dev;
static VkQueue queue;
static uint32_t qfam;
static VkCommandPool cpool;
static VkPhysicalDeviceMemoryProperties memprops;
static int tfd = -1, quiet;
static char mode = 'v', waitmode = 'i';
static int pipe_once, buf_once, stop_at_fail;
static uint32_t W = 960, H = 540;
/* lay.comp layouts (modes l, p, f): 0 one word per pixel, 1 padded, 2 two words per pixel */
static int laymode = -1;
static uint32_t nwords;
/* the pixel a word of O belongs to; -1 - pixel for a gap word of the padded layout */
static int64_t w2p(uint32_t j)
{
	if (laymode == 1)
		return (j & 8) ? -1 - (int64_t)((j >> 4) * 8 + (j & 7)) : (int64_t)((j >> 4) * 8 + (j & 7));
	if (laymode == 2)
		return j / 2;
	return j;
}

static double now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1e6 + ts.tv_nsec / 1e3;
}

static void mark(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void mark(const char *fmt, ...)
{
	if (tfd < 0)
		return;
	char b[256];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	if (n > 0)
		write(tfd, b, n < (int)sizeof(b) ? n : (int)sizeof(b) - 1);
}

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want)
{
	for (uint32_t i = 0; i < memprops.memoryTypeCount; i++)
		if ((bits & (1u << i)) && (memprops.memoryTypes[i].propertyFlags & want) == want)
			return i;
	printf("FATAL no memory type for bits 0x%x flags 0x%x\n", bits, want);
	exit(2);
}

static void init(void)
{
	VkApplicationInfo app = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
				  .apiVersion = VK_API_VERSION_1_2 };
	VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
				     .pApplicationInfo = &app };
	VKC(vkCreateInstance(&ici, NULL, &inst));
	uint32_t n = 1;
	VkResult r = vkEnumeratePhysicalDevices(inst, &n, &pdev);
	if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || n == 0) {
		printf("FATAL no physical device\n");
		exit(2);
	}
	vkGetPhysicalDeviceMemoryProperties(pdev, &memprops);
	uint32_t nq = 8;
	VkQueueFamilyProperties qf[8];
	vkGetPhysicalDeviceQueueFamilyProperties(pdev, &nq, qf);
	for (qfam = 0; qfam < nq; qfam++)
		if (qf[qfam].queueFlags & VK_QUEUE_COMPUTE_BIT)
			break;
	float prio = 1.0f;
	VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
					.queueFamilyIndex = qfam,
					.queueCount = 1,
					.pQueuePriorities = &prio };
	const char *exts[] = { "VK_EXT_image_drm_format_modifier", "VK_KHR_image_format_list" };
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
				   .queueCreateInfoCount = 1,
				   .pQueueCreateInfos = &qci,
				   .enabledExtensionCount = 2,
				   .ppEnabledExtensionNames = exts };
	VKC(vkCreateDevice(pdev, &dci, NULL, &dev));
	vkGetDeviceQueue(dev, qfam, 0, &queue);
	VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
					 .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
					 .queueFamilyIndex = qfam };
	VKC(vkCreateCommandPool(dev, &cpci, NULL, &cpool));
}

struct buf {
	VkBuffer b;
	VkDeviceMemory m;
	void *map;
	VkDeviceSize size;
};

static struct buf mkbuf(VkDeviceSize size, VkBufferUsageFlags usage)
{
	struct buf B = { .size = size };
	VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
				   .size = size,
				   .usage = usage };
	VKC(vkCreateBuffer(dev, &bci, NULL, &B.b));
	VkMemoryRequirements req;
	vkGetBufferMemoryRequirements(dev, B.b, &req);
	VkMemoryAllocateInfo mai = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = req.size,
		.memoryTypeIndex = memtype(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
							       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
	};
	VKC(vkAllocateMemory(dev, &mai, NULL, &B.m));
	VKC(vkBindBufferMemory(dev, B.b, B.m, 0));
	VKC(vkMapMemory(dev, B.m, 0, VK_WHOLE_SIZE, 0, &B.map));
	memset(B.map, 0xcd, size);
	return B;
}

static void freebuf(struct buf *B)
{
	vkUnmapMemory(dev, B->m);
	vkDestroyBuffer(dev, B->b, NULL);
	vkFreeMemory(dev, B->m, NULL);
}

static VkCommandBuffer begin(void)
{
	VkCommandBuffer cb;
	VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
					    .commandPool = cpool,
					    .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
					    .commandBufferCount = 1 };
	VKC(vkAllocateCommandBuffers(dev, &cai, &cb));
	VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
					.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
	VKC(vkBeginCommandBuffer(cb, &bi));
	return cb;
}

static double t_submit, t_waited, disp_us_sum;
static long disp_n;

static void submit(VkCommandBuffer cb, const char *what, int it)
{
	VKC(vkEndCommandBuffer(cb));
	VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
			    .commandBufferCount = 1,
			    .pCommandBuffers = &cb };
	VkFence f = VK_NULL_HANDLE;
	if (waitmode != 'i') {
		VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
		VKC(vkCreateFence(dev, &fci, NULL, &f));
	}
	mark("asrace it=%d %s submit\n", it, what);
	t_submit = now_us();
	VKC(vkQueueSubmit(queue, 1, &si, f));
	if (f) {
		VKC(vkWaitForFences(dev, 1, &f, VK_TRUE, UINT64_MAX));
		vkDestroyFence(dev, f, NULL);
	}
	if (waitmode != 'f')
		VKC(vkQueueWaitIdle(queue));
	t_waited = now_us();
	mark("asrace it=%d %s waited\n", it, what);
	vkFreeCommandBuffers(dev, cpool, 1, &cb);
}

static void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to)
{
	VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
				   .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
				   .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT |
						    VK_ACCESS_MEMORY_WRITE_BIT,
				   .oldLayout = from,
				   .newLayout = to,
				   .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
				   .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
				   .image = img,
				   .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
	vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			     VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static void buffer_barrier(VkCommandBuffer cb)
{
	VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
			       .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
			       .dstAccessMask = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_MEMORY_READ_BIT };
	vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			     VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
			     &mb, 0, NULL, 0, NULL);
}

static uint8_t pat(int p, int x, int y, int c)
{
	return (uint8_t)(x * 7 + y * 13 + p * 71 + c * 37 + 11);
}

static uint32_t patc(uint32_t x, uint32_t y, uint32_t seed)
{
	return ((x * 7u + y * 13u + seed * 71u + 11u) & 0xffu) |
	       (((x * 3u + y * 5u + seed) & 0xffu) << 8) | 0x5a000000u;
}

/* ---- pipeline ---- */
struct pipe {
	VkDescriptorSetLayout dsl;
	VkPipelineLayout pl;
	VkPipeline pipe;
	VkDescriptorPool pool;
	VkDescriptorSet set;
	VkSampler sampler;
	VkShaderModule sm;
};

static struct pipe mkpipe(int with_tex)
{
	struct pipe P = { 0 };
	VkShaderModuleCreateInfo smci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
					  .codeSize = with_tex ? sizeof(tex_spv) : laymode >= 0 ? sizeof(lay_spv) : sizeof(pat_spv),
					  .pCode = with_tex ? tex_spv : laymode >= 0 ? lay_spv : pat_spv };
	VKC(vkCreateShaderModule(dev, &smci, NULL, &P.sm));
	VkSamplerCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
				    .magFilter = VK_FILTER_NEAREST,
				    .minFilter = VK_FILTER_NEAREST,
				    .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
				    .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
				    .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
				    .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
				    .maxLod = 0.0f };
	VKC(vkCreateSampler(dev, &sci, NULL, &P.sampler));
	VkDescriptorSetLayoutBinding b[2] = {
		{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
		{ 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
	};
	VkDescriptorSetLayoutCreateInfo dslci = {
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.bindingCount = with_tex ? 2 : 1,
		.pBindings = with_tex ? b : &b[1]
	};
	VKC(vkCreateDescriptorSetLayout(dev, &dslci, NULL, &P.dsl));
	VkPushConstantRange pcr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 16 };
	VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
					    .setLayoutCount = 1,
					    .pSetLayouts = &P.dsl,
					    .pushConstantRangeCount = 1,
					    .pPushConstantRanges = &pcr };
	VKC(vkCreatePipelineLayout(dev, &plci, NULL, &P.pl));
	VkComputePipelineCreateInfo cpci = {
		.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
		.stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
			   .stage = VK_SHADER_STAGE_COMPUTE_BIT,
			   .module = P.sm,
			   .pName = "main" },
		.layout = P.pl
	};
	VKC(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpci, NULL, &P.pipe));
	VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 },
				       { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 } };
	VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
					    .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
					    .maxSets = 1,
					    .poolSizeCount = 2,
					    .pPoolSizes = ps };
	VKC(vkCreateDescriptorPool(dev, &dpci, NULL, &P.pool));
	VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
					     .descriptorPool = P.pool,
					     .descriptorSetCount = 1,
					     .pSetLayouts = &P.dsl };
	VKC(vkAllocateDescriptorSets(dev, &dsai, &P.set));
	return P;
}

static void freepipe(struct pipe *P)
{
	vkDestroyDescriptorPool(dev, P->pool, NULL);
	vkDestroyPipeline(dev, P->pipe, NULL);
	vkDestroyPipelineLayout(dev, P->pl, NULL);
	vkDestroyDescriptorSetLayout(dev, P->dsl, NULL);
	vkDestroySampler(dev, P->sampler, NULL);
	vkDestroyShaderModule(dev, P->sm, NULL);
}

/* ---- image (explicit LINEAR layout, as vkplanes) ---- */
struct img {
	VkImage i;
	VkDeviceMemory m;
	uint8_t *map;
	VkMemoryRequirements req;
};

static void mkimage(struct img *I, uint32_t pitch)
{
	memset(I, 0, sizeof(*I));
	VkSubresourceLayout lay = { .offset = 0, .rowPitch = pitch };
	VkImageDrmFormatModifierExplicitCreateInfoEXT mex = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
		.drmFormatModifier = 0,
		.drmFormatModifierPlaneCount = 1,
		.pPlaneLayouts = &lay
	};
	VkImageCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
				  .pNext = &mex,
				  .imageType = VK_IMAGE_TYPE_2D,
				  .format = VK_FORMAT_R8G8_UNORM,
				  .extent = { W, H, 1 },
				  .mipLevels = 1,
				  .arrayLayers = 1,
				  .samples = VK_SAMPLE_COUNT_1_BIT,
				  .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
				  .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
					   VK_IMAGE_USAGE_TRANSFER_DST_BIT,
				  .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
	VKC(vkCreateImage(dev, &ici, NULL, &I->i));
	vkGetImageMemoryRequirements(dev, I->i, &I->req);
	VkMemoryAllocateInfo mai = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = I->req.size,
		.memoryTypeIndex = memtype(I->req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
								 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
	};
	VKC(vkAllocateMemory(dev, &mai, NULL, &I->m));
	VKC(vkBindImageMemory(dev, I->i, I->m, 0));
	VKC(vkMapMemory(dev, I->m, 0, VK_WHOLE_SIZE, 0, (void **)&I->map));
	memset(I->map, 0xee, mai.allocationSize);
}

static void freeimage(struct img *I)
{
	vkUnmapMemory(dev, I->m);
	vkDestroyImage(dev, I->i, NULL);
	vkFreeMemory(dev, I->m, NULL);
}

/* ---- the check of O ---- */
struct badmap {
	uint32_t ngap;     /* bad gap words (padded layout) */
	uint32_t nbad;     /* bad words */
	uint32_t nseg;     /* bad 8-pixel row segments (one workgroup row) */
	uint32_t first, last;
	uint32_t seg[64];  /* first 64 segments: y << 16 | x */
};

static void checkO(const uint32_t *o, const uint32_t *want, struct badmap *m)
{
	memset(m, 0, sizeof(*m));
	m->first = UINT32_MAX;
	uint32_t lastseg = UINT32_MAX;
	for (uint32_t j = 0; j < nwords; j++) {
		if (o[j] == want[j])
			continue;
		m->nbad++;
		int64_t pi = w2p(j);
		if (pi < 0) {
			m->ngap++;
			pi = -1 - pi;
		}
		uint32_t i = (uint32_t)pi;
		if (m->first == UINT32_MAX)
			m->first = i;
		m->last = i;
		uint32_t x = i % W, y = i / W, s = (y << 16) | (x & ~7u);
		if (s != lastseg) {
			if (m->nseg < 64)
				m->seg[m->nseg] = s;
			m->nseg++;
			lastseg = s;
		}
	}
}

static uint32_t *want;
static long iters_done, fails, late_fixed, never_fixed;

/* returns 1 if O was bad */
static int report(int it, const uint32_t *o)
{
	struct badmap m;
	double t0 = now_us();
	checkO(o, want, &m);
	double t1 = now_us();
	mark("asrace it=%d checked bad=%u\n", it, m.nbad);
	if (!m.nbad)
		return 0;
	if (stop_at_fail) {
		int fd = open("/sys/kernel/tracing/tracing_on", O_WRONLY);
		if (fd >= 0) {
			write(fd, "0", 1);
			close(fd);
		}
	}
	fails++;
	printf("FAIL it=%d bad_words=%u gap_words=%u segments=%u first=(%u,%u) last=(%u,%u) "
	       "wait_us=%.0f check_start_after_wait_us=%.0f check_us=%.0f\n",
	       it, m.nbad, m.ngap, m.nseg, m.first % W, m.first / W, m.last % W, m.last / W,
	       t_waited - t_submit, t0 - t_waited, t1 - t0);
	printf("   segments (x,y wg):");
	for (uint32_t k = 0; k < m.nseg && k < 64; k++)
		printf(" (%u,%u wg%u,%u r%u)", m.seg[k] & 0xffff, m.seg[k] >> 16,
		       (m.seg[k] & 0xffff) / 8, (m.seg[k] >> 16) / 8, (m.seg[k] >> 16) % 8);
	printf("\n");
	/* the bad words' values: all 0xcdcdcdcd (never written) or something else */
	uint32_t ncd = 0, nother = 0, other = 0;
	for (uint32_t j = 0; j < nwords; j++)
		if (o[j] != want[j]) {
			if (o[j] == 0xcdcdcdcdu)
				ncd++;
			else {
				nother++;
				other = o[j];
			}
		}
	printf("   values: %u x 0xcdcdcdcd, %u other (e.g. 0x%08x)\n", ncd, nother, other);
	/* read again after delays */
	static const int delays[] = { 0, 50, 500, 5000, 50000, 500000 };
	uint32_t prev = m.nbad;
	double tw = t_waited;
	for (unsigned d = 0; d < sizeof(delays) / sizeof(delays[0]); d++) {
		if (delays[d])
			usleep(delays[d]);
		struct badmap m2;
		double tc = now_us();
		checkO(o, want, &m2);
		printf("   recheck +%.0f us after the wait: bad_words=%u\n", tc - tw, m2.nbad);
		if (m2.nbad == 0 && prev) {
			late_fixed++;
			break;
		}
		prev = m2.nbad;
		if (d == sizeof(delays) / sizeof(delays[0]) - 1)
			never_fixed++;
	}
	fflush(stdout);
	return 1;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	int n = 1, opt, tr = 0;
	long sleep_us = 0;
	while ((opt = getopt(argc, argv, "n:m:L:w:PBW:H:txs:q")) != -1) {
		switch (opt) {
		case 'n': n = atoi(optarg); break;
		case 'm': mode = optarg[0]; break;
		case 'L': laymode = atoi(optarg); break;
		case 'w': waitmode = optarg[0]; break;
		case 'P': pipe_once = 1; break;
		case 'B': buf_once = 1; break;
		case 'W': W = atoi(optarg); break;
		case 'H': H = atoi(optarg); break;
		case 't': tr = 1; break;
		case 'x': stop_at_fail = 1; break;
		case 's': sleep_us = atol(optarg); break;
		case 'q': quiet = 1; break;
		default: printf("bad option\n"); return 2;
		}
	}
	if (tr)
		tfd = open("/sys/kernel/tracing/trace_marker", O_WRONLY);
	init();
	const int with_tex = mode != 'c';
	if (laymode >= 0 && with_tex) {
		printf("-L needs -m c\n");
		return 2;
	}
	nwords = W * H * (laymode >= 1 ? 2 : 1);
	const uint32_t bpp = 2, pitch = W * 2;
	want = malloc((size_t)nwords * 4);
	struct pipe P0;
	if (pipe_once)
		P0 = mkpipe(with_tex);
	struct buf O0;
	if (buf_once)
		O0 = mkbuf((VkDeviceSize)nwords * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	double tstart = now_us();
	for (int it = 0; it < n; it++) {
		struct img I;
		VkImageView view = VK_NULL_HANDLE;
		struct buf B;
		if (with_tex) {
			mkimage(&I, pitch);
			for (uint32_t y = 0; y < H; y++)
				for (uint32_t x = 0; x < W; x++)
					for (uint32_t c = 0; c < bpp; c++)
						I.map[y * pitch + x * bpp + c] = pat(0, x, y, c);
			VkCommandBuffer cb = begin();
			barrier(cb, I.i, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
			submit(cb, "to_general", it);
			for (uint32_t y = 0; y < H; y++)
				for (uint32_t x = 0; x < W; x++)
					want[y * W + x] = pat(0, x, y, 0) | (pat(0, x, y, 1) << 8) | 0xff000000u;
		} else {
			for (uint32_t j = 0; j < nwords; j++) {
				int64_t pi = w2p(j);
				if (pi < 0) {
					want[j] = 0xcdcdcdcdu;
					continue;
				}
				uint32_t v = patc(pi % W, pi / W, it & 0xff);
				want[j] = laymode == 2 && (j & 1) ? ~v : v;
			}
		}
		if (mode == 'v') {
			B = mkbuf((VkDeviceSize)W * H * bpp, VK_BUFFER_USAGE_TRANSFER_DST_BIT |
								     VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
			VkCommandBuffer cb = begin();
			VkBufferImageCopy bic = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
						  .imageExtent = { W, H, 1 } };
			vkCmdCopyImageToBuffer(cb, I.i, VK_IMAGE_LAYOUT_GENERAL, B.b, 1, &bic);
			buffer_barrier(cb);
			submit(cb, "copy_to_buffer", it);
			uint32_t bad = 0;
			for (uint32_t y = 0; y < H; y++)
				for (uint32_t x = 0; x < W; x++)
					for (uint32_t c = 0; c < bpp; c++)
						bad += ((uint8_t *)B.map)[(y * W + x) * bpp + c] != pat(0, x, y, c);
			if (bad) {
				printf("FAIL it=%d copy_to_buffer bad_bytes=%u\n", it, bad);
				fails++;
			}
		}
		if (with_tex) {
			VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
						      .image = I.i,
						      .viewType = VK_IMAGE_VIEW_TYPE_2D,
						      .format = VK_FORMAT_R8G8_UNORM,
						      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
			VKC(vkCreateImageView(dev, &vci, NULL, &view));
		}
		struct buf O = buf_once ? O0 : mkbuf((VkDeviceSize)nwords * 4,
						     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
		if (buf_once)
			memset(O.map, 0xcd, O.size);
		/* the dispatch, as vkplanes' sample() */
		struct pipe P = pipe_once ? P0 : mkpipe(with_tex);
		VkDescriptorImageInfo dii = { P.sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
		VkDescriptorBufferInfo dbi = { O.b, 0, VK_WHOLE_SIZE };
		VkWriteDescriptorSet w2[2] = {
			{ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
			  .dstSet = P.set,
			  .dstBinding = 1,
			  .descriptorCount = 1,
			  .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
			  .pBufferInfo = &dbi },
			{ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
			  .dstSet = P.set,
			  .dstBinding = 0,
			  .descriptorCount = 1,
			  .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
			  .pImageInfo = &dii },
		};
		vkUpdateDescriptorSets(dev, with_tex ? 2 : 1, w2, 0, NULL);
		VkCommandBuffer cb = begin();
		if (with_tex)
			barrier(cb, I.i, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, P.pipe);
		vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, P.pl, 0, 1, &P.set, 0, NULL);
		uint32_t pc[4] = { W, H, laymode > 0 ? (uint32_t)laymode : 0, (uint32_t)(it & 0xff) };
		vkCmdPushConstants(cb, P.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, pc);
		vkCmdDispatch(cb, (W + 7) / 8, (H + 7) / 8, 1);
		if (with_tex)
			barrier(cb, I.i, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
		buffer_barrier(cb);
		submit(cb, "dispatch", it);
		if (it > 0) {
			disp_us_sum += t_waited - t_submit;
			disp_n++;
		}
		report(it, O.map);
		if (stop_at_fail && fails) {
			printf("stopped at it=%d\n", it);
			return 3;
		}
		if (!pipe_once)
			freepipe(&P);
		if (mode == 'v') {
			/* copy the buffer (pattern 1) into the image and check, as vkplanes */
			for (uint32_t y = 0; y < H; y++)
				for (uint32_t x = 0; x < W; x++)
					for (uint32_t c = 0; c < bpp; c++)
						((uint8_t *)B.map)[(y * W + x) * bpp + c] = pat(1, x, y, c);
			VkCommandBuffer cb2 = begin();
			VkBufferImageCopy bic = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
						  .imageExtent = { W, H, 1 } };
			vkCmdCopyBufferToImage(cb2, B.b, I.i, VK_IMAGE_LAYOUT_GENERAL, 1, &bic);
			buffer_barrier(cb2);
			submit(cb2, "copy_from_buffer", it);
			uint32_t bad = 0;
			for (uint32_t y = 0; y < H; y++)
				for (uint32_t x = 0; x < W * bpp; x++)
					bad += I.map[y * pitch + x] != pat(1, x / bpp, y, x % bpp);
			if (bad) {
				printf("FAIL it=%d copy_from_buffer bad_bytes=%u\n", it, bad);
				fails++;
			}
			freebuf(&B);
		}
		if (!buf_once)
			freebuf(&O);
		if (with_tex) {
			vkDestroyImageView(dev, view, NULL);
			freeimage(&I);
		}
		iters_done++;
		if (sleep_us)
			usleep(sleep_us);
	}
	printf("summary iters=%ld fails=%ld late_fixed=%ld never_fixed=%ld mode=%c lay=%d wait=%c "
	       "pipe_once=%d buf_once=%d %ux%u %.1f ms/iter dispatch_wait_mean_us=%.0f\n",
	       iters_done, fails, late_fixed, never_fixed, mode, laymode, waitmode, pipe_once, buf_once, W, H,
	       (now_us() - tstart) / 1000.0 / (n ? n : 1), disp_n ? disp_us_sum / disp_n : 0.0);
	return fails ? 1 : 0;
}
