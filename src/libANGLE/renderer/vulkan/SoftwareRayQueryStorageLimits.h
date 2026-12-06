// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// Descriptor accounting for the provisional software ray-query ABI.
#ifndef LIBANGLE_RENDERER_VULKAN_SOFTWARERAYQUERYSTORAGELIMITS_H_
#define LIBANGLE_RENDERER_VULKAN_SOFTWARERAYQUERYSTORAGELIMITS_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <vulkan/vulkan_core.h>

namespace rx
{
namespace software_bvh
{
// GLES stages supported by ANGLE's Vulkan graphics and compute pipelines.
constexpr std::array<VkShaderStageFlags, 6> kVulkanShaderStages = {
    VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,
    VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, VK_SHADER_STAGE_GEOMETRY_BIT,
    VK_SHADER_STAGE_FRAGMENT_BIT, VK_SHADER_STAGE_COMPUTE_BIT};

class VulkanRayQueryDescriptorUsage
{
  public:
    void add(VkDescriptorType type, uint32_t count, VkShaderStageFlags stages)
    {
        // Vulkan counts combined image samplers once against total resources;
        // sampler-only descriptors do not count against that particular limit.
        const bool resource = type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ||
            type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE ||
            type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER || type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER ||
            type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER || type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ||
            type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC ||
            type == VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
        const bool storage = type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ||
                             type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
        if (storage)
        {
            mAllStages += count;
            if (type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC)
                mDynamic += count;
        }
        for (std::size_t i = 0; i < kVulkanShaderStages.size(); ++i)
        {
            if ((stages & kVulkanShaderStages[i]) == 0)
                continue;
            if (storage) mStoragePerStage[i] += count;
            if (resource) mResourcesPerStage[i] += count;
        }
    }

    uint64_t resourcesForStage(VkShaderStageFlags stage) const
    {
        for (std::size_t i = 0; i < kVulkanShaderStages.size(); ++i)
            if (kVulkanShaderStages[i] == stage)
                return mResourcesPerStage[i];
        return 0;
    }

    bool fits(const VkPhysicalDeviceLimits &limits, uint32_t colorAttachments = 0) const
    {
        if (mAllStages > limits.maxDescriptorSetStorageBuffers ||
            mDynamic > limits.maxDescriptorSetStorageBuffersDynamic)
            return false;
        for (std::size_t i = 0; i < kVulkanShaderStages.size(); ++i)
            if (mStoragePerStage[i] > limits.maxPerStageDescriptorStorageBuffers ||
                mResourcesPerStage[i] > limits.maxPerStageResources)
                return false;
        return resourcesForStage(VK_SHADER_STAGE_FRAGMENT_BIT) + colorAttachments <=
               limits.maxPerStageResources;
    }

  private:
    // Wider sums prevent wraparound when adding independently valid bindings.
    uint64_t mAllStages = 0;
    uint64_t mDynamic = 0;
    std::array<uint64_t, kVulkanShaderStages.size()> mStoragePerStage = {};
    std::array<uint64_t, kVulkanShaderStages.size()> mResourcesPerStage = {};
};
}  // namespace software_bvh
}  // namespace rx
#endif  // LIBANGLE_RENDERER_VULKAN_SOFTWARERAYQUERYSTORAGELIMITS_H_
