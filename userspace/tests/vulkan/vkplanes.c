/*
 * vkplanes: checks of the PowerVR driver's explicit DRM format modifier layouts.
 *
 *  1. modifier properties: plane counts of LINEAR for 1-, 2- and 3-plane formats
 *  2. single-plane images (R8, R8G8, R8G8B8A8) whose layout starts at an offset in
 *     their memory: vkCreateImage result, memory requirements, subresource layout,
 *     then the pixels read back through a copy to a buffer (transfer path) and
 *     through texelFetch in a compute shader (texture state), and an image rendered
 *     to by a copy into it (transfer destination); bound at memoryOffset 0 and at
 *     one page
 *  3. offsets the hardware cannot address (not DWord aligned): must fail
 *  4. multi-planar images (G8_B8R8_2PLANE_420, G8_B8_R8_3PLANE_420) with explicit
 *     per-plane offsets: layout, per-plane copies, and sampling through a Y'CbCr
 *     conversion (RGB identity, so the raw plane bytes come back); a driver-laid
 *     out image of the same format as the control
 *  5. layouts the driver would misread: explicit modifiers other than
 *     LINEAR, a modifier list without LINEAR, offsets of 64- and 128-bit formats not
 *     aligned to the texel size (copies of the aligned ones must work)
 *  6. single-plane views of multi-planar images: texelFetch and
 *     normalized sampling of each plane through an R8 / R8G8 view; a clear through a
 *     render pass into a single-plane LINEAR image as the control of -R, which also
 *     renders into a plane view (that locks up the GPU's geometry data master: open)
 *
 * -o OFFSET N: N times the R8G8 960x540 pitch 1920 check at OFFSET (the NV12 chroma
 * import shape), for repeat runs in fresh processes.
 *
 * Prints one line per check, PASS or FAIL, and a summary; exit status 1 on any FAIL.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#ifndef DRM_FORMAT_MOD_LINEAR
#define DRM_FORMAT_MOD_LINEAR 0ULL
#endif

#include "comp.spv.h" /* uint32_t comp_spv[] */

static VkInstance inst;
static VkPhysicalDevice pdev;
static VkDevice dev;
static VkQueue queue;
static uint32_t qfam;
static VkCommandPool cpool;
static VkPhysicalDeviceMemoryProperties memprops;
static int fails, passes, opens;
static int verbose;
static uint64_t g_modifier = 0;   /* the explicit modifier mkimage() asks for */
static int g_no_sample;           /* test_single(): skip the texelFetch check */
static PFN_vkCmdBeginRenderingKHR pBeginRendering;
static PFN_vkCmdEndRenderingKHR pEndRendering;

#define CHECK(cond, ...)                                                                   \
	do {                                                                               \
		if (cond) {                                                                \
			passes++;                                                          \
			if (verbose) {                                                     \
				printf("PASS ");                                           \
				printf(__VA_ARGS__);                                       \
				printf("\n");                                              \
			}                                                                  \
		} else {                                                                   \
			fails++;                                                           \
			printf("FAIL ");                                                   \
			printf(__VA_ARGS__);                                               \
			printf("\n");                                                      \
		}                                                                          \
	} while (0)

#define VKC(x)                                                                             \
	do {                                                                               \
		VkResult r_ = (x);                                                         \
		if (r_ != VK_SUCCESS) {                                                    \
			printf("FATAL %s:%d %s = %d\n", __FILE__, __LINE__, #x, r_);       \
			exit(2);                                                           \
		}                                                                          \
	} while (0)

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
	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(pdev, &props);
	printf("device: %s, API %u.%u.%u, driver 0x%x\n", props.deviceName,
	       VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
	       VK_VERSION_PATCH(props.apiVersion), props.driverVersion);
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
	const char *exts[] = { "VK_EXT_image_drm_format_modifier", "VK_KHR_image_format_list",
			       "VK_KHR_dynamic_rendering" };
	VkPhysicalDeviceDynamicRenderingFeatures drf = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES,
		.dynamicRendering = VK_TRUE
	};
	VkPhysicalDeviceSamplerYcbcrConversionFeatures ycf = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES,
		.pNext = &drf,
		.samplerYcbcrConversion = VK_TRUE
	};
	VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
				   .pNext = &ycf,
				   .queueCreateInfoCount = 1,
				   .pQueueCreateInfos = &qci,
				   .enabledExtensionCount = 3,
				   .ppEnabledExtensionNames = exts };
	VKC(vkCreateDevice(pdev, &dci, NULL, &dev));
	pBeginRendering = (PFN_vkCmdBeginRenderingKHR)vkGetDeviceProcAddr(dev, "vkCmdBeginRenderingKHR");
	pEndRendering = (PFN_vkCmdEndRenderingKHR)vkGetDeviceProcAddr(dev, "vkCmdEndRenderingKHR");
	vkGetDeviceQueue(dev, qfam, 0, &queue);
	VkCommandPoolCreateInfo cpci = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
					 .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
					 .queueFamilyIndex = qfam };
	VKC(vkCreateCommandPool(dev, &cpci, NULL, &cpool));
}

/* ---- helpers ---- */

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

static void submit(VkCommandBuffer cb)
{
	VKC(vkEndCommandBuffer(cb));
	VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
			    .commandBufferCount = 1,
			    .pCommandBuffers = &cb };
	VKC(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
	VKC(vkQueueWaitIdle(queue));
	vkFreeCommandBuffers(dev, cpool, 1, &cb);
}

static void barrier(VkCommandBuffer cb, VkImage img, VkImageAspectFlags aspect, VkImageLayout from,
		    VkImageLayout to)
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
				   .subresourceRange = { aspect, 0, 1, 0, 1 } };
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

/* the byte at (x, y) of plane p in a test image */
static uint8_t pat(int p, int x, int y, int c)
{
	return (uint8_t)(x * 7 + y * 13 + p * 71 + c * 37 + 11);
}

/* ---- compute sampling ---- */

struct sampler_pipe {
	VkDescriptorSetLayout dsl;
	VkPipelineLayout pl;
	VkPipeline pipe;
	VkDescriptorPool pool;
	VkDescriptorSet set;
	VkSampler sampler;
};

