// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#pragma once

// Kept independent of NGX headers. ANGLE owns the device, views and command buffers.
#include <cstddef>
#include <vulkan/vulkan.h>

namespace nge
{
// Pinned Linux NGX 310.9.16 requirements shared by SR and Ray Reconstruction.
// Vulkan 1.2 provides properties2 and buffer device address. ANGLE checks the feature bit.
inline constexpr const char *kNgxDeviceExtensions[] = {
    "VK_NVX_binary_import", "VK_NVX_image_view_handle", VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME};

struct Device
{
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    PFN_vkGetInstanceProcAddr instanceProc;
    PFN_vkGetDeviceProcAddr deviceProc;
    uint32_t version;
    const char *const *instanceExtensions;
    size_t instanceCount;
    const char *const *deviceExtensions;
    size_t deviceCount;
};

struct Image
{
    VkImage image;
    VkImageView view;
    VkFormat format;
    VkExtent3D size;
    VkImageAspectFlags aspect;
    VkImageLayout layout;
};

struct Frame
{
    Image images[8];  // Color, depth, motion, output, diffuse, specular, normal + roughness, hit T
    float jitterX, jitterY, motionX, motionY, preExposure, milliseconds;
    uint32_t maxWidth, maxHeight;
    bool reset, reversed;
    const float *matrices;  // Optional RR world-to-view followed by view-to-clip
    void (*wait)(void *);
    void *owner;
};

struct Dlss
{
    void *(*create)(const Device &);
    bool (*supportsRR)(void *);
    int (*record)(void *, VkCommandBuffer, const Frame &);  // -2 platform error, -1 error, 0 skip, 2 SR, 3 AA, 4 RR
    void (*destroy)(void *);
};
}  // namespace nge

extern "C" const nge::Dlss *ngeDlssV1();
