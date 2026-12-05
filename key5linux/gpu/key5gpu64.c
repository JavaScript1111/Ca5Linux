/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L

#include "key5gpu64.h"
#include "key5gpu64_spirv.h"

#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Vendored Khronos Vulkan headers (Apache-2.0), see gpu/vulkan/LICENSE.txt.
 * Resolved relative to this file; the system headers are used when present. */
#if defined(__has_include)
#  if __has_include(<vulkan/vulkan.h>)
#    include <vulkan/vulkan.h>
#    define K5_HAVE_VULKAN_HEADERS 1
#  endif
#endif
#ifndef K5_HAVE_VULKAN_HEADERS
#  include "vulkan/vulkan.h"
#endif

/* --- Key5Linux GPU geometry shared with the Python desktop bridge --- */
#define K5_ATLAS_W 2048
#define K5_ATLAS_H 1024
#define K5_MAX_INSTANCES 8192
#define K5_INSTANCE_BYTES 88
#define K5_INSTANCE_UINTS 22

/* --- Tile-Based Multi-Threaded C11 SIMD 64-bit Engine constants --- */
#define TILE_SIZE        64
#define MAX_WORKERS      8
#define MAX_BINS_INITIAL 256

typedef struct {
    int* indices;
    int count;
    int cap;
} TileBin;

/* --- Vulkan function table, loaded dynamically from libvulkan.so.1 --- */
#define VK_INIT_FAIL() do { \
    fprintf(stderr, "[key5gpu64] Vulkan init failed at %s:%d\n", __func__, __LINE__); \
    return false; \
} while (0)


typedef struct {
    void* lib_vk;
    PFN_vkGetInstanceProcAddr gpa;

    PFN_vkCreateInstance vkCreateInstance;
    PFN_vkEnumeratePhysicalDevices vkEnumeratePhysicalDevices;
    PFN_vkGetPhysicalDeviceProperties vkGetPhysicalDeviceProperties;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties vkGetPhysicalDeviceQueueFamilyProperties;
    PFN_vkGetPhysicalDeviceMemoryProperties vkGetPhysicalDeviceMemoryProperties;
    PFN_vkGetPhysicalDeviceFormatProperties vkGetPhysicalDeviceFormatProperties;
    PFN_vkCreateDevice vkCreateDevice;
    PFN_vkGetDeviceProcAddr vkGetDeviceProcAddr;
    PFN_vkDestroyDevice vkDestroyDevice;
    PFN_vkDestroyInstance vkDestroyInstance;

    PFN_vkGetDeviceQueue vkGetDeviceQueue;
    PFN_vkCreateCommandPool vkCreateCommandPool;
    PFN_vkDestroyCommandPool vkDestroyCommandPool;
    PFN_vkAllocateCommandBuffers vkAllocateCommandBuffers;
    PFN_vkFreeCommandBuffers vkFreeCommandBuffers;
    PFN_vkResetCommandBuffer vkResetCommandBuffer;
    PFN_vkBeginCommandBuffer vkBeginCommandBuffer;
    PFN_vkEndCommandBuffer vkEndCommandBuffer;
    PFN_vkQueueSubmit vkQueueSubmit;
    PFN_vkDeviceWaitIdle vkDeviceWaitIdle;
    PFN_vkCreateFence vkCreateFence;
    PFN_vkDestroyFence vkDestroyFence;
    PFN_vkWaitForFences vkWaitForFences;
    PFN_vkResetFences vkResetFences;

    PFN_vkCreateBuffer vkCreateBuffer;
    PFN_vkDestroyBuffer vkDestroyBuffer;
    PFN_vkAllocateMemory vkAllocateMemory;
    PFN_vkFreeMemory vkFreeMemory;
    PFN_vkMapMemory vkMapMemory;
    PFN_vkUnmapMemory vkUnmapMemory;
    PFN_vkBindBufferMemory vkBindBufferMemory;
    PFN_vkGetBufferMemoryRequirements vkGetBufferMemoryRequirements;

    PFN_vkCreateImage vkCreateImage;
    PFN_vkDestroyImage vkDestroyImage;
    PFN_vkBindImageMemory vkBindImageMemory;
    PFN_vkGetImageMemoryRequirements vkGetImageMemoryRequirements;
    PFN_vkCreateImageView vkCreateImageView;
    PFN_vkDestroyImageView vkDestroyImageView;
    PFN_vkCreateSampler vkCreateSampler;
    PFN_vkDestroySampler vkDestroySampler;

    PFN_vkCreateRenderPass vkCreateRenderPass;
    PFN_vkDestroyRenderPass vkDestroyRenderPass;
    PFN_vkCreateFramebuffer vkCreateFramebuffer;
    PFN_vkDestroyFramebuffer vkDestroyFramebuffer;
    PFN_vkCreateShaderModule vkCreateShaderModule;
    PFN_vkDestroyShaderModule vkDestroyShaderModule;
    PFN_vkCreateDescriptorSetLayout vkCreateDescriptorSetLayout;
    PFN_vkDestroyDescriptorSetLayout vkDestroyDescriptorSetLayout;
    PFN_vkCreatePipelineLayout vkCreatePipelineLayout;
    PFN_vkDestroyPipelineLayout vkDestroyPipelineLayout;
    PFN_vkCreateGraphicsPipelines vkCreateGraphicsPipelines;
    PFN_vkDestroyPipeline vkDestroyPipeline;
    PFN_vkCreateDescriptorPool vkCreateDescriptorPool;
    PFN_vkDestroyDescriptorPool vkDestroyDescriptorPool;
    PFN_vkAllocateDescriptorSets vkAllocateDescriptorSets;
    PFN_vkUpdateDescriptorSets vkUpdateDescriptorSets;

    PFN_vkCmdPipelineBarrier vkCmdPipelineBarrier;
    PFN_vkCmdCopyImageToBuffer vkCmdCopyImageToBuffer;
    PFN_vkCmdCopyBufferToImage vkCmdCopyBufferToImage;
    PFN_vkCmdBeginRenderPass vkCmdBeginRenderPass;
    PFN_vkCmdEndRenderPass vkCmdEndRenderPass;
    PFN_vkCmdBindPipeline vkCmdBindPipeline;
    PFN_vkCmdBindDescriptorSets vkCmdBindDescriptorSets;
    PFN_vkCmdPushConstants vkCmdPushConstants;
    PFN_vkCmdDraw vkCmdDraw;
} VkFns;

struct Key5Renderer64 {
    int width;
    int height;
    bool hw_vk_ready;
    char backend_desc[160];
    double last_frame_ms;

    /* --- Hardware Vulkan backend state (64-bit RGBA16 targets) --- */
    VkFns vk;
    VkInstance instance;
    VkPhysicalDevice pdev;
    VkDevice dev;
    VkQueue queue;
    uint32_t qf;
    VkPhysicalDeviceProperties dev_props;
    VkPhysicalDeviceMemoryProperties mem_props;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkCommandBuffer cmd_upload;
    VkFence fence;
    VkFence fence_upload;

    VkRenderPass rp_main;      /* RGBA16 color target (wallpaper + UI) */
    VkRenderPass rp_resolve;   /* RGBA8 scanout target (IGN dithered) */
    VkFramebuffer fb_main;
    VkFramebuffer fb_resolve;

    VkImage t16; VkDeviceMemory t16_mem; VkImageView t16_view;
    VkImage t8;  VkDeviceMemory t8_mem;  VkImageView t8_view;

    VkSampler sampler;
    VkImage wp;  VkDeviceMemory wp_mem;  VkImageView wp_view;  bool wp_uploaded;
    VkImage atl; VkDeviceMemory atl_mem; VkImageView atl_view;

    VkBuffer inst_buf; VkDeviceMemory inst_mem; void* inst_mapped;
    VkBuffer rb8;  VkDeviceMemory rb8_mem;  void* rb8_mapped;
    VkBuffer rb16; VkDeviceMemory rb16_mem; void* rb16_mapped;

    VkDescriptorSetLayout ds_layout;
    VkDescriptorPool ds_pool;
    VkDescriptorSet ds;
    VkPipelineLayout pipe_layout;
    VkPipeline pipe_bg;
    VkPipeline pipe_ui;
    VkPipeline pipe_resolve;

    /* 64-bit RGBA16 Wallpaper & RGBA8 Glyph/Icon Atlas in host RAM for SIMD engine */
    uint16_t* wp_rgba16;
    int wp_w, wp_h;

    uint8_t* atlas_rgba8;
    int atlas_w, atlas_h;

    uint16_t* internal_hdr64; /* width * height * 4 uint16_t (64-bit per pixel) */

    /* Persistent worker thread pool + tile bins */
    int tiles_x;
    int tiles_y;
    int total_tiles;
    TileBin* bins;

    int num_threads;
    pthread_t workers[MAX_WORKERS];
    pthread_mutex_t mtx;
    pthread_cond_t cv_start;
    pthread_cond_t cv_done;
    bool shutdown_workers;
    uint64_t job_generation;
    int next_tile;
    int completed_workers;

    /* Current frame job pointers */
    const Key5Instance64* cur_instances;
    int cur_instance_count;
    uint8_t* cur_out_rgba8;
    uint16_t* cur_out_rgba16;
};