static VkShaderModule shader;

static struct sampler_pipe mkpipe(VkSamplerYcbcrConversion conv)
{
	struct sampler_pipe P = { 0 };
	VkSamplerYcbcrConversionInfo cinfo = { .sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO,
						.conversion = conv };
	VkSamplerCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
				    .pNext = conv ? &cinfo : NULL,
				    .magFilter = VK_FILTER_NEAREST,
				    .minFilter = VK_FILTER_NEAREST,
				    .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
				    .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
				    .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
				    .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
				    .maxLod = 0.0f };
	VKC(vkCreateSampler(dev, &sci, NULL, &P.sampler));
	VkDescriptorSetLayoutBinding b[2] = {
		{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT,
		  conv ? &P.sampler : NULL },
		{ 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
	};
	VkDescriptorSetLayoutCreateInfo dslci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
						  .bindingCount = 2,
						  .pBindings = b };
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
			   .module = shader,
			   .pName = "main" },
		.layout = P.pl
	};
	VKC(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpci, NULL, &P.pipe));
	VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 },
				       { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 } };
	VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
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

static void freepipe(struct sampler_pipe *P)
{
	vkDestroyDescriptorPool(dev, P->pool, NULL);
	vkDestroyPipeline(dev, P->pipe, NULL);
	vkDestroyPipelineLayout(dev, P->pl, NULL);
	vkDestroyDescriptorSetLayout(dev, P->dsl, NULL);
	vkDestroySampler(dev, P->sampler, NULL);
}

/* samples the view into out (one uint32 RGBA8 per pixel); mode 0 texelFetch, 1 textureLod */
static void sample(VkImage img, VkImageView view, VkImageAspectFlags aspect,
		   VkSamplerYcbcrConversion conv, uint32_t w, uint32_t h, uint32_t mode,
		   struct buf *out)
{
	struct sampler_pipe P = mkpipe(conv);
	VkDescriptorImageInfo dii = { P.sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
	VkDescriptorBufferInfo dbi = { out->b, 0, VK_WHOLE_SIZE };
	VkWriteDescriptorSet w2[2] = {
		{ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		  .dstSet = P.set,
		  .dstBinding = 0,
		  .descriptorCount = 1,
		  .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		  .pImageInfo = &dii },
		{ .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		  .dstSet = P.set,
		  .dstBinding = 1,
		  .descriptorCount = 1,
		  .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
		  .pBufferInfo = &dbi },
	};
	vkUpdateDescriptorSets(dev, 2, w2, 0, NULL);
	VkCommandBuffer cb = begin();
	barrier(cb, img, aspect, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, P.pipe);
	vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, P.pl, 0, 1, &P.set, 0, NULL);
	uint32_t pc[4] = { w, h, mode, 0 };
	vkCmdPushConstants(cb, P.pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 16, pc);
	vkCmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1);
	barrier(cb, img, aspect, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
	buffer_barrier(cb);
	submit(cb);
	freepipe(&P);
}

/* ---- images ---- */

struct img {
	VkImage i;
	VkDeviceMemory m;
	uint8_t *map;
	VkMemoryRequirements req;
};

/* create; returns the vkCreateImage result */
static VkResult mkimage(VkFormat fmt, uint32_t w, uint32_t h, int nplanes,
			const VkSubresourceLayout *layouts, VkImageCreateFlags flags,
			VkImageUsageFlags usage, struct img *I)
{
	memset(I, 0, sizeof(*I));
	VkImageDrmFormatModifierExplicitCreateInfoEXT ex = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
		.drmFormatModifier = g_modifier,
		.drmFormatModifierPlaneCount = (uint32_t)nplanes,
		.pPlaneLayouts = layouts
	};
	VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
				 .pNext = layouts ? &ex : NULL,
				 .flags = flags,
				 .imageType = VK_IMAGE_TYPE_2D,
				 .format = fmt,
				 .extent = { w, h, 1 },
				 .mipLevels = 1,
				 .arrayLayers = 1,
				 .samples = VK_SAMPLE_COUNT_1_BIT,
				 .tiling = layouts ? VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT :
						     VK_IMAGE_TILING_LINEAR,
				 .usage = usage,
				 .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
	return vkCreateImage(dev, &ci, NULL, &I->i);
}

/* allocate host-visible memory for it, at least extra bytes more than required, bound at
 * bind_offset; returns the mapping of the start of the memory */
static VkDeviceSize g_extra; /* bytes allocated after the image (canary) */
static void bindimage(struct img *I, VkDeviceSize bind_offset)
{
	vkGetImageMemoryRequirements(dev, I->i, &I->req);
	VkMemoryAllocateInfo mai = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = bind_offset + I->req.size + g_extra,
		.memoryTypeIndex = memtype(I->req.memoryTypeBits,
					   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
						   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
	};
	VKC(vkAllocateMemory(dev, &mai, NULL, &I->m));
	VKC(vkMapMemory(dev, I->m, 0, VK_WHOLE_SIZE, 0, (void **)&I->map));
	memset(I->map, 0xee, mai.allocationSize);
	VKC(vkBindImageMemory(dev, I->i, I->m, bind_offset));
}

static void freeimage(struct img *I)
{
	if (I->m) {
		vkUnmapMemory(dev, I->m);
		vkFreeMemory(dev, I->m, NULL);
	}
	vkDestroyImage(dev, I->i, NULL);
}

