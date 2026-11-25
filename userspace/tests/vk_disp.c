/*
 * Draws with Vulkan straight to the panel (VK_KHR_display), no window system.
 *
 * A swapchain on the first display and its first mode; every frame clears to a colour
 * that cycles slowly and draws the red/green/blue triangle of vk_tri.c into a square
 * that moves down the screen. Presentation is FIFO, so the frame rate printed at the
 * end is the display's refresh rate if everything keeps up.
 *
 * usage: vk_disp [FRAMES]        (default 300)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>

#include "vk_tri_frag.h"
#include "vk_tri_vert.h"

#define CHECK(x)                                                         \
    do {                                                                 \
        VkResult r_ = (x);                                               \
        if (r_ != VK_SUCCESS) {                                          \
            printf("FAIL %s = %d (line %d)\n", #x, r_, __LINE__);        \
            exit(1);                                                     \
        }                                                                \
    } while (0)

#define MAX_IMAGES 8

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

int main(int argc, char** argv) {
    int frames = argc > 1 ? atoi(argv[1]) : 300;

    const char* iext[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_0};
    VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
                                .enabledExtensionCount = 2, .ppEnabledExtensionNames = iext};
    VkInstance inst;
    CHECK(vkCreateInstance(&ici, NULL, &inst));
    uint32_t n = 1;
    VkPhysicalDevice pd;
    VkResult r = vkEnumeratePhysicalDevices(inst, &n, &pd);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || !n) { printf("FAIL no physical device (%d)\n", r); return 1; }

    /* display, mode, plane */
    VkDisplayPropertiesKHR dprops[4];
    n = 4;
    r = vkGetPhysicalDeviceDisplayPropertiesKHR(pd, &n, dprops);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || !n) { printf("FAIL no display (%d, %u)\n", r, n); return 1; }
    VkDisplayKHR display = dprops[0].display;
    printf("display \"%s\": %ux%u px, %ux%u mm\n", dprops[0].displayName ? dprops[0].displayName : "?",
           dprops[0].physicalResolution.width, dprops[0].physicalResolution.height,
           dprops[0].physicalDimensions.width, dprops[0].physicalDimensions.height);

    VkDisplayModePropertiesKHR mprops[8];
    n = 8;
    r = vkGetDisplayModePropertiesKHR(pd, display, &n, mprops);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || !n) { printf("FAIL no display mode (%d)\n", r); return 1; }
    VkExtent2D extent = mprops[0].parameters.visibleRegion;
    printf("mode: %ux%u at %.3f Hz\n", extent.width, extent.height, mprops[0].parameters.refreshRate / 1000.0);

    VkDisplayPlanePropertiesKHR pprops[8];
    n = 8;
    r = vkGetPhysicalDeviceDisplayPlanePropertiesKHR(pd, &n, pprops);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || !n) { printf("FAIL no display plane (%d)\n", r); return 1; }
    uint32_t plane = 0, planes = n;
    for (uint32_t i = 0; i < planes; i++) {
        VkDisplayKHR sup[4];
        uint32_t ns = 4;
        vkGetDisplayPlaneSupportedDisplaysKHR(pd, i, &ns, sup);
        for (uint32_t j = 0; j < ns; j++)
            if (sup[j] == display) { plane = i; i = planes; break; }
    }

    VkDisplaySurfaceCreateInfoKHR sci = {.sType = VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR,
                                         .displayMode = mprops[0].displayMode, .planeIndex = plane,
                                         .planeStackIndex = 0, .transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
                                         .globalAlpha = 1.0f, .alphaMode = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR,
                                         .imageExtent = extent};
    VkSurfaceKHR surface;
    CHECK(vkCreateDisplayPlaneSurfaceKHR(inst, &sci, NULL, &surface));

    /* device */
    uint32_t qn = 8;
    VkQueueFamilyProperties qf[8];
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, qf);
    uint32_t qfi = qn;
    for (uint32_t i = 0; i < qn; i++) {
        VkBool32 ok = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(pd, i, surface, &ok);
        if (ok && (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) { qfi = i; break; }
    }
    if (qfi == qn) { printf("FAIL no queue family can present to the display\n"); return 1; }
    float prio = 1.0f;
    const char* dext[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = qfi,
                                   .queueCount = 1, .pQueuePriorities = &prio};
    VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
                              .pQueueCreateInfos = &qci, .enabledExtensionCount = 1,
                              .ppEnabledExtensionNames = dext};
    VkDevice dev;
    CHECK(vkCreateDevice(pd, &dci, NULL, &dev));
    VkQueue queue;
    vkGetDeviceQueue(dev, qfi, 0, &queue);

    /* swapchain */
    VkSurfaceCapabilitiesKHR caps;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surface, &caps));
    VkSurfaceFormatKHR fmts[16];
    n = 16;
    r = vkGetPhysicalDeviceSurfaceFormatsKHR(pd, surface, &n, fmts);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || !n) { printf("FAIL no surface format (%d)\n", r); return 1; }
    VkSurfaceFormatKHR fmt = fmts[0];
    for (uint32_t i = 0; i < n; i++)
        if (fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM) fmt = fmts[i];
    if (caps.currentExtent.width != 0xffffffffu) extent = caps.currentExtent;
    uint32_t want = caps.minImageCount + 1;
    if (caps.maxImageCount && want > caps.maxImageCount) want = caps.maxImageCount;
    VkSwapchainCreateInfoKHR swci = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = surface,
                                     .minImageCount = want, .imageFormat = fmt.format,
                                     .imageColorSpace = fmt.colorSpace, .imageExtent = extent,
                                     .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                                     .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
                                     .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
                                     .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
                                     .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE};
    VkSwapchainKHR swap;
    CHECK(vkCreateSwapchainKHR(dev, &swci, NULL, &swap));
    VkImage images[MAX_IMAGES];
    uint32_t nimg = MAX_IMAGES;
    r = vkGetSwapchainImagesKHR(dev, swap, &nimg, images);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) { printf("FAIL swapchain images (%d)\n", r); return 1; }
    printf("swapchain: %u images, %ux%u, format %d\n", nimg, extent.width, extent.height, fmt.format);

    /* render pass, views, framebuffers */
    VkAttachmentDescription att = {.format = fmt.format, .samples = VK_SAMPLE_COUNT_1_BIT,
                                   .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                                   .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                   .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                   .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                   .finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
    VkAttachmentReference ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1,
                                .pColorAttachments = &ref};
    VkSubpassDependency dep = {.srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0,
                               .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
    VkRenderPassCreateInfo rpci = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1,
                                   .pAttachments = &att, .subpassCount = 1, .pSubpasses = &sub,
                                   .dependencyCount = 1, .pDependencies = &dep};
    VkRenderPass rp;
    CHECK(vkCreateRenderPass(dev, &rpci, NULL, &rp));
    VkImageView views[MAX_IMAGES];
    VkFramebuffer fbs[MAX_IMAGES];
    for (uint32_t i = 0; i < nimg; i++) {
        VkImageViewCreateInfo ivci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = images[i],
                                      .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt.format,
                                      .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        CHECK(vkCreateImageView(dev, &ivci, NULL, &views[i]));
        VkFramebufferCreateInfo fbci = {.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = rp,
                                        .attachmentCount = 1, .pAttachments = &views[i],
                                        .width = extent.width, .height = extent.height, .layers = 1};
        CHECK(vkCreateFramebuffer(dev, &fbci, NULL, &fbs[i]));
    }

    /* pipeline: the vk_tri.c triangle, viewport set per frame */
    VkShaderModuleCreateInfo smci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                     .codeSize = sizeof(tri_vert_spv), .pCode = tri_vert_spv};
    VkShaderModule vs, fs;
    CHECK(vkCreateShaderModule(dev, &smci, NULL, &vs));
    smci.codeSize = sizeof(tri_frag_spv);
    smci.pCode = tri_frag_spv;
    CHECK(vkCreateShaderModule(dev, &smci, NULL, &fs));
    VkPipelineShaderStageCreateInfo stages[2] = {
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
             .module = vs, .pName = "main"},
            {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
             .module = fs, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                 .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vps = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                             .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                 .polygonMode = VK_POLYGON_MODE_FILL,
                                                 .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                               .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState cba = {.colorWriteMask = 0xf};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                              .attachmentCount = 1, .pAttachments = &cba};
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                           .dynamicStateCount = 2, .pDynamicStates = dyn};
    VkPipelineLayoutCreateInfo plci = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(dev, &plci, NULL, &pl));
    VkGraphicsPipelineCreateInfo gpci = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2,
                                         .pStages = stages, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
                                         .pViewportState = &vps, .pRasterizationState = &rs,
                                         .pMultisampleState = &ms, .pColorBlendState = &cb,
                                         .pDynamicState = &ds, .layout = pl, .renderPass = rp};
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gpci, NULL, &pipe));

    /* one command buffer, recorded again every frame after its fence */
    VkCommandPoolCreateInfo cpci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                    .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                    .queueFamilyIndex = qfi};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(dev, &cpci, NULL, &pool));
    VkCommandBufferAllocateInfo cbai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
                                        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    VkCommandBuffer cmd;
    CHECK(vkAllocateCommandBuffers(dev, &cbai, &cmd));
    VkSemaphoreCreateInfo semci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore acquired, rendered;
    CHECK(vkCreateSemaphore(dev, &semci, NULL, &acquired));
    CHECK(vkCreateSemaphore(dev, &semci, NULL, &rendered));
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    CHECK(vkCreateFence(dev, &fci, NULL, &fence));

    uint32_t box = extent.width < extent.height ? extent.width : extent.height;
    box = box * 2 / 3;
    double t0 = 0, worst = 0, last = 0;
    for (int f = 0; f < frames; f++) {
        uint32_t idx;
        CHECK(vkAcquireNextImageKHR(dev, swap, 5000000000ull, acquired, VK_NULL_HANDLE, &idx));

        float phase = (f % 240) / 240.0f;
        VkClearValue clear = {.color = {{0.05f + 0.25f * phase, 0.05f, 0.30f - 0.25f * phase, 1.0f}}};
        VkRect2D area = {{0, 0}, extent};
        int32_t y = (int32_t)((f * 8) % (extent.height - box));
        VkViewport vp = {(extent.width - box) / 2.0f, (float)y, (float)box, (float)box, 0, 1};

        VkCommandBufferBeginInfo cbbi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                         .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        CHECK(vkBeginCommandBuffer(cmd, &cbbi));
        VkRenderPassBeginInfo rpbi = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = rp,
                                      .framebuffer = fbs[idx], .renderArea = area, .clearValueCount = 1,
                                      .pClearValues = &clear};
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdSetViewport(cmd, 0, 1, &vp);
        vkCmdSetScissor(cmd, 0, 1, &area);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRenderPass(cmd);
        CHECK(vkEndCommandBuffer(cmd));

        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1,
                           .pWaitSemaphores = &acquired, .pWaitDstStageMask = &stage, .commandBufferCount = 1,
                           .pCommandBuffers = &cmd, .signalSemaphoreCount = 1, .pSignalSemaphores = &rendered};
        CHECK(vkQueueSubmit(queue, 1, &si, fence));
        VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1,
                               .pWaitSemaphores = &rendered, .swapchainCount = 1, .pSwapchains = &swap,
                               .pImageIndices = &idx};
        CHECK(vkQueuePresentKHR(queue, &pi));
        CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 5000000000ull));
        CHECK(vkResetFences(dev, 1, &fence));

        double t = now();
        if (f == 9) t0 = t; /* the first frames include the mode set */
        if (f > 9 && t - last > worst) worst = t - last;
        last = t;
        if (f == 0) printf("first frame presented\n");
    }
    if (frames > 10)
        printf("PASS %d frames, %.2f frames per second, longest frame %.1f ms\n", frames,
               (frames - 10) / (last - t0), worst * 1000.0);
    vkDeviceWaitIdle(dev);
    return 0;
}