static double now_ms_monotonic(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

/* ==================================================================== */
/* ================= Vulkan hardware backend (64-bit) ================= */
/* ==================================================================== */

/* vkCreateInstance is the only truly global command; every other
 * instance-level command must be resolved through the created instance
 * (a NULL instance yields NULL from the loader). */
#define VK_LOAD_GLOBAL(field, name)                                  \
    do {                                                             \
        ctx->vk.field = (PFN_##name)ctx->vk.gpa(NULL, #name);        \
        if (!ctx->vk.field) {                                        \
            fprintf(stderr, "[key5gpu64] Vulkan: missing global %s\n", #name); \
            VK_INIT_FAIL();                                          \
        }                                                            \
    } while (0)

#define VK_LOAD_INSTANCE(field, name)                                \
    do {                                                             \
        ctx->vk.field = (PFN_##name)ctx->vk.gpa(ctx->instance, #name); \
        if (!ctx->vk.field) {                                        \
            fprintf(stderr, "[key5gpu64] Vulkan: missing instance fn %s\n", #name); \
            VK_INIT_FAIL();                                          \
        }                                                            \
    } while (0)

#define VK_LOAD_DEV(field, name)                                              \
    do {                                                                      \
        ctx->vk.field = (PFN_##name)ctx->vk.vkGetDeviceProcAddr(ctx->dev, #name); \
        if (!ctx->vk.field) {                                                 \
            fprintf(stderr, "[key5gpu64] Vulkan: missing device fn %s\n", #name); \
            VK_INIT_FAIL();                                                   \
        }                                                                     \
    } while (0)

static uint32_t vk_find_mem_type(const Key5Renderer64* ctx, uint32_t type_bits, VkMemoryPropertyFlags props) {
    const VkPhysicalDeviceMemoryProperties* mp = &ctx->mem_props;
    for (uint32_t i = 0; i < mp->memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) &&
            (mp->memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return 0xFFFFFFFFu;
}

static bool vk_make_buffer(Key5Renderer64* ctx, VkDeviceSize size, VkBufferUsageFlags usage,
                           VkMemoryPropertyFlags mem_props, VkBuffer* out_buf,
                           VkDeviceMemory* out_mem, void** out_mapped) {
    VkBufferCreateInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    if (ctx->vk.vkCreateBuffer(ctx->dev, &bi, NULL, out_buf) != VK_SUCCESS) return false;

    VkMemoryRequirements mr;
    ctx->vk.vkGetBufferMemoryRequirements(ctx->dev, *out_buf, &mr);
    uint32_t type = vk_find_mem_type(ctx, mr.memoryTypeBits, mem_props);
    if (type == 0xFFFFFFFFu) { ctx->vk.vkDestroyBuffer(ctx->dev, *out_buf, NULL); return false; }

    VkMemoryAllocateInfo ai;
    memset(&ai, 0, sizeof(ai));
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = type;
    if (ctx->vk.vkAllocateMemory(ctx->dev, &ai, NULL, out_mem) != VK_SUCCESS) {
        ctx->vk.vkDestroyBuffer(ctx->dev, *out_buf, NULL);
        return false;
    }
    if (ctx->vk.vkBindBufferMemory(ctx->dev, *out_buf, *out_mem, 0) != VK_SUCCESS) {
        ctx->vk.vkFreeMemory(ctx->dev, *out_mem, NULL);
        ctx->vk.vkDestroyBuffer(ctx->dev, *out_buf, NULL);
        return false;
    }
    if (out_mapped) {
        if (ctx->vk.vkMapMemory(ctx->dev, *out_mem, 0, size, 0, out_mapped) != VK_SUCCESS) {
            ctx->vk.vkFreeMemory(ctx->dev, *out_mem, NULL);
            ctx->vk.vkDestroyBuffer(ctx->dev, *out_buf, NULL);
            return false;
        }
    }
    return true;
}

static bool vk_make_image(Key5Renderer64* ctx, uint32_t w, uint32_t h, VkFormat format,
                          VkImageUsageFlags usage, VkImage* out_img,
                          VkDeviceMemory* out_mem, VkImageView* out_view) {
    VkImageCreateInfo ii;
    memset(&ii, 0, sizeof(ii));
    ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = format;
    ii.extent.width = w;
    ii.extent.height = h;
    ii.extent.depth = 1;
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = usage;
    ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (ctx->vk.vkCreateImage(ctx->dev, &ii, NULL, out_img) != VK_SUCCESS) return false;

    VkMemoryRequirements mr;
    ctx->vk.vkGetImageMemoryRequirements(ctx->dev, *out_img, &mr);
    uint32_t type = vk_find_mem_type(ctx, mr.memoryTypeBits, 0);
    if (type == 0xFFFFFFFFu) { ctx->vk.vkDestroyImage(ctx->dev, *out_img, NULL); return false; }

    VkMemoryAllocateInfo ai;
    memset(&ai, 0, sizeof(ai));
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = type;
    if (ctx->vk.vkAllocateMemory(ctx->dev, &ai, NULL, out_mem) != VK_SUCCESS) {
        ctx->vk.vkDestroyImage(ctx->dev, *out_img, NULL);
        return false;
    }
    if (ctx->vk.vkBindImageMemory(ctx->dev, *out_img, *out_mem, 0) != VK_SUCCESS) {
        ctx->vk.vkFreeMemory(ctx->dev, *out_mem, NULL);
        ctx->vk.vkDestroyImage(ctx->dev, *out_img, NULL);
        return false;
    }

    VkImageViewCreateInfo vi;
    memset(&vi, 0, sizeof(vi));
    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vi.image = *out_img;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vi.subresourceRange.baseMipLevel = 0;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.baseArrayLayer = 0;
    vi.subresourceRange.layerCount = 1;
    if (ctx->vk.vkCreateImageView(ctx->dev, &vi, NULL, out_view) != VK_SUCCESS) {
        ctx->vk.vkFreeMemory(ctx->dev, *out_mem, NULL);
        ctx->vk.vkDestroyImage(ctx->dev, *out_img, NULL);
        return false;
    }
    return true;
}

static VkShaderModule vk_make_shader(Key5Renderer64* ctx, const uint32_t* code, size_t bytes) {
    VkShaderModuleCreateInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    si.codeSize = bytes;
    si.pCode = code;
    VkShaderModule mod = VK_NULL_HANDLE;
    if (ctx->vk.vkCreateShaderModule(ctx->dev, &si, NULL, &mod) != VK_SUCCESS) return VK_NULL_HANDLE;
    return mod;
}

/* One-shot command submission used for image uploads. */
static bool vk_submit_upload(Key5Renderer64* ctx) {
    if (ctx->vk.vkResetFences(ctx->dev, 1, &ctx->fence_upload) != VK_SUCCESS) return false;
    if (ctx->vk.vkResetCommandBuffer(ctx->cmd_upload, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (ctx->vk.vkBeginCommandBuffer(ctx->cmd_upload, &bi) != VK_SUCCESS) return false;
    return true;
}

static bool vk_finish_upload(Key5Renderer64* ctx) {
    if (ctx->vk.vkEndCommandBuffer(ctx->cmd_upload) != VK_SUCCESS) return false;
    VkSubmitInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &ctx->cmd_upload;
    if (ctx->vk.vkQueueSubmit(ctx->queue, 1, &si, ctx->fence_upload) != VK_SUCCESS) return false;
    return ctx->vk.vkWaitForFences(ctx->dev, 1, &ctx->fence_upload, VK_TRUE, UINT64_MAX) == VK_SUCCESS;
}

static void vk_barrier(Key5Renderer64* ctx, VkImage img,
                       VkImageLayout old_layout, VkImageLayout new_layout,
                       VkPipelineStageFlags src_stage, VkAccessFlags src_access,
                       VkPipelineStageFlags dst_stage, VkAccessFlags dst_access) {
    VkImageMemoryBarrier bar;
    memset(&bar, 0, sizeof(bar));
    bar.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    bar.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bar.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bar.oldLayout = old_layout;
    bar.newLayout = new_layout;
    bar.image = img;
    bar.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    bar.subresourceRange.baseMipLevel = 0;
    bar.subresourceRange.levelCount = 1;
    bar.subresourceRange.baseArrayLayer = 0;
    bar.subresourceRange.layerCount = 1;
    bar.srcAccessMask = src_access;
    bar.dstAccessMask = dst_access;
    ctx->vk.vkCmdPipelineBarrier(ctx->cmd_upload,
                                 src_stage, dst_stage, 0,
                                 0, NULL, 0, NULL, 1, &bar);
}

/* Upload a full or partial row range of a host image into a device image. */
static bool vk_upload_rows(Key5Renderer64* ctx, VkImage img, VkFormat format,
                           uint32_t img_w, uint32_t img_h,
                           const void* pixels, uint32_t y0, uint32_t rows,
                           uint32_t texel_bytes, bool first_upload) {
    size_t upload_bytes = (size_t)img_w * (size_t)rows * texel_bytes;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    void* mapped = NULL;
    if (!vk_make_buffer(ctx, (VkDeviceSize)upload_bytes,
                        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                        &staging, &staging_mem, &mapped)) {
        return false;
    }
    memcpy(mapped, (const uint8_t*)pixels + (size_t)y0 * (size_t)img_w * texel_bytes, upload_bytes);

    bool ok = vk_submit_upload(ctx);
    if (ok) {
        VkImageLayout old_layout = first_upload ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vk_barrier(ctx, img, old_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT,
                   VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);

        VkBufferImageCopy copy;
        memset(&copy, 0, sizeof(copy));
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.mipLevel = 0;
        copy.imageSubresource.baseArrayLayer = 0;
        copy.imageSubresource.layerCount = 1;
        copy.imageOffset.x = 0;
        copy.imageOffset.y = (int32_t)y0;
        copy.imageOffset.z = 0;
        copy.imageExtent.width = img_w;
        copy.imageExtent.height = rows;
        copy.imageExtent.depth = 1;
        ctx->vk.vkCmdCopyBufferToImage(ctx->cmd_upload, staging, img,
                                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

        vk_barrier(ctx, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                   VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        (void)format;
        (void)img_h;
        ok = vk_finish_upload(ctx);
    }

    ctx->vk.vkUnmapMemory(ctx->dev, staging_mem);
    ctx->vk.vkFreeMemory(ctx->dev, staging_mem, NULL);
    ctx->vk.vkDestroyBuffer(ctx->dev, staging, NULL);
    return ok;
}

static void vk_destroy_wallpaper(Key5Renderer64* ctx) {
    if (ctx->wp_view) { ctx->vk.vkDestroyImageView(ctx->dev, ctx->wp_view, NULL); ctx->wp_view = VK_NULL_HANDLE; }
    if (ctx->wp) { ctx->vk.vkDestroyImage(ctx->dev, ctx->wp, NULL); ctx->wp = VK_NULL_HANDLE; }
    if (ctx->wp_mem) { ctx->vk.vkFreeMemory(ctx->dev, ctx->wp_mem, NULL); ctx->wp_mem = VK_NULL_HANDLE; }
    ctx->wp_uploaded = false;
}

static bool vk_create_wallpaper(Key5Renderer64* ctx, int w, int h, const uint16_t* pixels) {
    vk_destroy_wallpaper(ctx);
    if (!vk_make_image(ctx, (uint32_t)w, (uint32_t)h, VK_FORMAT_R16G16B16A16_UNORM,
                       VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                       &ctx->wp, &ctx->wp_mem, &ctx->wp_view)) {
        return false;
    }
    if (!vk_upload_rows(ctx, ctx->wp, VK_FORMAT_R16G16B16A16_UNORM,
                        (uint32_t)w, (uint32_t)h, pixels, 0, (uint32_t)h, 8, true)) {
        vk_destroy_wallpaper(ctx);
        return false;
    }

    VkDescriptorImageInfo ii;
    memset(&ii, 0, sizeof(ii));
    ii.sampler = ctx->sampler;
    ii.imageView = ctx->wp_view;
    ii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet wr;
    memset(&wr, 0, sizeof(wr));
    wr.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    wr.dstSet = ctx->ds;
    wr.dstBinding = 2;
    wr.descriptorCount = 1;
    wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wr.pImageInfo = &ii;
    ctx->vk.vkUpdateDescriptorSets(ctx->dev, 1, &wr, 0, NULL);

    ctx->wp_uploaded = true;
    return true;
}

static bool vk_write_common_descriptors(Key5Renderer64* ctx) {
    VkDescriptorBufferInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.buffer = ctx->inst_buf;
    bi.offset = 0;
    bi.range = (VkDeviceSize)K5_MAX_INSTANCES * K5_INSTANCE_BYTES;

    VkDescriptorImageInfo atlas_ii;
    memset(&atlas_ii, 0, sizeof(atlas_ii));
    atlas_ii.sampler = ctx->sampler;
    atlas_ii.imageView = ctx->atl_view;
    atlas_ii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDescriptorImageInfo hdr_ii;
    memset(&hdr_ii, 0, sizeof(hdr_ii));
    hdr_ii.sampler = ctx->sampler;
    hdr_ii.imageView = ctx->t16_view;
    hdr_ii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet writes[3];
    memset(writes, 0, sizeof(writes));
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = ctx->ds;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[0].pBufferInfo = &bi;

    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = ctx->ds;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].pImageInfo = &atlas_ii;

    writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[2].dstSet = ctx->ds;
    writes[2].dstBinding = 3;
    writes[2].descriptorCount = 1;
    writes[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[2].pImageInfo = &hdr_ii;

    ctx->vk.vkUpdateDescriptorSets(ctx->dev, 3, writes, 0, NULL);
    return true;
}

static bool vk_make_pipelines(Key5Renderer64* ctx) {
    VkPushConstantRange pc;
    memset(&pc, 0, sizeof(pc));
    pc.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pc.offset = 0;
    pc.size = 8;

    VkPipelineLayoutCreateInfo pl;
    memset(&pl, 0, sizeof(pl));
    pl.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &ctx->ds_layout;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pc;
    if (ctx->vk.vkCreatePipelineLayout(ctx->dev, &pl, NULL, &ctx->pipe_layout) != VK_SUCCESS) return false;

    VkPipelineShaderStageCreateInfo stages[2];
    memset(stages, 0, sizeof(stages));
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].pName = "main";
    stages[0].pName = "main";

    VkPipelineVertexInputStateCreateInfo vi;
    memset(&vi, 0, sizeof(vi));
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo ia;
    memset(&ia, 0, sizeof(ia));
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vs;
    memset(&vs, 0, sizeof(vs));
    vs.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vs.viewportCount = 1;
    vs.scissorCount = 1;

    VkViewport viewport;
    memset(&viewport, 0, sizeof(viewport));
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = (float)ctx->width;
    viewport.height = (float)ctx->height;
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vs.pViewports = &viewport;

    VkRect2D scissor;
    memset(&scissor, 0, sizeof(scissor));
    scissor.extent.width = (uint32_t)ctx->width;
    scissor.extent.height = (uint32_t)ctx->height;
    vs.pScissors = &scissor;

    VkPipelineRasterizationStateCreateInfo rs;
    memset(&rs, 0, sizeof(rs));
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms;
    memset(&ms, 0, sizeof(ms));
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds;
    memset(&ds, 0, sizeof(ds));
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_FALSE;
    ds.depthWriteEnable = VK_FALSE;
    ds.depthBoundsTestEnable = VK_FALSE;
    ds.stencilTestEnable = VK_FALSE;
    ds.minDepthBounds = 0.0f;
    ds.maxDepthBounds = 1.0f;

    VkPipelineColorBlendAttachmentState blend_att;
    memset(&blend_att, 0, sizeof(blend_att));
    blend_att.blendEnable = VK_TRUE;
    blend_att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_att.colorBlendOp = VK_BLEND_OP_ADD;
    blend_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_att.alphaBlendOp = VK_BLEND_OP_ADD;
    blend_att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                               VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo cb;
    memset(&cb, 0, sizeof(cb));
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &blend_att;

    /* UI pipeline: instanced SDF quads into the RGBA16 target */
    VkShaderModule ui_vs = vk_make_shader(ctx, k_spv_ui_vert, sizeof(k_spv_ui_vert));
    VkShaderModule ui_fs = vk_make_shader(ctx, k_spv_ui_frag, sizeof(k_spv_ui_frag));
    if (!ui_vs || !ui_fs) return false;
    stages[0].module = ui_vs;
    stages[1].module = ui_fs;

    VkGraphicsPipelineCreateInfo gi;
    memset(&gi, 0, sizeof(gi));
    gi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gi.stageCount = 2;
    gi.pStages = stages;
    gi.pVertexInputState = &vi;
    gi.pInputAssemblyState = &ia;
    gi.pViewportState = &vs;
    gi.pRasterizationState = &rs;
    gi.pMultisampleState = &ms;
    gi.pDepthStencilState = &ds;
    gi.pColorBlendState = &cb;
    gi.layout = ctx->pipe_layout;
    gi.renderPass = ctx->rp_main;
    gi.subpass = 0;

    bool ok = ctx->vk.vkCreateGraphicsPipelines(ctx->dev, VK_NULL_HANDLE, 1, &gi, NULL, &ctx->pipe_ui) == VK_SUCCESS;
    ctx->vk.vkDestroyShaderModule(ctx->dev, ui_vs, NULL);
    ctx->vk.vkDestroyShaderModule(ctx->dev, ui_fs, NULL);
    if (!ok) return false;

    /* Wallpaper pipeline: fullscreen triangle into the RGBA16 target (no blend) */
    VkShaderModule bg_vs = vk_make_shader(ctx, k_spv_bg_vert, sizeof(k_spv_bg_vert));
    VkShaderModule bg_fs = vk_make_shader(ctx, k_spv_bg_frag, sizeof(k_spv_bg_frag));
    if (!bg_vs || !bg_fs) return false;
    stages[0].module = bg_vs;
    stages[1].module = bg_fs;
    blend_att.blendEnable = VK_FALSE;
    gi.renderPass = ctx->rp_main;
    ok = ctx->vk.vkCreateGraphicsPipelines(ctx->dev, VK_NULL_HANDLE, 1, &gi, NULL, &ctx->pipe_bg) == VK_SUCCESS;
    ctx->vk.vkDestroyShaderModule(ctx->dev, bg_vs, NULL);
    ctx->vk.vkDestroyShaderModule(ctx->dev, bg_fs, NULL);
    if (!ok) return false;

    /* Resolve pipeline: fullscreen triangle, RGBA16 -> dithered RGBA8 (no blend) */
    VkShaderModule res_fs = vk_make_shader(ctx, k_spv_resolve_frag, sizeof(k_spv_resolve_frag));
    if (!res_fs) return false;
    {
        VkShaderModule bg_vs2 = vk_make_shader(ctx, k_spv_bg_vert, sizeof(k_spv_bg_vert));
        if (!bg_vs2) { ctx->vk.vkDestroyShaderModule(ctx->dev, res_fs, NULL); return false; }
        stages[0].module = bg_vs2;
        stages[1].module = res_fs;
        gi.renderPass = ctx->rp_resolve;
        ok = ctx->vk.vkCreateGraphicsPipelines(ctx->dev, VK_NULL_HANDLE, 1, &gi, NULL, &ctx->pipe_resolve) == VK_SUCCESS;
        ctx->vk.vkDestroyShaderModule(ctx->dev, bg_vs2, NULL);
    }
    ctx->vk.vkDestroyShaderModule(ctx->dev, res_fs, NULL);
    return ok;
}

static void vk_destroy_pipelines(Key5Renderer64* ctx) {
    if (ctx->pipe_bg) { ctx->vk.vkDestroyPipeline(ctx->dev, ctx->pipe_bg, NULL); ctx->pipe_bg = VK_NULL_HANDLE; }
    if (ctx->pipe_ui) { ctx->vk.vkDestroyPipeline(ctx->dev, ctx->pipe_ui, NULL); ctx->pipe_ui = VK_NULL_HANDLE; }
    if (ctx->pipe_resolve) { ctx->vk.vkDestroyPipeline(ctx->dev, ctx->pipe_resolve, NULL); ctx->pipe_resolve = VK_NULL_HANDLE; }
    if (ctx->pipe_layout) { ctx->vk.vkDestroyPipelineLayout(ctx->dev, ctx->pipe_layout, NULL); ctx->pipe_layout = VK_NULL_HANDLE; }
}

static bool vk_make_render_passes(Key5Renderer64* ctx) {
    /* Pass 1: wallpaper + UI into 64-bit RGBA16 */
    VkAttachmentDescription att16;
    memset(&att16, 0, sizeof(att16));
    att16.format = VK_FORMAT_R16G16B16A16_UNORM;
    att16.samples = VK_SAMPLE_COUNT_1_BIT;
    att16.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att16.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att16.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att16.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att16.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att16.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference ref16;
    memset(&ref16, 0, sizeof(ref16));
    ref16.attachment = 0;
    ref16.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkSubpassDescription sub16;
    memset(&sub16, 0, sizeof(sub16));
    sub16.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub16.colorAttachmentCount = 1;
    sub16.pColorAttachments = &ref16;

    VkSubpassDependency dep16;
    memset(&dep16, 0, sizeof(dep16));
    dep16.srcSubpass = 0;
    dep16.dstSubpass = VK_SUBPASS_EXTERNAL;
    dep16.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep16.dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dep16.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep16.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dep16.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    VkRenderPassCreateInfo rp16;
    memset(&rp16, 0, sizeof(rp16));
    rp16.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rp16.attachmentCount = 1;
    rp16.pAttachments = &att16;
    rp16.subpassCount = 1;
    rp16.pSubpasses = &sub16;
    rp16.dependencyCount = 1;
    rp16.pDependencies = &dep16;
    if (ctx->vk.vkCreateRenderPass(ctx->dev, &rp16, NULL, &ctx->rp_main) != VK_SUCCESS) return false;

    /* Pass 2: resolve + IGN dither into RGBA8 scanout */
    VkAttachmentDescription att8;
    memset(&att8, 0, sizeof(att8));
    att8.format = VK_FORMAT_R8G8B8A8_UNORM;
    att8.samples = VK_SAMPLE_COUNT_1_BIT;
    att8.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att8.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att8.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att8.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att8.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att8.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference ref8;
    memset(&ref8, 0, sizeof(ref8));
    ref8.attachment = 0;
    ref8.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkSubpassDescription sub8;
    memset(&sub8, 0, sizeof(sub8));
    sub8.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub8.colorAttachmentCount = 1;
    sub8.pColorAttachments = &ref8;

    VkSubpassDependency dep8;
    memset(&dep8, 0, sizeof(dep8));
    dep8.srcSubpass = 0;
    dep8.dstSubpass = VK_SUBPASS_EXTERNAL;
    dep8.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep8.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    dep8.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dep8.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    dep8.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    VkRenderPassCreateInfo rp8;
    memset(&rp8, 0, sizeof(rp8));
    rp8.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rp8.attachmentCount = 1;
    rp8.pAttachments = &att8;
    rp8.subpassCount = 1;
    rp8.pSubpasses = &sub8;
    rp8.dependencyCount = 1;
    rp8.pDependencies = &dep8;
    return ctx->vk.vkCreateRenderPass(ctx->dev, &rp8, NULL, &ctx->rp_resolve) == VK_SUCCESS;
}

static bool vk_make_targets(Key5Renderer64* ctx) {
    if (!vk_make_image(ctx, (uint32_t)ctx->width, (uint32_t)ctx->height,
                       VK_FORMAT_R16G16B16A16_UNORM,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                       &ctx->t16, &ctx->t16_mem, &ctx->t16_view)) return false;
    if (!vk_make_image(ctx, (uint32_t)ctx->width, (uint32_t)ctx->height,
                       VK_FORMAT_R8G8B8A8_UNORM,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                       &ctx->t8, &ctx->t8_mem, &ctx->t8_view)) return false;

    VkFramebufferCreateInfo fi;
    memset(&fi, 0, sizeof(fi));
    fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fi.renderPass = ctx->rp_main;
    fi.attachmentCount = 1;
    fi.pAttachments = &ctx->t16_view;
    fi.width = (uint32_t)ctx->width;
    fi.height = (uint32_t)ctx->height;
    fi.layers = 1;
    if (ctx->vk.vkCreateFramebuffer(ctx->dev, &fi, NULL, &ctx->fb_main) != VK_SUCCESS) return false;

    memset(&fi, 0, sizeof(fi));
    fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fi.renderPass = ctx->rp_resolve;
    fi.attachmentCount = 1;
    fi.pAttachments = &ctx->t8_view;
    fi.width = (uint32_t)ctx->width;
    fi.height = (uint32_t)ctx->height;
    fi.layers = 1;
    return ctx->vk.vkCreateFramebuffer(ctx->dev, &fi, NULL, &ctx->fb_resolve) == VK_SUCCESS;
}

static void vk_destroy_targets(Key5Renderer64* ctx) {
    if (ctx->fb_main) { ctx->vk.vkDestroyFramebuffer(ctx->dev, ctx->fb_main, NULL); ctx->fb_main = VK_NULL_HANDLE; }
    if (ctx->fb_resolve) { ctx->vk.vkDestroyFramebuffer(ctx->dev, ctx->fb_resolve, NULL); ctx->fb_resolve = VK_NULL_HANDLE; }
    if (ctx->t16_view) { ctx->vk.vkDestroyImageView(ctx->dev, ctx->t16_view, NULL); ctx->t16_view = VK_NULL_HANDLE; }
    if (ctx->t16) { ctx->vk.vkDestroyImage(ctx->dev, ctx->t16, NULL); ctx->t16 = VK_NULL_HANDLE; }
    if (ctx->t16_mem) { ctx->vk.vkFreeMemory(ctx->dev, ctx->t16_mem, NULL); ctx->t16_mem = VK_NULL_HANDLE; }
    if (ctx->t8_view) { ctx->vk.vkDestroyImageView(ctx->dev, ctx->t8_view, NULL); ctx->t8_view = VK_NULL_HANDLE; }
    if (ctx->t8) { ctx->vk.vkDestroyImage(ctx->dev, ctx->t8, NULL); ctx->t8 = VK_NULL_HANDLE; }
    if (ctx->t8_mem) { ctx->vk.vkFreeMemory(ctx->dev, ctx->t8_mem, NULL); ctx->t8_mem = VK_NULL_HANDLE; }
}

static void vk_teardown(Key5Renderer64* ctx) {
    if (!ctx->instance && !ctx->dev && !ctx->vk.lib_vk) return;
    VkFns* k = &ctx->vk;
    if (ctx->dev && k->vkDeviceWaitIdle) k->vkDeviceWaitIdle(ctx->dev);

    vk_destroy_pipelines(ctx);
    if (ctx->ds_pool) { k->vkDestroyDescriptorPool(ctx->dev, ctx->ds_pool, NULL); ctx->ds_pool = VK_NULL_HANDLE; }
    if (ctx->ds_layout) { k->vkDestroyDescriptorSetLayout(ctx->dev, ctx->ds_layout, NULL); ctx->ds_layout = VK_NULL_HANDLE; }
    vk_destroy_targets(ctx);
    vk_destroy_wallpaper(ctx);
    if (ctx->atl_view) { k->vkDestroyImageView(ctx->dev, ctx->atl_view, NULL); ctx->atl_view = VK_NULL_HANDLE; }
    if (ctx->atl) { k->vkDestroyImage(ctx->dev, ctx->atl, NULL); ctx->atl = VK_NULL_HANDLE; }
    if (ctx->atl_mem) { k->vkFreeMemory(ctx->dev, ctx->atl_mem, NULL); ctx->atl_mem = VK_NULL_HANDLE; }
    if (ctx->sampler) { k->vkDestroySampler(ctx->dev, ctx->sampler, NULL); ctx->sampler = VK_NULL_HANDLE; }
    if (ctx->rp_main) { k->vkDestroyRenderPass(ctx->dev, ctx->rp_main, NULL); ctx->rp_main = VK_NULL_HANDLE; }
    if (ctx->rp_resolve) { k->vkDestroyRenderPass(ctx->dev, ctx->rp_resolve, NULL); ctx->rp_resolve = VK_NULL_HANDLE; }

    if (ctx->inst_mapped) { k->vkUnmapMemory(ctx->dev, ctx->inst_mem); ctx->inst_mapped = NULL; }
    if (ctx->inst_buf) { k->vkDestroyBuffer(ctx->dev, ctx->inst_buf, NULL); ctx->inst_buf = VK_NULL_HANDLE; }
    if (ctx->inst_mem) { k->vkFreeMemory(ctx->dev, ctx->inst_mem, NULL); ctx->inst_mem = VK_NULL_HANDLE; }
    if (ctx->rb8_mapped) { k->vkUnmapMemory(ctx->dev, ctx->rb8_mem); ctx->rb8_mapped = NULL; }
    if (ctx->rb8) { k->vkDestroyBuffer(ctx->dev, ctx->rb8, NULL); ctx->rb8 = VK_NULL_HANDLE; }
    if (ctx->rb8_mem) { k->vkFreeMemory(ctx->dev, ctx->rb8_mem, NULL); ctx->rb8_mem = VK_NULL_HANDLE; }
    if (ctx->rb16_mapped) { k->vkUnmapMemory(ctx->dev, ctx->rb16_mem); ctx->rb16_mapped = NULL; }
    if (ctx->rb16) { k->vkDestroyBuffer(ctx->dev, ctx->rb16, NULL); ctx->rb16 = VK_NULL_HANDLE; }
    if (ctx->rb16_mem) { k->vkFreeMemory(ctx->dev, ctx->rb16_mem, NULL); ctx->rb16_mem = VK_NULL_HANDLE; }

    if (ctx->fence) { k->vkDestroyFence(ctx->dev, ctx->fence, NULL); ctx->fence = VK_NULL_HANDLE; }
    if (ctx->fence_upload) { k->vkDestroyFence(ctx->dev, ctx->fence_upload, NULL); ctx->fence_upload = VK_NULL_HANDLE; }
    if (ctx->cmd) { k->vkFreeCommandBuffers(ctx->dev, ctx->pool, 1, &ctx->cmd); ctx->cmd = VK_NULL_HANDLE; }
    if (ctx->cmd_upload) { k->vkFreeCommandBuffers(ctx->dev, ctx->pool, 1, &ctx->cmd_upload); ctx->cmd_upload = VK_NULL_HANDLE; }
    if (ctx->pool) { k->vkDestroyCommandPool(ctx->dev, ctx->pool, NULL); ctx->pool = VK_NULL_HANDLE; }
    if (ctx->dev && k->vkDestroyDevice) {
        k->vkDestroyDevice(ctx->dev, NULL);
        ctx->dev = VK_NULL_HANDLE;
    }
    if (ctx->instance && k->vkDestroyInstance) {
        k->vkDestroyInstance(ctx->instance, NULL);
        ctx->instance = VK_NULL_HANDLE;
    }
    if (ctx->vk.lib_vk) { dlclose(ctx->vk.lib_vk); ctx->vk.lib_vk = NULL; }
    ctx->hw_vk_ready = false;
}

static bool vk_supports_formats(Key5Renderer64* ctx) {
    VkFormatProperties fp;
    ctx->vk.vkGetPhysicalDeviceFormatProperties(ctx->pdev, VK_FORMAT_R16G16B16A16_UNORM, &fp);
    if ((fp.optimalTilingFeatures & (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) !=
        (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) return false;
    ctx->vk.vkGetPhysicalDeviceFormatProperties(ctx->pdev, VK_FORMAT_R8G8B8A8_UNORM, &fp);
    if ((fp.optimalTilingFeatures & (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) !=
        (VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) return false;
    return true;
}

static bool try_init_hw_vk(Key5Renderer64* ctx) {
    VkFns* k = &ctx->vk;
    bool dbg = getenv("KEY5_VK_DEBUG") != NULL;
    if (dbg) fprintf(stderr, "[key5gpu64] try_init_hw_vk enter\n");

    k->lib_vk = dlopen("libvulkan.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (!k->lib_vk) k->lib_vk = dlopen("libvulkan.so", RTLD_LAZY | RTLD_LOCAL);
    if (!k->lib_vk) VK_INIT_FAIL();
    k->gpa = (PFN_vkGetInstanceProcAddr)dlsym(k->lib_vk, "vkGetInstanceProcAddr");
    if (!k->gpa) VK_INIT_FAIL();

    VK_LOAD_GLOBAL(vkCreateInstance, vkCreateInstance);

    VkApplicationInfo app;
    memset(&app, 0, sizeof(app));
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "Key5GPU-64";
    app.pEngineName = "Key5GPU-64";
    app.apiVersion = VK_API_VERSION_1_0;

    VkInstanceCreateInfo ii;
    memset(&ii, 0, sizeof(ii));
    ii.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ii.pApplicationInfo = &app;
    if (k->vkCreateInstance(&ii, NULL, &ctx->instance) != VK_SUCCESS) VK_INIT_FAIL();

    VK_LOAD_INSTANCE(vkEnumeratePhysicalDevices, vkEnumeratePhysicalDevices);
    VK_LOAD_INSTANCE(vkGetPhysicalDeviceProperties, vkGetPhysicalDeviceProperties);
    VK_LOAD_INSTANCE(vkGetPhysicalDeviceQueueFamilyProperties, vkGetPhysicalDeviceQueueFamilyProperties);
    VK_LOAD_INSTANCE(vkGetPhysicalDeviceMemoryProperties, vkGetPhysicalDeviceMemoryProperties);
    VK_LOAD_INSTANCE(vkGetPhysicalDeviceFormatProperties, vkGetPhysicalDeviceFormatProperties);
    VK_LOAD_INSTANCE(vkCreateDevice, vkCreateDevice);
    VK_LOAD_INSTANCE(vkGetDeviceProcAddr, vkGetDeviceProcAddr);
    VK_LOAD_INSTANCE(vkDestroyDevice, vkDestroyDevice);
    VK_LOAD_INSTANCE(vkDestroyInstance, vkDestroyInstance);

    uint32_t n_dev = 0;
    if (k->vkEnumeratePhysicalDevices(ctx->instance, &n_dev, NULL) != VK_SUCCESS || n_dev == 0) VK_INIT_FAIL();
    VkPhysicalDevice* devs = (VkPhysicalDevice*)malloc(sizeof(VkPhysicalDevice) * n_dev);
    if (!devs) VK_INIT_FAIL();
    if (k->vkEnumeratePhysicalDevices(ctx->instance, &n_dev, devs) != VK_SUCCESS) { free(devs); VK_INIT_FAIL(); }

    bool found = false;
    for (uint32_t d = 0; d < n_dev && !found; ++d) {
        ctx->pdev = devs[d];
        k->vkGetPhysicalDeviceProperties(ctx->pdev, &ctx->dev_props);
        k->vkGetPhysicalDeviceMemoryProperties(ctx->pdev, &ctx->mem_props);
        if (!vk_supports_formats(ctx)) continue;

        uint32_t n_qf = 0;
        k->vkGetPhysicalDeviceQueueFamilyProperties(ctx->pdev, &n_qf, NULL);
        if (n_qf == 0) continue;
        VkQueueFamilyProperties* qf_props = (VkQueueFamilyProperties*)malloc(sizeof(VkQueueFamilyProperties) * n_qf);
        if (!qf_props) continue;
        k->vkGetPhysicalDeviceQueueFamilyProperties(ctx->pdev, &n_qf, qf_props);
        for (uint32_t q = 0; q < n_qf; ++q) {
            if (qf_props[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                ctx->qf = q;
                found = true;
                break;
            }
        }
        free(qf_props);
    }
    free(devs);
    if (!found) VK_INIT_FAIL();

    float priority = 1.0f;
    VkDeviceQueueCreateInfo qi;
    memset(&qi, 0, sizeof(qi));
    qi.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qi.queueFamilyIndex = ctx->qf;
    qi.queueCount = 1;
    qi.pQueuePriorities = &priority;

    VkDeviceCreateInfo di;
    memset(&di, 0, sizeof(di));
    di.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    di.queueCreateInfoCount = 1;
    di.pQueueCreateInfos = &qi;
    if (k->vkCreateDevice(ctx->pdev, &di, NULL, &ctx->dev) != VK_SUCCESS) VK_INIT_FAIL();

    VK_LOAD_DEV(vkGetDeviceQueue, vkGetDeviceQueue);
    VK_LOAD_DEV(vkCreateCommandPool, vkCreateCommandPool);
    VK_LOAD_DEV(vkDestroyCommandPool, vkDestroyCommandPool);
    VK_LOAD_DEV(vkAllocateCommandBuffers, vkAllocateCommandBuffers);
    VK_LOAD_DEV(vkFreeCommandBuffers, vkFreeCommandBuffers);
    VK_LOAD_DEV(vkResetCommandBuffer, vkResetCommandBuffer);
    VK_LOAD_DEV(vkBeginCommandBuffer, vkBeginCommandBuffer);
    VK_LOAD_DEV(vkEndCommandBuffer, vkEndCommandBuffer);
    VK_LOAD_DEV(vkQueueSubmit, vkQueueSubmit);
    VK_LOAD_DEV(vkDeviceWaitIdle, vkDeviceWaitIdle);
    VK_LOAD_DEV(vkCreateFence, vkCreateFence);
    VK_LOAD_DEV(vkDestroyFence, vkDestroyFence);
    VK_LOAD_DEV(vkWaitForFences, vkWaitForFences);
    VK_LOAD_DEV(vkResetFences, vkResetFences);
    VK_LOAD_DEV(vkCreateBuffer, vkCreateBuffer);
    VK_LOAD_DEV(vkDestroyBuffer, vkDestroyBuffer);
    VK_LOAD_DEV(vkAllocateMemory, vkAllocateMemory);
    VK_LOAD_DEV(vkFreeMemory, vkFreeMemory);
    VK_LOAD_DEV(vkMapMemory, vkMapMemory);
    VK_LOAD_DEV(vkUnmapMemory, vkUnmapMemory);
    VK_LOAD_DEV(vkBindBufferMemory, vkBindBufferMemory);
    VK_LOAD_DEV(vkGetBufferMemoryRequirements, vkGetBufferMemoryRequirements);
    VK_LOAD_DEV(vkCreateImage, vkCreateImage);
    VK_LOAD_DEV(vkDestroyImage, vkDestroyImage);
    VK_LOAD_DEV(vkBindImageMemory, vkBindImageMemory);
    VK_LOAD_DEV(vkGetImageMemoryRequirements, vkGetImageMemoryRequirements);
    VK_LOAD_DEV(vkCreateImageView, vkCreateImageView);
    VK_LOAD_DEV(vkDestroyImageView, vkDestroyImageView);
    VK_LOAD_DEV(vkCreateSampler, vkCreateSampler);
    VK_LOAD_DEV(vkDestroySampler, vkDestroySampler);
    VK_LOAD_DEV(vkCreateRenderPass, vkCreateRenderPass);
    VK_LOAD_DEV(vkDestroyRenderPass, vkDestroyRenderPass);
    VK_LOAD_DEV(vkCreateFramebuffer, vkCreateFramebuffer);
    VK_LOAD_DEV(vkDestroyFramebuffer, vkDestroyFramebuffer);
    VK_LOAD_DEV(vkCreateShaderModule, vkCreateShaderModule);
    VK_LOAD_DEV(vkDestroyShaderModule, vkDestroyShaderModule);
    VK_LOAD_DEV(vkCreateDescriptorSetLayout, vkCreateDescriptorSetLayout);
    VK_LOAD_DEV(vkDestroyDescriptorSetLayout, vkDestroyDescriptorSetLayout);
    VK_LOAD_DEV(vkCreatePipelineLayout, vkCreatePipelineLayout);
    VK_LOAD_DEV(vkDestroyPipelineLayout, vkDestroyPipelineLayout);
    VK_LOAD_DEV(vkCreateGraphicsPipelines, vkCreateGraphicsPipelines);
    VK_LOAD_DEV(vkDestroyPipeline, vkDestroyPipeline);
    VK_LOAD_DEV(vkCreateDescriptorPool, vkCreateDescriptorPool);
    VK_LOAD_DEV(vkDestroyDescriptorPool, vkDestroyDescriptorPool);
    VK_LOAD_DEV(vkAllocateDescriptorSets, vkAllocateDescriptorSets);
    VK_LOAD_DEV(vkUpdateDescriptorSets, vkUpdateDescriptorSets);
    VK_LOAD_DEV(vkCmdPipelineBarrier, vkCmdPipelineBarrier);
    VK_LOAD_DEV(vkCmdCopyImageToBuffer, vkCmdCopyImageToBuffer);
    VK_LOAD_DEV(vkCmdCopyBufferToImage, vkCmdCopyBufferToImage);
    VK_LOAD_DEV(vkCmdBeginRenderPass, vkCmdBeginRenderPass);
    VK_LOAD_DEV(vkCmdEndRenderPass, vkCmdEndRenderPass);
    VK_LOAD_DEV(vkCmdBindPipeline, vkCmdBindPipeline);
    VK_LOAD_DEV(vkCmdBindDescriptorSets, vkCmdBindDescriptorSets);
    VK_LOAD_DEV(vkCmdPushConstants, vkCmdPushConstants);
    VK_LOAD_DEV(vkCmdDraw, vkCmdDraw);

    k->vkGetDeviceQueue(ctx->dev, ctx->qf, 0, &ctx->queue);
    if (!ctx->queue) VK_INIT_FAIL();

    VkCommandPoolCreateInfo pi;
    memset(&pi, 0, sizeof(pi));
    pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pi.queueFamilyIndex = ctx->qf;
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    if (k->vkCreateCommandPool(ctx->dev, &pi, NULL, &ctx->pool) != VK_SUCCESS) VK_INIT_FAIL();

    VkCommandBufferAllocateInfo ai;
    memset(&ai, 0, sizeof(ai));
    ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ai.commandPool = ctx->pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    if (k->vkAllocateCommandBuffers(ctx->dev, &ai, &ctx->cmd) != VK_SUCCESS) VK_INIT_FAIL();
    if (k->vkAllocateCommandBuffers(ctx->dev, &ai, &ctx->cmd_upload) != VK_SUCCESS) VK_INIT_FAIL();

    VkFenceCreateInfo fe;
    memset(&fe, 0, sizeof(fe));
    fe.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (k->vkCreateFence(ctx->dev, &fe, NULL, &ctx->fence) != VK_SUCCESS) VK_INIT_FAIL();
    if (k->vkCreateFence(ctx->dev, &fe, NULL, &ctx->fence_upload) != VK_SUCCESS) VK_INIT_FAIL();

    if (!vk_make_render_passes(ctx)) VK_INIT_FAIL();
    if (!vk_make_targets(ctx)) VK_INIT_FAIL();

    /* Shared linear/clamp sampler */
    VkSamplerCreateInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = VK_FILTER_LINEAR;
    si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0.0f;
    if (k->vkCreateSampler(ctx->dev, &si, NULL, &ctx->sampler) != VK_SUCCESS) VK_INIT_FAIL();

    /* Empty RGBA8 glyph/icon atlas at the fixed bridge size */
    if (!vk_make_image(ctx, K5_ATLAS_W, K5_ATLAS_H, VK_FORMAT_R8G8B8A8_UNORM,
                       VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                       &ctx->atl, &ctx->atl_mem, &ctx->atl_view)) VK_INIT_FAIL();
    {
        size_t zero_bytes = (size_t)K5_ATLAS_W * K5_ATLAS_H * 4;
        void* zeros = calloc(1, zero_bytes);
        if (!zeros) VK_INIT_FAIL();
        bool ok = vk_upload_rows(ctx, ctx->atl, VK_FORMAT_R8G8B8A8_UNORM,
                                 K5_ATLAS_W, K5_ATLAS_H, zeros, 0, K5_ATLAS_H, 4, true);
        free(zeros);
        if (!ok) VK_INIT_FAIL();
    }

    /* Host-visible instance SSBO (Key5Instance64 stream) */
    if (!vk_make_buffer(ctx, (VkDeviceSize)K5_MAX_INSTANCES * K5_INSTANCE_BYTES,
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                        &ctx->inst_buf, &ctx->inst_mem, &ctx->inst_mapped)) VK_INIT_FAIL();

    /* Host-visible readback buffers */
    size_t rb8_bytes = (size_t)ctx->width * (size_t)ctx->height * 4;
    size_t rb16_bytes = (size_t)ctx->width * (size_t)ctx->height * 8;
    if (!vk_make_buffer(ctx, (VkDeviceSize)rb8_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                        &ctx->rb8, &ctx->rb8_mem, &ctx->rb8_mapped)) VK_INIT_FAIL();
    if (!vk_make_buffer(ctx, (VkDeviceSize)rb16_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                        &ctx->rb16, &ctx->rb16_mem, &ctx->rb16_mapped)) VK_INIT_FAIL();

    /* Descriptor set: SSBO + atlas + wallpaper + RGBA16 frame */
    VkDescriptorSetLayoutBinding bindings[4];
    memset(bindings, 0, sizeof(bindings));
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[2].binding = 2;
    bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[2].descriptorCount = 1;
    bindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[3].binding = 3;
    bindings[3].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[3].descriptorCount = 1;
    bindings[3].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo dl;
    memset(&dl, 0, sizeof(dl));
    dl.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dl.bindingCount = 4;
    dl.pBindings = bindings;
    if (k->vkCreateDescriptorSetLayout(ctx->dev, &dl, NULL, &ctx->ds_layout) != VK_SUCCESS) VK_INIT_FAIL();

    VkDescriptorPoolSize pool_sizes[2];
    memset(pool_sizes, 0, sizeof(pool_sizes));
    pool_sizes[0].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    pool_sizes[0].descriptorCount = 1;
    pool_sizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    pool_sizes[1].descriptorCount = 3;

    VkDescriptorPoolCreateInfo dpi;
    memset(&dpi, 0, sizeof(dpi));
    dpi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpi.maxSets = 1;
    dpi.poolSizeCount = 2;
    dpi.pPoolSizes = pool_sizes;
    if (k->vkCreateDescriptorPool(ctx->dev, &dpi, NULL, &ctx->ds_pool) != VK_SUCCESS) VK_INIT_FAIL();

    VkDescriptorSetAllocateInfo dsi;
    memset(&dsi, 0, sizeof(dsi));
    dsi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsi.descriptorPool = ctx->ds_pool;
    dsi.descriptorSetCount = 1;
    dsi.pSetLayouts = &ctx->ds_layout;
    if (k->vkAllocateDescriptorSets(ctx->dev, &dsi, &ctx->ds) != VK_SUCCESS) VK_INIT_FAIL();

    if (!vk_write_common_descriptors(ctx)) VK_INIT_FAIL();
    if (!vk_make_pipelines(ctx)) VK_INIT_FAIL();

    ctx->hw_vk_ready = true;
    if (dbg) fprintf(stderr, "[key5gpu64] Vulkan backend ready\n");
    {
        char trimmed[96];
        size_t n = strlen(ctx->dev_props.deviceName);
        if (n >= sizeof(trimmed)) n = sizeof(trimmed) - 1;
        memcpy(trimmed, ctx->dev_props.deviceName, n);
        trimmed[n] = '\0';
        snprintf(ctx->backend_desc, sizeof(ctx->backend_desc),
                 "Key5GPU-64 Vulkan 1.0 (%s) | 64-bit RGBA16", trimmed);
    }
    return true;
}

static void vk_render_frame(
    Key5Renderer64* ctx,
    const Key5Instance64* instances,
    int instance_count,
    uint8_t* out_scanout_rgba8,
    uint16_t* out_hdr_rgba16
) {
    VkFns* k = &ctx->vk;
    if (k->vkResetFences(ctx->dev, 1, &ctx->fence) != VK_SUCCESS) { ctx->hw_vk_ready = false; return; }
    if (k->vkResetCommandBuffer(ctx->cmd, 0) != VK_SUCCESS) { ctx->hw_vk_ready = false; return; }

    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (k->vkBeginCommandBuffer(ctx->cmd, &bi) != VK_SUCCESS) { ctx->hw_vk_ready = false; return; }

    /* Pass 1: 64-bit RGBA16 wallpaper + instanced SDF UI */
    VkClearValue clear;
    memset(&clear, 0, sizeof(clear));
    clear.color.float32[0] = 0.066f;
    clear.color.float32[1] = 0.066f;
    clear.color.float32[2] = 0.078f;
    clear.color.float32[3] = 1.0f;

    VkRenderPassBeginInfo rp;
    memset(&rp, 0, sizeof(rp));
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp.renderPass = ctx->rp_main;
    rp.framebuffer = ctx->fb_main;
    rp.renderArea.extent.width = (uint32_t)ctx->width;
    rp.renderArea.extent.height = (uint32_t)ctx->height;
    rp.clearValueCount = 1;
    rp.pClearValues = &clear;
    k->vkCmdBeginRenderPass(ctx->cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);

    if (ctx->wp_uploaded) {
        k->vkCmdBindPipeline(ctx->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx->pipe_bg);
        k->vkCmdBindDescriptorSets(ctx->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx->pipe_layout,
                                   0, 1, &ctx->ds, 0, NULL);
        k->vkCmdDraw(ctx->cmd, 3, 1, 0, 0);
    }

    if (instance_count > K5_MAX_INSTANCES) instance_count = K5_MAX_INSTANCES;
    if (instances && instance_count > 0) {
        memcpy(ctx->inst_mapped, instances, (size_t)instance_count * K5_INSTANCE_BYTES);
        k->vkCmdBindPipeline(ctx->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx->pipe_ui);
        k->vkCmdBindDescriptorSets(ctx->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx->pipe_layout,
                                   0, 1, &ctx->ds, 0, NULL);
        float screen[2] = { (float)ctx->width, (float)ctx->height };
        k->vkCmdPushConstants(ctx->cmd, ctx->pipe_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 8, screen);
        k->vkCmdDraw(ctx->cmd, 6, (uint32_t)instance_count, 0, 0);
    }
    k->vkCmdEndRenderPass(ctx->cmd);

    /* t16: color attachment -> shader read (for the resolve pass) */
    {
        VkImageMemoryBarrier bar;
        memset(&bar, 0, sizeof(bar));
        bar.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        bar.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bar.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bar.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        bar.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        bar.image = ctx->t16;
        bar.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        bar.subresourceRange.levelCount = 1;
        bar.subresourceRange.layerCount = 1;
        bar.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        bar.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        k->vkCmdPipelineBarrier(ctx->cmd,
                                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                0, 0, NULL, 0, NULL, 1, &bar);
    }

    /* Pass 2: resolve 64-bit RGBA16 -> IGN-dithered RGBA8 */
    memset(&rp, 0, sizeof(rp));
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp.renderPass = ctx->rp_resolve;
    rp.framebuffer = ctx->fb_resolve;
    rp.renderArea.extent.width = (uint32_t)ctx->width;
    rp.renderArea.extent.height = (uint32_t)ctx->height;
    k->vkCmdBeginRenderPass(ctx->cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    k->vkCmdBindPipeline(ctx->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx->pipe_resolve);
    k->vkCmdBindDescriptorSets(ctx->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx->pipe_layout,
                               0, 1, &ctx->ds, 0, NULL);
    k->vkCmdDraw(ctx->cmd, 3, 1, 0, 0);
    k->vkCmdEndRenderPass(ctx->cmd);

    /* Readback barriers: both targets -> transfer source */
    {
        VkImageMemoryBarrier bars[2];
        memset(bars, 0, sizeof(bars));
        bars[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        bars[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bars[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bars[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        bars[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        bars[0].image = ctx->t16;
        bars[0].subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        bars[0].subresourceRange.levelCount = 1;
        bars[0].subresourceRange.layerCount = 1;
        bars[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        bars[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

        bars[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        bars[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bars[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bars[1].oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        bars[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        bars[1].image = ctx->t8;
        bars[1].subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        bars[1].subresourceRange.levelCount = 1;
        bars[1].subresourceRange.layerCount = 1;
        bars[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        bars[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        k->vkCmdPipelineBarrier(ctx->cmd,
                                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                VK_PIPELINE_STAGE_TRANSFER_BIT,
                                0, 0, NULL, 0, NULL, 2, bars);
    }

    if (out_hdr_rgba16) {
        VkBufferImageCopy copy;
        memset(&copy, 0, sizeof(copy));
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.layerCount = 1;
        copy.imageExtent.width = (uint32_t)ctx->width;
        copy.imageExtent.height = (uint32_t)ctx->height;
        copy.imageExtent.depth = 1;
        k->vkCmdCopyImageToBuffer(ctx->cmd, ctx->t16, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  ctx->rb16, 1, &copy);
    }
    if (out_scanout_rgba8) {
        VkBufferImageCopy copy;
        memset(&copy, 0, sizeof(copy));
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.layerCount = 1;
        copy.imageExtent.width = (uint32_t)ctx->width;
        copy.imageExtent.height = (uint32_t)ctx->height;
        copy.imageExtent.depth = 1;
        k->vkCmdCopyImageToBuffer(ctx->cmd, ctx->t8, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  ctx->rb8, 1, &copy);
    }

    if (k->vkEndCommandBuffer(ctx->cmd) != VK_SUCCESS) { ctx->hw_vk_ready = false; return; }
    VkSubmitInfo si;
    memset(&si, 0, sizeof(si));
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &ctx->cmd;
    if (k->vkQueueSubmit(ctx->queue, 1, &si, ctx->fence) != VK_SUCCESS) { ctx->hw_vk_ready = false; return; }
    if (k->vkWaitForFences(ctx->dev, 1, &ctx->fence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) { ctx->hw_vk_ready = false; return; }

    if (out_hdr_rgba16) {
        memcpy(out_hdr_rgba16, ctx->rb16_mapped, (size_t)ctx->width * (size_t)ctx->height * 8);
    }
    if (out_scanout_rgba8) {
        memcpy(out_scanout_rgba8, ctx->rb8_mapped, (size_t)ctx->width * (size_t)ctx->height * 4);
    }
}

/* --- Analytical SDF + 64-bit RGBA16 Tile Rasterizer --- */
static inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline float sd_round_box(float px, float py, float bx, float by, float r) {
    float qx = fabsf(px) - bx + r;
    float qy = fabsf(py) - by + r;
    float mx = qx > 0.0f ? qx : 0.0f;
    float my = qy > 0.0f ? qy : 0.0f;
    float outside = sqrtf(mx * mx + my * my);
    float inside = (qx > qy ? qx : qy);
    if (inside > 0.0f) inside = 0.0f;
    return inside + outside - r;
}

static void render_single_tile_64(Key5Renderer64* ctx, int tile_idx) {
    int tx = tile_idx % ctx->tiles_x;
    int ty = tile_idx / ctx->tiles_x;
    int x0 = tx * TILE_SIZE;
    int y0 = ty * TILE_SIZE;
    int x1 = x0 + TILE_SIZE;
    int y1 = y0 + TILE_SIZE;
    if (x1 > ctx->width) x1 = ctx->width;
    if (y1 > ctx->height) y1 = ctx->height;
    int tw = x1 - x0;
    int th = y1 - y0;

    /* L1-cache-resident 64-bit RGBA16 tile buffer (64 * 64 * 8 = 32 KB, 8-byte aligned!) */
    _Alignas(16) uint16_t tile64[TILE_SIZE * TILE_SIZE * 4];
    const TileBin* bin = &ctx->bins[tile_idx];

    /* TBDR Opaque Occlusion Culling: scan front-to-back to find the topmost opaque box covering this entire tile */
    int start_bi = 0;
    for (int bi = bin->count - 1; bi >= 0; --bi) {
        const Key5Instance64* inst = &ctx->cur_instances[bin->indices[bi]];
        if (inst->kind == KEY5_PRIM_BOX && inst->top_rgba[3] == 65535u && inst->bot_rgba[3] == 65535u) {
            float margin = inst->radius + inst->border_width + 1.0f;
            float ox0 = (inst->x + margin) > inst->clip_x1 ? (inst->x + margin) : inst->clip_x1;
            float oy0 = (inst->y + margin) > inst->clip_y1 ? (inst->y + margin) : inst->clip_y1;
            float ox1 = (inst->x + inst->w - margin) < inst->clip_x2 ? (inst->x + inst->w - margin) : inst->clip_x2;
            float oy1 = (inst->y + inst->h - margin) < inst->clip_y2 ? (inst->y + inst->h - margin) : inst->clip_y2;
            if (ox0 <= (float)x0 && oy0 <= (float)y0 && ox1 >= (float)x1 && oy1 >= (float)y1) {
                start_bi = bi;
                break;
            }
        }
    }

    /* 1. Initialize tile from 64-bit RGBA16 wallpaper only if not occluded by an opaque window */
    if (start_bi == 0) {
        if (ctx->wp_rgba16 && ctx->wp_w == ctx->width && ctx->wp_h == ctx->height) {
            for (int row = 0; row < th; ++row) {
                const uint16_t* src = ctx->wp_rgba16 + ((size_t)(y0 + row) * (size_t)ctx->width + (size_t)x0) * 4u;
                memcpy(&tile64[row * TILE_SIZE * 4], src, (size_t)tw * 4u * sizeof(uint16_t));
            }
        } else if (ctx->wp_rgba16 && ctx->wp_w > 0 && ctx->wp_h > 0) {
            for (int row = 0; row < th; ++row) {
                int sy = ((y0 + row) * ctx->wp_h) / ctx->height;
                for (int col = 0; col < tw; ++col) {
                    int sx = ((x0 + col) * ctx->wp_w) / ctx->width;
                    const uint16_t* src = &ctx->wp_rgba16[((size_t)sy * (size_t)ctx->wp_w + (size_t)sx) * 4u];
                    uint16_t* dst = &tile64[(row * TILE_SIZE + col) * 4];
                    dst[0] = src[0];
                    dst[1] = src[1];
                    dst[2] = src[2];
                    dst[3] = 65535u;
                }
            }
        } else {
            for (int i = 0; i < TILE_SIZE * TILE_SIZE; ++i) {
                tile64[i * 4 + 0] = 0x1111u;
                tile64[i * 4 + 1] = 0x1111u;
                tile64[i * 4 + 2] = 0x1414u;
                tile64[i * 4 + 3] = 65535u;
            }
        }
    }

    /* 2. Composite non-occluded 64-bit instances over this tile */
    for (int bi = start_bi; bi < bin->count; ++bi) {
        const Key5Instance64* inst = &ctx->cur_instances[bin->indices[bi]];

        float ix0 = inst->x > inst->clip_x1 ? inst->x : inst->clip_x1;
        float iy0 = inst->y > inst->clip_y1 ? inst->y : inst->clip_y1;
        float ix1 = (inst->x + inst->w) < inst->clip_x2 ? (inst->x + inst->w) : inst->clip_x2;
        float iy1 = (inst->y + inst->h) < inst->clip_y2 ? (inst->y + inst->h) : inst->clip_y2;

        int px0 = (int)floorf(ix0);
        int py0 = (int)floorf(iy0);
        int px1 = (int)ceilf(ix1);
        int py1 = (int)ceilf(iy1);
        if (px0 < x0) px0 = x0;
        if (py0 < y0) py0 = y0;
        if (px1 > x1) px1 = x1;
        if (py1 > y1) py1 = y1;
        if (px0 >= px1 || py0 >= py1) continue;

        if (inst->kind == KEY5_PRIM_ATLAS) {
            if (!ctx->atlas_rgba8 || ctx->atlas_w <= 0 || ctx->atlas_h <= 0) continue;
            float inv_w = 1.0f / (inst->w > 0.001f ? inst->w : 1.0f);
            float inv_h = 1.0f / (inst->h > 0.001f ? inst->h : 1.0f);
            bool full_rgba = (inst->flags & 2u) != 0u;
            uint32_t tr = inst->top_rgba[0];
            uint32_t tg = inst->top_rgba[1];
            uint32_t tb = inst->top_rgba[2];
            uint32_t ta = inst->top_rgba[3];

            for (int py = py0; py < py1; ++py) {
                float v = inst->uv_y1 + ((float)py + 0.5f - inst->y) * inv_h * (inst->uv_y2 - inst->uv_y1);
                int ty_px = (int)(v * (float)ctx->atlas_h);
                if (ty_px < 0) ty_px = 0;
                if (ty_px >= ctx->atlas_h) ty_px = ctx->atlas_h - 1;

                uint16_t* row_dst = &tile64[(py - y0) * TILE_SIZE * 4];
                for (int px = px0; px < px1; ++px) {
                    float u = inst->uv_x1 + ((float)px + 0.5f - inst->x) * inv_w * (inst->uv_x2 - inst->uv_x1);
                    int tx_px = (int)(u * (float)ctx->atlas_w);
                    if (tx_px < 0) tx_px = 0;
                    if (tx_px >= ctx->atlas_w) tx_px = ctx->atlas_w - 1;

                    const uint8_t* tex = &ctx->atlas_rgba8[((size_t)ty_px * (size_t)ctx->atlas_w + (size_t)tx_px) * 4u];
                    uint32_t tex_a16 = (uint32_t)tex[3] * 257u;
                    uint32_t alpha = (tex_a16 * ta + 32767u) / 65535u;
                    if (alpha == 0u) continue;

                    uint32_t sr = full_rgba ? ((uint32_t)tex[0] * 257u) : tr;
                    uint32_t sg = full_rgba ? ((uint32_t)tex[1] * 257u) : tg;
                    uint32_t sb = full_rgba ? ((uint32_t)tex[2] * 257u) : tb;

                    uint16_t* d = &row_dst[(px - x0) * 4];
                    uint32_t inv_a = 65535u - alpha;
                    d[0] = (uint16_t)((sr * alpha + (uint32_t)d[0] * inv_a + 32767u) / 65535u);
                    d[1] = (uint16_t)((sg * alpha + (uint32_t)d[1] * inv_a + 32767u) / 65535u);
                    d[2] = (uint16_t)((sb * alpha + (uint32_t)d[2] * inv_a + 32767u) / 65535u);
                }
            }
            continue;
        }

        /* Fast path: opaque/translucent axis-aligned sharp box with no radius & no border */
        if (inst->kind == KEY5_PRIM_BOX && inst->radius <= 0.01f && inst->border_width <= 0.01f) {
            float inv_h = 1.0f / (inst->h > 1.0f ? inst->h : 1.0f);
            for (int py = py0; py < py1; ++py) {
                uint32_t t16 = (uint32_t)(clampf(((float)py + 0.5f - inst->y) * inv_h, 0.0f, 1.0f) * 65535.0f);
                uint32_t it16 = 65535u - t16;
                uint32_t sr = ((uint32_t)inst->top_rgba[0] * it16 + (uint32_t)inst->bot_rgba[0] * t16 + 32767u) / 65535u;
                uint32_t sg = ((uint32_t)inst->top_rgba[1] * it16 + (uint32_t)inst->bot_rgba[1] * t16 + 32767u) / 65535u;
                uint32_t sb = ((uint32_t)inst->top_rgba[2] * it16 + (uint32_t)inst->bot_rgba[2] * t16 + 32767u) / 65535u;
                uint32_t sa = ((uint32_t)inst->top_rgba[3] * it16 + (uint32_t)inst->bot_rgba[3] * t16 + 32767u) / 65535u;
                if (sa == 0u) continue;

                uint16_t* row_dst = &tile64[(py - y0) * TILE_SIZE * 4];
                if (sa == 65535u) {
                    for (int px = px0; px < px1; ++px) {
                        uint16_t* d = &row_dst[(px - x0) * 4];
                        d[0] = (uint16_t)sr;
                        d[1] = (uint16_t)sg;
                        d[2] = (uint16_t)sb;
                    }
                } else {
                    uint32_t inv_a = 65535u - sa;
                    for (int px = px0; px < px1; ++px) {
                        uint16_t* d = &row_dst[(px - x0) * 4];
                        d[0] = (uint16_t)((sr * sa + (uint32_t)d[0] * inv_a + 32767u) / 65535u);
                        d[1] = (uint16_t)((sg * sa + (uint32_t)d[1] * inv_a + 32767u) / 65535u);
                        d[2] = (uint16_t)((sb * sa + (uint32_t)d[2] * inv_a + 32767u) / 65535u);
                    }
                }
            }
            continue;
        }

        /* Analytical SDF path with packed 64-bit interior span fast-path for rounded boxes */
        float hw = inst->w * 0.5f;
        float hh = inst->h * 0.5f;
        float cx = inst->x + hw;
        float cy = inst->y + hh;
        float max_r = hw < hh ? hw : hh;
        float rad = inst->radius < max_r ? inst->radius : max_r;
        float bw = inst->border_width;
        float inv_h = 1.0f / (inst->h > 1.0f ? inst->h : 1.0f);

        int inner_x0 = px1, inner_x1 = px0;
        int inner_y0 = py1, inner_y1 = py0;
        if (inst->kind == KEY5_PRIM_BOX) {
            float inset = rad + bw + 1.0f;
            int cand_x0 = (int)ceilf(inst->x + inset);
            int cand_x1 = (int)floorf(inst->x + inst->w - inset);
            int cand_y0 = (int)ceilf(inst->y + bw + 1.0f);
            int cand_y1 = (int)floorf(inst->y + inst->h - bw - 1.0f);
            int corner_y0 = (int)ceilf(inst->y + inset);
            int corner_y1 = (int)floorf(inst->y + inst->h - inset);
            if (cand_x0 < px0) cand_x0 = px0;
            if (cand_x1 > px1) cand_x1 = px1;
            if (cand_x0 < cand_x1 && corner_y0 < corner_y1) {
                inner_x0 = cand_x0;
                inner_x1 = cand_x1;
                inner_y0 = corner_y0;
                inner_y1 = corner_y1;
            }
            (void)cand_y0;
            (void)cand_y1;
        }

        for (int py = py0; py < py1; ++py) {
            float fy = (float)py + 0.5f;
            uint32_t t16 = (uint32_t)(clampf((fy - inst->y) * inv_h, 0.0f, 1.0f) * 65535.0f);
            uint32_t it16 = 65535u - t16;
            uint32_t gr = ((uint32_t)inst->top_rgba[0] * it16 + (uint32_t)inst->bot_rgba[0] * t16 + 32767u) / 65535u;
            uint32_t gg = ((uint32_t)inst->top_rgba[1] * it16 + (uint32_t)inst->bot_rgba[1] * t16 + 32767u) / 65535u;
            uint32_t gb = ((uint32_t)inst->top_rgba[2] * it16 + (uint32_t)inst->bot_rgba[2] * t16 + 32767u) / 65535u;
            uint32_t ga = ((uint32_t)inst->top_rgba[3] * it16 + (uint32_t)inst->bot_rgba[3] * t16 + 32767u) / 65535u;

            uint16_t* row_dst = &tile64[(py - y0) * TILE_SIZE * 4];
            bool in_inner_y = (py >= inner_y0 && py < inner_y1);

            for (int px = px0; px < px1; ++px) {
                if (in_inner_y && px == inner_x0 && inner_x0 < inner_x1) {
                    if (ga == 65535u) {
                        uint64_t packed64 = (uint64_t)gr | ((uint64_t)gg << 16) | ((uint64_t)gb << 32) | (65535ULL << 48);
                        uint64_t* dst64 = (uint64_t*)&row_dst[(inner_x0 - x0) * 4];
                        int span = inner_x1 - inner_x0;
                        for (int k = 0; k < span; ++k) {
                            dst64[k] = packed64;
                        }
                    } else if (ga > 0u) {
                        uint32_t inv_a = 65535u - ga;
                        for (int sx = inner_x0; sx < inner_x1; ++sx) {
                            uint16_t* d = &row_dst[(sx - x0) * 4];
                            d[0] = (uint16_t)((gr * ga + (uint32_t)d[0] * inv_a + 32767u) / 65535u);
                            d[1] = (uint16_t)((gg * ga + (uint32_t)d[1] * inv_a + 32767u) / 65535u);
                            d[2] = (uint16_t)((gb * ga + (uint32_t)d[2] * inv_a + 32767u) / 65535u);
                        }
                    }
                    px = inner_x1 - 1;
                    continue;
                }

                float fx = (float)px + 0.5f;
                float dist;
                if (inst->kind == KEY5_PRIM_CIRCLE) {
                    float dx = fx - cx;
                    float dy = fy - cy;
                    dist = sqrtf(dx * dx + dy * dy) - max_r;
                } else {
                    dist = sd_round_box(fx - cx, fy - cy, hw, hh, rad);
                }
                float outer_cov = clampf(0.5f - dist, 0.0f, 1.0f);
                if (outer_cov <= 0.0f) continue;

                uint32_t sr = gr, sg = gg, sb = gb, sa = ga;
                if (bw > 0.0f) {
                    uint32_t icov = (uint32_t)(clampf(0.5f - (dist + bw), 0.0f, 1.0f) * 65535.0f);
                    uint32_t bcov = 65535u - icov;
                    sr = (sr * icov + (uint32_t)inst->brd_rgba[0] * bcov + 32767u) / 65535u;
                    sg = (sg * icov + (uint32_t)inst->brd_rgba[1] * bcov + 32767u) / 65535u;
                    sb = (sb * icov + (uint32_t)inst->brd_rgba[2] * bcov + 32767u) / 65535u;
                    sa = (sa * icov + (uint32_t)inst->brd_rgba[3] * bcov + 32767u) / 65535u;
                }

                uint32_t cov16 = (uint32_t)(outer_cov * 65535.0f);
                uint32_t alpha = (sa * cov16 + 32767u) / 65535u;
                if (alpha == 0u) continue;

                uint16_t* d = &row_dst[(px - x0) * 4];
                if (alpha >= 65534u) {
                    d[0] = (uint16_t)sr;
                    d[1] = (uint16_t)sg;
                    d[2] = (uint16_t)sb;
                } else {
                    uint32_t inv_a = 65535u - alpha;
                    d[0] = (uint16_t)((sr * alpha + (uint32_t)d[0] * inv_a + 32767u) / 65535u);
                    d[1] = (uint16_t)((sg * alpha + (uint32_t)d[1] * inv_a + 32767u) / 65535u);
                    d[2] = (uint16_t)((sb * alpha + (uint32_t)d[2] * inv_a + 32767u) / 65535u);
                }
            }
        }
    }

    /* 3. Write out 64-bit RGBA16 buffer and IGN-dithered scanout buffer */
    if (ctx->cur_out_rgba16) {
        for (int row = 0; row < th; ++row) {
            uint16_t* dst64 = ctx->cur_out_rgba16 + ((size_t)(y0 + row) * (size_t)ctx->width + (size_t)x0) * 4u;
            memcpy(dst64, &tile64[row * TILE_SIZE * 4], (size_t)tw * 4u * sizeof(uint16_t));
        }
    }
    if (ctx->cur_out_rgba8) {
        for (int row = 0; row < th; ++row) {
            int sy = y0 + row;
            uint8_t* dst8 = ctx->cur_out_rgba8 + ((size_t)sy * (size_t)ctx->width + (size_t)x0) * 4u;
            const uint16_t* src64 = &tile64[row * TILE_SIZE * 4];
            for (int col = 0; col < tw; ++col) {
                int sx = x0 + col;
                /* Fast integer Bayer/IGN-like 8-bit dither from 16-bit color (eliminates 8-bit gradient banding!) */
                uint32_t hash = ((uint32_t)sx * 73u ^ (uint32_t)sy * 151u) & 255u;
                int32_t dither = (int32_t)hash - 128;
                int32_t r = ((int32_t)src64[col * 4 + 0] + dither);
                int32_t g = ((int32_t)src64[col * 4 + 1] + dither);
                int32_t b = ((int32_t)src64[col * 4 + 2] + dither);
                if (r < 0) r = 0; else if (r > 65535) r = 65535;
                if (g < 0) g = 0; else if (g > 65535) g = 65535;
                if (b < 0) b = 0; else if (b > 65535) b = 65535;
                dst8[col * 4 + 0] = (uint8_t)((uint32_t)r / 257u);
                dst8[col * 4 + 1] = (uint8_t)((uint32_t)g / 257u);
                dst8[col * 4 + 2] = (uint8_t)((uint32_t)b / 257u);
                dst8[col * 4 + 3] = 255u;
            }
        }
    }
}

static void* worker_thread_main(void* arg) {
    Key5Renderer64* ctx = (Key5Renderer64*)arg;
    uint64_t seen_gen = 0;
    for (;;) {
        pthread_mutex_lock(&ctx->mtx);
        while (!ctx->shutdown_workers && ctx->job_generation == seen_gen) {
            pthread_cond_wait(&ctx->cv_start, &ctx->mtx);
        }
        if (ctx->shutdown_workers) {
            pthread_mutex_unlock(&ctx->mtx);
            return NULL;
        }
        seen_gen = ctx->job_generation;
        pthread_mutex_unlock(&ctx->mtx);

        for (;;) {
            int tile = __sync_fetch_and_add(&ctx->next_tile, 1);
            if (tile >= ctx->total_tiles) break;
            render_single_tile_64(ctx, tile);
        }

        pthread_mutex_lock(&ctx->mtx);
        ctx->completed_workers++;
        if (ctx->completed_workers >= ctx->num_threads) {
            pthread_cond_signal(&ctx->cv_done);
        }
        pthread_mutex_unlock(&ctx->mtx);
    }
}

static void alloc_tile_bins(Key5Renderer64* ctx) {
    ctx->tiles_x = (ctx->width + TILE_SIZE - 1) / TILE_SIZE;
    ctx->tiles_y = (ctx->height + TILE_SIZE - 1) / TILE_SIZE;
    ctx->total_tiles = ctx->tiles_x * ctx->tiles_y;
    ctx->bins = (TileBin*)calloc((size_t)ctx->total_tiles, sizeof(TileBin));
    for (int i = 0; i < ctx->total_tiles; ++i) {
        ctx->bins[i].cap = MAX_BINS_INITIAL;
        ctx->bins[i].indices = (int*)malloc(sizeof(int) * (size_t)ctx->bins[i].cap);
    }
}

static void free_tile_bins(Key5Renderer64* ctx) {
    if (!ctx->bins) return;
    for (int i = 0; i < ctx->total_tiles; ++i) {
        free(ctx->bins[i].indices);
    }
    free(ctx->bins);
    ctx->bins = NULL;
}

Key5Renderer64* key5_renderer_create(int width, int height, int try_hw) {
    Key5Renderer64* ctx = (Key5Renderer64*)calloc(1, sizeof(Key5Renderer64));
    if (!ctx) return NULL;
    ctx->width = width > 0 ? width : 1280;
    ctx->height = height > 0 ? height : 720;

    if (try_hw && getenv("KEY5_NO_VULKAN") == NULL) {
        if (!try_init_hw_vk(ctx)) {
            vk_teardown(ctx); /* release any partially created Vulkan objects */
        }
    }

    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    ctx->num_threads = (ncpu > 1) ? ((ncpu > MAX_WORKERS) ? MAX_WORKERS : (int)ncpu) : 2;

    alloc_tile_bins(ctx);
    pthread_mutex_init(&ctx->mtx, NULL);
    pthread_cond_init(&ctx->cv_start, NULL);
    pthread_cond_init(&ctx->cv_done, NULL);

    for (int i = 0; i < ctx->num_threads; ++i) {
        pthread_create(&ctx->workers[i], NULL, worker_thread_main, ctx);
    }

    if (!ctx->hw_vk_ready) {
        snprintf(ctx->backend_desc, sizeof(ctx->backend_desc),
                 "Key5GPU-64 SIMD Tile Engine (%d threads) | 64-bit RGBA16", ctx->num_threads);
    }
    return ctx;
}

void key5_renderer_destroy(Key5Renderer64* ctx) {
    if (!ctx) return;
    pthread_mutex_lock(&ctx->mtx);
    ctx->shutdown_workers = true;
    pthread_cond_broadcast(&ctx->cv_start);
    pthread_mutex_unlock(&ctx->mtx);
    for (int i = 0; i < ctx->num_threads; ++i) {
        pthread_join(ctx->workers[i], NULL);
    }
    pthread_mutex_destroy(&ctx->mtx);
    pthread_cond_destroy(&ctx->cv_start);
    pthread_cond_destroy(&ctx->cv_done);
    free_tile_bins(ctx);

    if (ctx->hw_vk_ready) {
        vk_teardown(ctx);
    }
    free(ctx->wp_rgba16);
    free(ctx->atlas_rgba8);
    free(ctx->internal_hdr64);
    free(ctx);
}

void key5_renderer_resize(Key5Renderer64* ctx, int width, int height) {
    if (!ctx || width <= 0 || height <= 0) return;
    if (width == ctx->width && height == ctx->height) return;

    if (ctx->hw_vk_ready) {
        VkFns* k = &ctx->vk;
        k->vkDeviceWaitIdle(ctx->dev);
        vk_destroy_pipelines(ctx);
        vk_destroy_targets(ctx);

        if (ctx->rb8_mapped) { k->vkUnmapMemory(ctx->dev, ctx->rb8_mem); ctx->rb8_mapped = NULL; }
        if (ctx->rb8) { k->vkDestroyBuffer(ctx->dev, ctx->rb8, NULL); ctx->rb8 = VK_NULL_HANDLE; }
        if (ctx->rb8_mem) { k->vkFreeMemory(ctx->dev, ctx->rb8_mem, NULL); ctx->rb8_mem = VK_NULL_HANDLE; }
        if (ctx->rb16_mapped) { k->vkUnmapMemory(ctx->dev, ctx->rb16_mem); ctx->rb16_mapped = NULL; }
        if (ctx->rb16) { k->vkDestroyBuffer(ctx->dev, ctx->rb16, NULL); ctx->rb16 = VK_NULL_HANDLE; }
        if (ctx->rb16_mem) { k->vkFreeMemory(ctx->dev, ctx->rb16_mem, NULL); ctx->rb16_mem = VK_NULL_HANDLE; }
    }

    free_tile_bins(ctx);
    ctx->width = width;
    ctx->height = height;
    alloc_tile_bins(ctx);

    if (ctx->hw_vk_ready) {
        bool ok = vk_make_targets(ctx);
        size_t rb8_bytes = (size_t)ctx->width * (size_t)ctx->height * 4;
        size_t rb16_bytes = (size_t)ctx->width * (size_t)ctx->height * 8;
        ok = ok && vk_make_buffer(ctx, (VkDeviceSize)rb8_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                  &ctx->rb8, &ctx->rb8_mem, &ctx->rb8_mapped);
        ok = ok && vk_make_buffer(ctx, (VkDeviceSize)rb16_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                  &ctx->rb16, &ctx->rb16_mem, &ctx->rb16_mapped);
        ok = ok && vk_write_common_descriptors(ctx);
        ok = ok && vk_make_pipelines(ctx);
        if (!ok) ctx->hw_vk_ready = false;
    }
}

int key5_renderer_is_hw_gpu(const Key5Renderer64* ctx) {
    return (ctx && ctx->hw_vk_ready) ? 1 : 0;
}

const char* key5_renderer_backend_name(const Key5Renderer64* ctx) {
    return ctx ? ctx->backend_desc : "uninitialized";
}

double key5_renderer_last_frame_ms(const Key5Renderer64* ctx) {
    return ctx ? ctx->last_frame_ms : 0.0;
}

void key5_renderer_set_wallpaper64(
    Key5Renderer64* ctx,
    const uint16_t* rgba16_pixels,
    int width,
    int height
) {
    if (!ctx || !rgba16_pixels || width <= 0 || height <= 0) return;
    size_t bytes = (size_t)width * (size_t)height * 4u * sizeof(uint16_t);
    uint16_t* copy = (uint16_t*)malloc(bytes);
    if (!copy) return;
    memcpy(copy, rgba16_pixels, bytes);
    free(ctx->wp_rgba16);
    ctx->wp_rgba16 = copy;
    ctx->wp_w = width;
    ctx->wp_h = height;

    if (ctx->hw_vk_ready) {
        if (!vk_create_wallpaper(ctx, width, height, copy)) {
            ctx->hw_vk_ready = false;
        }
    }
}

void key5_renderer_update_atlas(
    Key5Renderer64* ctx,
    const uint8_t* rgba8_pixels,
    int width,
    int height,
    int dirty_y,
    int dirty_h
) {
    if (!ctx || !rgba8_pixels || width <= 0 || height <= 0) return;
    size_t total = (size_t)width * (size_t)height * 4u;
    bool realloc_tex = (!ctx->atlas_rgba8 || ctx->atlas_w != width || ctx->atlas_h != height);
    if (realloc_tex) {
        uint8_t* buf = (uint8_t*)malloc(total);
        if (!buf) return;
        memcpy(buf, rgba8_pixels, total);
        free(ctx->atlas_rgba8);
        ctx->atlas_rgba8 = buf;
        ctx->atlas_w = width;
        ctx->atlas_h = height;
    } else if (dirty_h > 0 && dirty_y >= 0 && dirty_y + dirty_h <= height) {
        size_t row_bytes = (size_t)width * 4u;
        size_t off = (size_t)dirty_y * row_bytes;
        memcpy(ctx->atlas_rgba8 + off, rgba8_pixels + off, (size_t)dirty_h * row_bytes);
    }

    if (ctx->hw_vk_ready && width == K5_ATLAS_W && height == K5_ATLAS_H) {
        uint32_t y0 = 0;
        uint32_t rows = (uint32_t)height;
        if (!realloc_tex && dirty_h > 0 && dirty_y >= 0 && dirty_y + dirty_h <= height) {
            y0 = (uint32_t)dirty_y;
            rows = (uint32_t)dirty_h;
        }
        if (!vk_upload_rows(ctx, ctx->atl, VK_FORMAT_R8G8B8A8_UNORM,
                            (uint32_t)width, (uint32_t)height, rgba8_pixels, y0, rows, 4, false)) {
            ctx->hw_vk_ready = false;
        }
    }
}

void key5_renderer_render(
    Key5Renderer64* ctx,
    const Key5Instance64* instances,
    int instance_count,
    uint8_t* out_scanout_rgba8,
    uint16_t* out_hdr_rgba16
) {
    if (!ctx) return;
    double t0 = now_ms_monotonic();

    if (ctx->hw_vk_ready) {
        vk_render_frame(ctx, instances, instance_count, out_scanout_rgba8, out_hdr_rgba16);
        if (ctx->hw_vk_ready) {
            ctx->last_frame_ms = now_ms_monotonic() - t0;
        }
        return;
    }

    /* Multi-threaded C11 SIMD 64-bit Tile-Based Rasterizer */
    for (int t = 0; t < ctx->total_tiles; ++t) {
        ctx->bins[t].count = 0;
    }
    for (int i = 0; i < instance_count; ++i) {
        const Key5Instance64* inst = &instances[i];
        float x0 = inst->x > inst->clip_x1 ? inst->x : inst->clip_x1;
        float y0 = inst->y > inst->clip_y1 ? inst->y : inst->clip_y1;
        float x1 = (inst->x + inst->w) < inst->clip_x2 ? (inst->x + inst->w) : inst->clip_x2;
        float y1 = (inst->y + inst->h) < inst->clip_y2 ? (inst->y + inst->h) : inst->clip_y2;
        if (x0 >= x1 || y0 >= y1) continue;

        int tx0 = (int)floorf(x0) / TILE_SIZE;
        int ty0 = (int)floorf(y0) / TILE_SIZE;
        int tx1 = ((int)ceilf(x1) - 1) / TILE_SIZE;
        int ty1 = ((int)ceilf(y1) - 1) / TILE_SIZE;
        if (tx0 < 0) tx0 = 0;
        if (ty0 < 0) ty0 = 0;
        if (tx1 >= ctx->tiles_x) tx1 = ctx->tiles_x - 1;
        if (ty1 >= ctx->tiles_y) ty1 = ctx->tiles_y - 1;

        for (int ty = ty0; ty <= ty1; ++ty) {
            for (int tx = tx0; tx <= tx1; ++tx) {
                TileBin* b = &ctx->bins[ty * ctx->tiles_x + tx];
                if (b->count >= b->cap) {
                    b->cap *= 2;
                    b->indices = (int*)realloc(b->indices, sizeof(int) * (size_t)b->cap);
                }
                b->indices[b->count++] = i;
            }
        }
    }

    pthread_mutex_lock(&ctx->mtx);
    ctx->cur_instances = instances;
    ctx->cur_instance_count = instance_count;
    ctx->cur_out_rgba8 = out_scanout_rgba8;
    ctx->cur_out_rgba16 = out_hdr_rgba16;
    ctx->next_tile = 0;
    ctx->completed_workers = 0;
    ctx->job_generation++;
    pthread_cond_broadcast(&ctx->cv_start);
    while (ctx->completed_workers < ctx->num_threads) {
        pthread_cond_wait(&ctx->cv_done, &ctx->mtx);
    }
    pthread_mutex_unlock(&ctx->mtx);

    ctx->last_frame_ms = now_ms_monotonic() - t0;
}