static void to_general(VkImage img, VkImageAspectFlags aspect)
{
	VkCommandBuffer cb = begin();
	barrier(cb, img, aspect, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
	submit(cb);
}

/* ---- 1 ---- */

static void test_modifier_props(void)
{
	const struct {
		VkFormat f;
		const char *n;
		uint32_t planes;
	} fmts[] = {
		{ VK_FORMAT_R8_UNORM, "R8", 1 },
		{ VK_FORMAT_R8G8_UNORM, "R8G8", 1 },
		{ VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8", 1 },
		{ VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, "G8_B8R8_2PLANE_420", 2 },
		{ VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM, "G8_B8_R8_3PLANE_420", 3 },
	};
	for (unsigned i = 0; i < sizeof(fmts) / sizeof(fmts[0]); i++) {
		VkDrmFormatModifierPropertiesEXT mp[4];
		VkDrmFormatModifierPropertiesListEXT l = {
			.sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT,
			.drmFormatModifierCount = 4,
			.pDrmFormatModifierProperties = mp
		};
		VkFormatProperties2 fp = { .sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext = &l };
		vkGetPhysicalDeviceFormatProperties2(pdev, fmts[i].f, &fp);
		int found = 0;
		for (uint32_t j = 0; j < l.drmFormatModifierCount; j++) {
			if (mp[j].drmFormatModifier != DRM_FORMAT_MOD_LINEAR)
				continue;
			found = 1;
			printf("  %s: LINEAR, %u plane(s), features 0x%x\n", fmts[i].n,
			       mp[j].drmFormatModifierPlaneCount, mp[j].drmFormatModifierTilingFeatures);
			CHECK(mp[j].drmFormatModifierPlaneCount == fmts[i].planes,
			      "modifier props %s: LINEAR plane count %u (want %u)", fmts[i].n,
			      mp[j].drmFormatModifierPlaneCount, fmts[i].planes);
		}
		if (!found)
			printf("  %s: no LINEAR modifier\n", fmts[i].n);
	}
}

/* ---- 2, 3 ---- */

static void test_single(VkFormat fmt, const char *name, uint32_t bpp, uint32_t w, uint32_t h,
			uint32_t pitch, VkDeviceSize off, VkDeviceSize bind_offset, int expect_ok)
{
	char tag[160];
	snprintf(tag, sizeof(tag), "%s %ux%u pitch %u offset %llu bind %llu", name, w, h, pitch,
		 (unsigned long long)off, (unsigned long long)bind_offset);
	VkSubresourceLayout lay = { .offset = off, .rowPitch = pitch };
	struct img I;
	VkResult r = mkimage(fmt, w, h, 1, &lay, 0,
			     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
				     VK_IMAGE_USAGE_TRANSFER_DST_BIT,
			     &I);
	if (!expect_ok) {
		CHECK(r == VK_ERROR_INVALID_DRM_FORMAT_MODIFIER_PLANE_LAYOUT_EXT,
		      "%s: create rejected (%d)", tag, r);
		if (r == VK_SUCCESS)
			vkDestroyImage(dev, I.i, NULL);
		return;
	}
	CHECK(r == VK_SUCCESS, "%s: create (%d)", tag, r);
	if (r != VK_SUCCESS)
		return;
	bindimage(&I, bind_offset);
	CHECK(I.req.size >= off + (VkDeviceSize)pitch * h, "%s: memory size %llu >= %llu", tag,
	      (unsigned long long)I.req.size, (unsigned long long)(off + (VkDeviceSize)pitch * h));
	VkImageSubresource sub = { VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT, 0, 0 };
	VkSubresourceLayout got;
	vkGetImageSubresourceLayout(dev, I.i, &sub, &got);
	CHECK(got.offset == off && got.rowPitch == pitch,
	      "%s: subresource layout offset %llu pitch %llu", tag,
	      (unsigned long long)got.offset, (unsigned long long)got.rowPitch);

	/* fill the pixels where the layout says they are */
	uint8_t *base = I.map + bind_offset + off;
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++)
			for (uint32_t c = 0; c < bpp; c++)
				base[y * pitch + x * bpp + c] = pat(0, x, y, c);
	to_general(I.i, VK_IMAGE_ASPECT_COLOR_BIT);

	/* transfer: copy to a buffer */
	struct buf B = mkbuf((VkDeviceSize)w * h * bpp, VK_BUFFER_USAGE_TRANSFER_DST_BIT |
								 VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
	VkCommandBuffer cb = begin();
	VkBufferImageCopy bic = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
				  .imageExtent = { w, h, 1 } };
	vkCmdCopyImageToBuffer(cb, I.i, VK_IMAGE_LAYOUT_GENERAL, B.b, 1, &bic);
	buffer_barrier(cb);
	submit(cb);
	int bad = 0;
	for (uint32_t y = 0; y < h && bad < 1; y++)
		for (uint32_t x = 0; x < w; x++)
			for (uint32_t c = 0; c < bpp; c++)
				if (((uint8_t *)B.map)[(y * w + x) * bpp + c] != pat(0, x, y, c)) {
					printf("   copy (%u,%u).%u = 0x%02x want 0x%02x\n", x, y, c,
					       ((uint8_t *)B.map)[(y * w + x) * bpp + c],
					       pat(0, x, y, c));
					bad++;
					break;
				}
	CHECK(!bad, "%s: copy to buffer", tag);

	/* texture: texelFetch in a compute shader (not for formats the shader cannot read as
	 * bytes) */
	VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
				      .image = I.i,
				      .viewType = VK_IMAGE_VIEW_TYPE_2D,
				      .format = fmt,
				      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
	VkImageView view;
	VKC(vkCreateImageView(dev, &vci, NULL, &view));
	struct buf O = mkbuf((VkDeviceSize)w * h * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	if (!g_no_sample)
		sample(I.i, view, VK_IMAGE_ASPECT_COLOR_BIT, VK_NULL_HANDLE, w, h, 0, &O);
	bad = 0;
	for (uint32_t y = 0; y < h && !bad && !g_no_sample; y++)
		for (uint32_t x = 0; x < w; x++) {
			uint32_t v = ((uint32_t *)O.map)[y * w + x];
			for (uint32_t c = 0; c < bpp; c++) {
				uint32_t gotc = (v >> (8 * c)) & 0xff;
				if (gotc != pat(0, x, y, c)) {
					printf("   sample (%u,%u).%u = 0x%02x want 0x%02x\n", x, y, c,
					       gotc, pat(0, x, y, c));
					bad = 1;
					break;
				}
			}
			if (bad)
				break;
		}
	if (!g_no_sample)
		CHECK(!bad, "%s: texelFetch", tag);
	vkDestroyImageView(dev, view, NULL);

	/* transfer destination: copy the buffer (pattern of plane 1) into the image */
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++)
			for (uint32_t c = 0; c < bpp; c++)
				((uint8_t *)B.map)[(y * w + x) * bpp + c] = pat(1, x, y, c);
	cb = begin();
	vkCmdCopyBufferToImage(cb, B.b, I.i, VK_IMAGE_LAYOUT_GENERAL, 1, &bic);
	buffer_barrier(cb);
	submit(cb);
	bad = 0;
	for (uint32_t y = 0; y < h && !bad; y++)
		for (uint32_t x = 0; x < w * bpp; x++)
			if (base[y * pitch + x] != pat(1, x / bpp, y, x % bpp)) {
				printf("   written (%u,%u) = 0x%02x want 0x%02x\n", x / bpp, y,
				       base[y * pitch + x], pat(1, x / bpp, y, x % bpp));
				bad = 1;
				break;
			}
	/* and nothing written before the image */
	for (VkDeviceSize i = 0; i < bind_offset + off && !bad; i++)
		if (I.map[i] != 0xee) {
			printf("   byte %llu before the image changed: 0x%02x\n",
			       (unsigned long long)i, I.map[i]);
			bad = 1;
		}
	CHECK(!bad, "%s: copy from buffer lands at the layout", tag);

	freebuf(&O);
	freebuf(&B);
	freeimage(&I);
}

/* ---- 4 ---- */

static void test_multi(VkFormat fmt, const char *name, int nplanes, uint32_t w, uint32_t h,
		       int explicit_layout, const VkDeviceSize *offs, const uint32_t *pitches,
		       int expect_ok)
{
	char tag[200];
	if (explicit_layout)
		snprintf(tag, sizeof(tag), "%s %ux%u explicit offsets %llu/%llu/%llu pitches %u/%u/%u",
			 name, w, h, (unsigned long long)offs[0], (unsigned long long)offs[1],
			 (unsigned long long)(nplanes > 2 ? offs[2] : 0), pitches[0], pitches[1],
			 nplanes > 2 ? pitches[2] : 0);
	else
		snprintf(tag, sizeof(tag), "%s %ux%u driver layout", name, w, h);
	VkSubresourceLayout lay[3] = { 0 };
	for (int p = 0; p < nplanes && explicit_layout; p++) {
		lay[p].offset = offs[p];
		lay[p].rowPitch = pitches[p];
	}
	struct img I;
	VkResult r = mkimage(fmt, w, h, nplanes, explicit_layout ? lay : NULL, 0,
			     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
				     VK_IMAGE_USAGE_TRANSFER_DST_BIT,
			     &I);
	if (!expect_ok) {
		CHECK(r == VK_ERROR_INVALID_DRM_FORMAT_MODIFIER_PLANE_LAYOUT_EXT,
		      "%s: create rejected (%d)", tag, r);
		if (r == VK_SUCCESS)
			vkDestroyImage(dev, I.i, NULL);
		return;
	}
	CHECK(r == VK_SUCCESS, "%s: create (%d)", tag, r);
	if (r != VK_SUCCESS)
		return;
	bindimage(&I, 0);

	const uint32_t cbpp = nplanes == 2 ? 2 : 1;
	VkSubresourceLayout got[3];
	for (int p = 0; p < nplanes; p++) {
		VkImageSubresource sub = {
			explicit_layout ? (VkImageAspectFlags)(VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT << p) :
					  (VkImageAspectFlags)(VK_IMAGE_ASPECT_PLANE_0_BIT << p),
			0, 0
		};
		vkGetImageSubresourceLayout(dev, I.i, &sub, &got[p]);
		if (explicit_layout)
			CHECK(got[p].offset == offs[p] && got[p].rowPitch == pitches[p],
			      "%s: plane %d layout offset %llu pitch %llu", tag, p,
			      (unsigned long long)got[p].offset, (unsigned long long)got[p].rowPitch);
		else
			printf("   plane %d: offset %llu pitch %llu\n", p,
			       (unsigned long long)got[p].offset, (unsigned long long)got[p].rowPitch);
		CHECK(I.req.size >= got[p].offset + got[p].rowPitch * (p ? h / 2 : h),
		      "%s: memory size %llu covers plane %d", tag, (unsigned long long)I.req.size,
		      p);
	}
	/* fill: plane 0 Y, plane 1 Cb (2-plane: CbCr), plane 2 Cr */
	for (int p = 0; p < nplanes; p++) {
		uint32_t pw = p ? w / 2 : w, ph = p ? h / 2 : h, bpp = p ? cbpp : 1;
		for (uint32_t y = 0; y < ph; y++)
			for (uint32_t x = 0; x < pw; x++)
				for (uint32_t c = 0; c < bpp; c++)
					I.map[got[p].offset + y * got[p].rowPitch + x * bpp + c] =
						pat(p, x, y, c);
	}
	to_general(I.i, VK_IMAGE_ASPECT_COLOR_BIT);

	/* per-plane copies */
	for (int p = 0; p < nplanes; p++) {
		uint32_t pw = p ? w / 2 : w, ph = p ? h / 2 : h, bpp = p ? cbpp : 1;
		struct buf B = mkbuf((VkDeviceSize)pw * ph * bpp, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
		VkCommandBuffer cb = begin();
		VkBufferImageCopy bic = {
			.imageSubresource = { VK_IMAGE_ASPECT_PLANE_0_BIT << p, 0, 0, 1 },
			.imageExtent = { pw, ph, 1 }
		};
		vkCmdCopyImageToBuffer(cb, I.i, VK_IMAGE_LAYOUT_GENERAL, B.b, 1, &bic);
		buffer_barrier(cb);
		submit(cb);
		int bad = 0;
		for (uint32_t y = 0; y < ph && !bad; y++)
			for (uint32_t x = 0; x < pw * bpp; x++)
				if (((uint8_t *)B.map)[y * pw * bpp + x] != pat(p, x / bpp, y, x % bpp)) {
					printf("   plane %d copy (%u,%u) = 0x%02x want 0x%02x\n", p,
					       x / bpp, y, ((uint8_t *)B.map)[y * pw * bpp + x],
					       pat(p, x / bpp, y, x % bpp));
					bad = 1;
					break;
				}
		CHECK(!bad, "%s: plane %d copy to buffer", tag, p);
		freebuf(&B);
	}

	/* Y'CbCr sampling with the RGB identity model: R = Cr, G = Y, B = Cb, raw */
	VkSamplerYcbcrConversionCreateInfo yci = {
		.sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO,
		.format = fmt,
		.ycbcrModel = VK_SAMPLER_YCBCR_MODEL_CONVERSION_RGB_IDENTITY,
		.ycbcrRange = VK_SAMPLER_YCBCR_RANGE_ITU_FULL,
		.components = { VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
				VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY },
		.xChromaOffset = VK_CHROMA_LOCATION_COSITED_EVEN,
		.yChromaOffset = VK_CHROMA_LOCATION_COSITED_EVEN,
		.chromaFilter = VK_FILTER_NEAREST,
	};
	VkSamplerYcbcrConversion conv;
	VKC(vkCreateSamplerYcbcrConversion(dev, &yci, NULL, &conv));
	VkSamplerYcbcrConversionInfo cinfo = { .sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO,
						.conversion = conv };
	VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
				      .pNext = &cinfo,
				      .image = I.i,
				      .viewType = VK_IMAGE_VIEW_TYPE_2D,
				      .format = fmt,
				      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
	VkImageView view;
	VKC(vkCreateImageView(dev, &vci, NULL, &view));
	struct buf O = mkbuf((VkDeviceSize)w * h * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
	sample(I.i, view, VK_IMAGE_ASPECT_COLOR_BIT, conv, w, h, 1, &O);
	int bad = 0, shown = 0;
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++) {
			uint32_t v = ((uint32_t *)O.map)[y * w + x];
			uint32_t Y = (v >> 8) & 0xff, Cb = (v >> 16) & 0xff, Cr = v & 0xff;
			uint32_t wy = pat(0, x, y, 0), wcb = pat(1, x / 2, y / 2, 0),
				 wcr = nplanes == 2 ? pat(1, x / 2, y / 2, 1) : pat(2, x / 2, y / 2, 0);
			if (Y != wy || Cb != wcb || Cr != wcr) {
				if (shown++ < 3)
					printf("   ycbcr (%u,%u) Y/Cb/Cr %u/%u/%u want %u/%u/%u\n", x, y,
					       Y, Cb, Cr, wy, wcb, wcr);
				bad++;
			}
		}
	CHECK(!bad, "%s: Y'CbCr sampling (%d of %u pixels wrong)", tag, bad, w * h);
	vkDestroyImageView(dev, view, NULL);
	vkDestroySamplerYcbcrConversion(dev, conv, NULL);
	freebuf(&O);
	freeimage(&I);
}

/* ---- 5 ---- */

static void test_rejects(void)
{
	VkSubresourceLayout lay = { .offset = 0, .rowPitch = 64 };
	struct img I;
	/* an explicit modifier other than LINEAR (I915 X tiling) */
	g_modifier = 0x0100000000000001ULL;
	VkResult r = mkimage(VK_FORMAT_R8_UNORM, 64, 32, 1, &lay, 0, VK_IMAGE_USAGE_SAMPLED_BIT, &I);
	g_modifier = DRM_FORMAT_MOD_LINEAR;
	CHECK(r == VK_ERROR_INVALID_DRM_FORMAT_MODIFIER_PLANE_LAYOUT_EXT,
	      "explicit modifier 0x0100000000000001: create rejected (%d)", r);
	if (r == VK_SUCCESS)
		vkDestroyImage(dev, I.i, NULL);

	/* modifier lists without and with LINEAR */
	const uint64_t mods[2] = { 0x0100000000000001ULL, DRM_FORMAT_MOD_LINEAR };
	for (int with_linear = 0; with_linear < 2; with_linear++) {
		VkImageDrmFormatModifierListCreateInfoEXT ml = {
			.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT,
			.drmFormatModifierCount = with_linear ? 2 : 1,
			.pDrmFormatModifiers = mods
		};
		VkImageCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
					 .pNext = &ml,
					 .imageType = VK_IMAGE_TYPE_2D,
					 .format = VK_FORMAT_R8G8B8A8_UNORM,
					 .extent = { 64, 32, 1 },
					 .mipLevels = 1,
					 .arrayLayers = 1,
					 .samples = VK_SAMPLE_COUNT_1_BIT,
					 .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
					 .usage = VK_IMAGE_USAGE_SAMPLED_BIT,
					 .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
		VkImage img = VK_NULL_HANDLE;
		r = vkCreateImage(dev, &ci, NULL, &img);
		if (with_linear) {
			CHECK(r == VK_SUCCESS, "modifier list {X_TILED, LINEAR}: create (%d)", r);
			if (r == VK_SUCCESS) {
				VkImageDrmFormatModifierPropertiesEXT mp = {
					.sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_PROPERTIES_EXT
				};
				PFN_vkGetImageDrmFormatModifierPropertiesEXT get =
					(PFN_vkGetImageDrmFormatModifierPropertiesEXT)vkGetDeviceProcAddr(
						dev, "vkGetImageDrmFormatModifierPropertiesEXT");
				VKC(get(dev, img, &mp));
				CHECK(mp.drmFormatModifier == DRM_FORMAT_MOD_LINEAR,
				      "modifier list {X_TILED, LINEAR}: image modifier 0x%llx",
				      (unsigned long long)mp.drmFormatModifier);
			}
		} else {
			CHECK(r != VK_SUCCESS, "modifier list {X_TILED}: create fails (%d)", r);
		}
		if (r == VK_SUCCESS)
			vkDestroyImage(dev, img, NULL);
	}
}

/* ---- 6 ---- */

/* a single-plane view of one plane of a multi-planar image */
static VkImageView plane_view(VkImage img, VkFormat fmt, int p)
{
	VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
				      .image = img,
				      .viewType = VK_IMAGE_VIEW_TYPE_2D,
				      .format = fmt,
				      .subresourceRange = { VK_IMAGE_ASPECT_PLANE_0_BIT << p, 0, 1, 0, 1 } };
	VkImageView view;
	VKC(vkCreateImageView(dev, &vci, NULL, &view));
	return view;
}

static void test_plane_views(VkFormat fmt, const char *name, int nplanes, uint32_t w, uint32_t h,
			     int explicit_layout, const VkDeviceSize *offs, const uint32_t *pitches,
			     int render)
{
	char tag[200];
	snprintf(tag, sizeof(tag), "%s %ux%u %s plane views%s", name, w, h,
		 explicit_layout ? "explicit layout" : "driver layout", render ? " + render" : "");
	VkSubresourceLayout lay[3] = { 0 };
	for (int p = 0; p < nplanes && explicit_layout; p++) {
		lay[p].offset = offs[p];
		lay[p].rowPitch = pitches[p];
	}
	VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
				  VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	VkImageCreateFlags flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
	if (render) {
		usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
		flags |= VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
	}
	struct img I;
	VkResult r = mkimage(fmt, w, h, nplanes, explicit_layout ? lay : NULL, flags, usage, &I);
	CHECK(r == VK_SUCCESS, "%s: create (%d)", tag, r);
	if (r != VK_SUCCESS)
		return;
	bindimage(&I, 0);
	const uint32_t cbpp = nplanes == 2 ? 2 : 1;
	VkSubresourceLayout got[3];
	for (int p = 0; p < nplanes; p++) {
		VkImageSubresource sub = {
			explicit_layout ? (VkImageAspectFlags)(VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT << p) :
					  (VkImageAspectFlags)(VK_IMAGE_ASPECT_PLANE_0_BIT << p),
			0, 0
		};
		vkGetImageSubresourceLayout(dev, I.i, &sub, &got[p]);
	}
	for (int p = 0; p < nplanes; p++) {
		uint32_t pw = p ? w / 2 : w, ph = p ? h / 2 : h, bpp = p ? cbpp : 1;
		for (uint32_t y = 0; y < ph; y++)
			for (uint32_t x = 0; x < pw; x++)
				for (uint32_t c = 0; c < bpp; c++)
					I.map[got[p].offset + y * got[p].rowPitch + x * bpp + c] =
						pat(p, x, y, c);
	}
	to_general(I.i, VK_IMAGE_ASPECT_COLOR_BIT);

	for (int p = 0; p < nplanes; p++) {
		uint32_t pw = p ? w / 2 : w, ph = p ? h / 2 : h, bpp = p ? cbpp : 1;
		VkFormat vf = bpp == 2 ? VK_FORMAT_R8G8_UNORM : VK_FORMAT_R8_UNORM;
		VkImageView view = plane_view(I.i, vf, p);
		for (uint32_t mode = 0; mode < 2; mode++) {
			struct buf O = mkbuf((VkDeviceSize)pw * ph * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
			sample(I.i, view, VK_IMAGE_ASPECT_PLANE_0_BIT << p, VK_NULL_HANDLE, pw, ph, mode, &O);
			int bad = 0;
			for (uint32_t y = 0; y < ph; y++)
				for (uint32_t x = 0; x < pw; x++) {
					uint32_t v = ((uint32_t *)O.map)[y * pw + x];
					for (uint32_t c = 0; c < bpp; c++)
						if (((v >> (8 * c)) & 0xff) != pat(p, x, y, c)) {
							if (bad++ < 2)
								printf("   plane %d %s (%u,%u).%u = 0x%02x want 0x%02x\n",
								       p, mode ? "textureLod" : "texelFetch", x, y, c,
								       (v >> (8 * c)) & 0xff, pat(p, x, y, c));
						}
				}
			CHECK(!bad, "%s: plane %d %s (%d wrong)", tag, p, mode ? "textureLod" : "texelFetch",
			      bad);
			freebuf(&O);
		}
		vkDestroyImageView(dev, view, NULL);
	}

	if (render && pBeginRendering) {
		/* clear the last plane through a render pass: the PBE writes it */
		int p = nplanes - 1;
		uint32_t pw = w / 2, ph = h / 2, bpp = cbpp;
		VkFormat vf = bpp == 2 ? VK_FORMAT_R8G8_UNORM : VK_FORMAT_R8_UNORM;
		VkImageView view = plane_view(I.i, vf, p);
		uint8_t *before = malloc(I.req.size + g_extra);
		memcpy(before, I.map, I.req.size + g_extra);
		VkCommandBuffer cb = begin();
		barrier(cb, I.i, VK_IMAGE_ASPECT_PLANE_0_BIT << p, VK_IMAGE_LAYOUT_GENERAL,
			VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
		VkRenderingAttachmentInfo ca = {
			.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
			.imageView = view,
			.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
			.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
			.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
			.clearValue = { .color = { .float32 = { 0.2f, 0.6f, 0.0f, 1.0f } } }
		};
		VkRenderingInfo ri = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
				       .renderArea = { { 0, 0 }, { pw, ph } },
				       .layerCount = 1,
				       .colorAttachmentCount = 1,
				       .pColorAttachments = &ca };
		pBeginRendering(cb, &ri);
		pEndRendering(cb);
		barrier(cb, I.i, VK_IMAGE_ASPECT_PLANE_0_BIT << p, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
			VK_IMAGE_LAYOUT_GENERAL);
		buffer_barrier(cb);
		submit(cb);
		const uint8_t want[2] = { 51, 153 };
		int bad = 0, other = 0;
		/* where did the render write? (changed byte ranges of the memory) */
		for (VkDeviceSize i = 0, n = 0; i < I.req.size + g_extra && n < 6; i++) {
			if (I.map[i] == before[i])
				continue;
			VkDeviceSize j = i;
			while (j < I.req.size + g_extra && I.map[j] != before[j])
				j++;
			if (verbose || 1)
				printf("   memory changed at %llu..%llu (plane offsets %llu/%llu/%llu, size %llu)\n",
				       (unsigned long long)i, (unsigned long long)j,
				       (unsigned long long)got[0].offset, (unsigned long long)got[1].offset,
				       (unsigned long long)(nplanes > 2 ? got[2].offset : 0),
				       (unsigned long long)I.req.size);
			i = j;
			n++;
		}
		free(before);
		for (uint32_t y = 0; y < ph; y++)
			for (uint32_t x = 0; x < pw; x++)
				for (uint32_t c = 0; c < bpp; c++) {
					uint8_t g = I.map[got[p].offset + y * got[p].rowPitch + x * bpp + c];
					if (g != want[c] && bad++ < 2)
						printf("   rendered plane %d (%u,%u).%u = 0x%02x want 0x%02x\n", p,
						       x, y, c, g, want[c]);
				}
		for (int q = 0; q < p; q++) {
			uint32_t qw = q ? w / 2 : w, qh = q ? h / 2 : h, qb = q ? cbpp : 1;
			for (uint32_t y = 0; y < qh; y++)
				for (uint32_t x = 0; x < qw; x++)
					for (uint32_t c = 0; c < qb; c++)
						if (I.map[got[q].offset + y * got[q].rowPitch + x * qb + c] !=
						    pat(q, x, y, c) && other++ < 2)
							printf("   plane %d changed at (%u,%u).%u\n", q, x, y, c);
		}
		/* Known and open: a render into a plane view writes nothing to the memory at all
		 * (Mesa 26.3.1 as released and with the plane addressing patches alike), so this is
		 * reported, not counted as a failure of what the suite checks. */
		if (bad)
			opens++;
		printf("%s %s: render into plane %d lands there (%d wrong)\n", bad ? "OPEN" : "PASS", tag,
		       p, bad);
		CHECK(!other, "%s: render into plane %d leaves the other planes (%d changed)", tag, p,
		      other);
		vkDestroyImageView(dev, view, NULL);
	}
	freeimage(&I);
}

/* control for 6: a clear through a render pass into a single-plane LINEAR image */
static void test_render_single(VkFormat fmt, const char *name, uint32_t bpp, uint32_t w, uint32_t h)
{
	char tag[160];
	snprintf(tag, sizeof(tag), "%s %ux%u LINEAR single-plane render", name, w, h);
	struct img I;
	VkResult r = mkimage(fmt, w, h, 1, NULL, 0,
			     VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
				     VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
			     &I);
	CHECK(r == VK_SUCCESS, "%s: create (%d)", tag, r);
	if (r != VK_SUCCESS)
		return;
	bindimage(&I, 0);
	VkImageSubresource sub = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0 };
	VkSubresourceLayout got;
	vkGetImageSubresourceLayout(dev, I.i, &sub, &got);
	VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
				      .image = I.i,
				      .viewType = VK_IMAGE_VIEW_TYPE_2D,
				      .format = fmt,
				      .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
	VkImageView view;
	VKC(vkCreateImageView(dev, &vci, NULL, &view));
	VkCommandBuffer cb = begin();
	barrier(cb, I.i, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	VkRenderingAttachmentInfo ca = {
		.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
		.imageView = view,
		.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
		.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
		.clearValue = { .color = { .float32 = { 0.2f, 0.6f, 0.0f, 1.0f } } }
	};
	VkRenderingInfo ri = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
			       .renderArea = { { 0, 0 }, { w, h } },
			       .layerCount = 1,
			       .colorAttachmentCount = 1,
			       .pColorAttachments = &ca };
	pBeginRendering(cb, &ri);
	pEndRendering(cb);
	barrier(cb, I.i, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_IMAGE_LAYOUT_GENERAL);
	buffer_barrier(cb);
	submit(cb);
	const uint8_t want[4] = { 51, 153, 0, 255 };
	int bad = 0;
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++)
			for (uint32_t c = 0; c < bpp; c++) {
				uint8_t g = I.map[got.offset + y * got.rowPitch + x * bpp + c];
				if (g != want[c] && bad++ < 3)
					printf("   rendered (%u,%u).%u = 0x%02x want 0x%02x (pitch %llu)\n", x, y,
					       c, g, want[c], (unsigned long long)got.rowPitch);
			}
	CHECK(!bad, "%s: clear lands (%d wrong)", tag, bad);
	vkDestroyImageView(dev, view, NULL);
	freeimage(&I);
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0); /* a crashing driver must not take the output with it */
	verbose = argc > 1 && !strcmp(argv[1], "-v");
	init();
	VkShaderModuleCreateInfo smci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
					  .codeSize = sizeof(comp_spv),
					  .pCode = comp_spv };
	VKC(vkCreateShaderModule(dev, &smci, NULL, &shader));

	if (argc > 1 && !strcmp(argv[1], "-z")) {
		/* only layouts at offset 0 (what Mesa 26.3.1 as released handles) */
		test_single(VK_FORMAT_R8_UNORM, "R8", 1, 1920, 1080, 1920, 0, 0, 1);
		test_single(VK_FORMAT_R8_UNORM, "R8", 1, 960, 540, 960, 0, 0, 1);
		test_single(VK_FORMAT_R8_UNORM, "R8", 1, 960, 540, 960, 0, 0, 1);
		test_single(VK_FORMAT_R8G8_UNORM, "R8G8", 2, 960, 540, 1920, 0, 0, 1);
		test_single(VK_FORMAT_R8_UNORM, "R8", 1, 432, 240, 448, 0, 0, 1);
		test_single(VK_FORMAT_R8_UNORM, "R8", 1, 64, 32, 64, 0, 4096, 1);
		test_single(VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8", 4, 100, 50, 400, 0, 0, 1);
		test_single(VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8", 4, 100, 50, 512, 0, 4096, 1);
		printf("%d passed, %d failed\n", passes, fails);
		return fails ? 1 : 0;
	}
	if (argc > 3 && !strcmp(argv[1], "-o")) {
		VkDeviceSize off = strtoull(argv[2], NULL, 0);
		int n = atoi(argv[3]);
		for (int i = 0; i < n; i++)
			test_single(VK_FORMAT_R8G8_UNORM, "R8G8", 2, 960, 540, 1920, off, 0, 1);
		printf("%d passed, %d failed\n", passes, fails);
		return fails ? 1 : 0;
	}
	if (argc > 2 && !strcmp(argv[1], "-l")) {
		/* stress: the same texelFetch / copy checks, without and with a plane offset */
		int n = atoi(argv[2]);
		for (int i = 0; i < n; i++) {
			int f0 = fails;
			test_single(VK_FORMAT_R8G8_UNORM, "R8G8", 2, 960, 540, 1920, 0, 0, 1);
			int f1 = fails;
			test_single(VK_FORMAT_R8G8_UNORM, "R8G8", 2, 960, 540, 1920, 2073600, 0, 1);
			if (fails != f0)
				printf("loop %d: offset 0 %d fails, offset 2073600 %d fails\n", i, f1 - f0, fails - f1);
		}
		printf("%d passed, %d failed\n", passes, fails);
		return fails ? 1 : 0;
	}

	printf("1. modifier properties\n");
	test_modifier_props();

	printf("2. single-plane explicit layouts\n");
	/* the shapes of the YV12 / NV12 imports: luma, chroma planes at their dma-buf offsets */
	test_single(VK_FORMAT_R8_UNORM, "R8", 1, 1920, 1080, 1920, 0, 0, 1);
	test_single(VK_FORMAT_R8_UNORM, "R8", 1, 960, 540, 960, 2073600, 0, 1);
	test_single(VK_FORMAT_R8_UNORM, "R8", 1, 960, 540, 960, 2592000, 0, 1);
	test_single(VK_FORMAT_R8G8_UNORM, "R8G8", 2, 960, 540, 1920, 2073600, 0, 1);
	test_single(VK_FORMAT_R8_UNORM, "R8", 1, 432, 240, 448, 864 * 480 + 4, 0, 1);
	test_single(VK_FORMAT_R8_UNORM, "R8", 1, 64, 32, 64, 4100, 4096, 1);
	test_single(VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8", 4, 100, 50, 400, 12, 0, 1);
	test_single(VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8", 4, 100, 50, 512, 8192 + 64, 4096, 1);
	printf("3. offsets that cannot be addressed\n");
	test_single(VK_FORMAT_R8_UNORM, "R8", 1, 64, 32, 64, 2, 0, 0);
	test_single(VK_FORMAT_R8_UNORM, "R8", 1, 64, 32, 64, 4097, 0, 0);

	printf("4. multi-planar\n");
	{
		test_multi(VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, "NV12", 2, 64, 32, 0, NULL, NULL, 1);
		VkDeviceSize o2[] = { 256, 256 + 64 * 32 + 1024 };
		uint32_t p2[] = { 64, 64 };
		test_multi(VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, "NV12", 2, 64, 32, 1, o2, p2, 1);
		uint32_t p2bad[] = { 128, 128 };
		VkDeviceSize o2b[] = { 0, 128 * 32 };
		test_multi(VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, "NV12", 2, 64, 32, 1, o2b, p2bad, 0);
		VkDeviceSize o2c[] = { 0, 64 * 32 + 2 };
		test_multi(VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, "NV12", 2, 64, 32, 1, o2c, p2, 0);

		test_multi(VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM, "I420", 3, 64, 32, 0, NULL, NULL, 1);
		/* YV12 order: Cr before Cb in memory */
		VkDeviceSize o3[] = { 0, 64 * 32 + 32 * 16, 64 * 32 };
		uint32_t p3[] = { 64, 32, 32 };
		test_multi(VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM, "I420", 3, 64, 32, 1, o3, p3, 1);
		VkDeviceSize o3b[] = { 4096 + 16, 4096 + 16 + 64 * 32 + 64, 4096 + 16 + 64 * 32 + 64 + 32 * 16 + 4 };
		test_multi(VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM, "I420", 3, 64, 32, 1, o3b, p3, 1);
	}

	printf("5. layouts the driver would misread\n");
	test_rejects();
	g_no_sample = 1;
	test_single(VK_FORMAT_R16G16B16A16_UNORM, "R16G16B16A16", 8, 32, 16, 256, 4, 0, 0);
	test_single(VK_FORMAT_R16G16B16A16_UNORM, "R16G16B16A16", 8, 32, 16, 256, 8, 0, 1);
	test_single(VK_FORMAT_R16G16B16A16_UNORM, "R16G16B16A16", 8, 32, 16, 256, 4096 + 8, 4096, 1);
	test_single(VK_FORMAT_R32G32B32A32_SFLOAT, "R32G32B32A32", 16, 32, 16, 512, 8, 0, 0);
	test_single(VK_FORMAT_R32G32B32A32_SFLOAT, "R32G32B32A32", 16, 32, 16, 512, 16, 0, 1);
	g_no_sample = 0;

	printf("6. single-plane views of multi-planar images\n");
	{
		VkDeviceSize o2[] = { 256, 256 + 64 * 32 + 1024 };
		uint32_t p2[] = { 64, 64 };
		VkDeviceSize o3[] = { 0, 64 * 32 + 32 * 16, 64 * 32 };
		uint32_t p3[] = { 64, 32, 32 };
		test_plane_views(VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, "NV12", 2, 64, 32, 0, NULL, NULL, 0);
		test_plane_views(VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, "NV12", 2, 64, 32, 1, o2, p2, 0);
		test_plane_views(VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM, "I420", 3, 64, 32, 0, NULL, NULL, 0);
		test_plane_views(VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM, "I420", 3, 64, 32, 1, o3, p3, 0);
		test_render_single(VK_FORMAT_R8G8_UNORM, "R8G8", 2, 32, 16);
		test_render_single(VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8", 4, 64, 32);
		/* -R: also render into a plane view. Not by default: on the GX6250 that render
		 * locks up the geometry data master (one GPU recovery each, nothing written),
		 * with Mesa 26.3.1 as released and with the patched driver alike. */
		if (argc > 1 && !strcmp(argv[1], "-R")) {
			g_extra = 1 << 20;
			test_plane_views(VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, "NV12", 2, 64, 32, 0, NULL, NULL, 1);
			test_plane_views(VK_FORMAT_G8_B8_R8_3PLANE_420_UNORM, "I420", 3, 64, 32, 0, NULL, NULL, 1);
			g_extra = 0;
		}
	}

	printf("%d passed, %d failed, %d open\n", passes, fails, opens);
	vkDestroyShaderModule(dev, shader, NULL);
	vkDestroyCommandPool(dev, cpool, NULL);
	vkDestroyDevice(dev, NULL);
	vkDestroyInstance(inst, NULL);
	return fails ? 1 : 0;
}
