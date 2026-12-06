// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LIBANGLE_RENDERER_VULKAN_ACCELERATIONSTRUCTUREVK_H_
#define LIBANGLE_RENDERER_VULKAN_ACCELERATIONSTRUCTUREVK_H_

#include "libANGLE/renderer/AccelerationStructureImpl.h"
#include "libANGLE/renderer/vulkan/vk_helpers.h"

namespace rx
{
class AccelerationStructureGenerationVk final
{
  public:
    explicit AccelerationStructureGenerationVk(vk::Renderer *renderer) : mRenderer(renderer) {}
    ~AccelerationStructureGenerationVk();

    vk::AccelerationStructureKHR structure;
    vk::BufferHelper storage;
    VkDeviceAddress address = 0;
    std::vector<std::shared_ptr<AccelerationStructureGenerationVk>> children;

    void useForRead(ContextVk *context,
                    vk::CommandBufferHelperCommon *commands,
                    VkAccessFlags access,
                    vk::PipelineStage stage);

  private:
    vk::Renderer *mRenderer;
};

class AccelerationStructureVk final : public AccelerationStructureImpl
{
  public:
    void onDestroy(const gl::Context *context) override;
    angle::Result buildTriangles(const gl::Context *context,
                                 const gl::AccelerationStructureTriangles &triangles) override;
    angle::Result buildAabbs(const gl::Context *context,
                             const gl::AccelerationStructureAabbs &aabbs) override;
    angle::Result buildTopLevel(const gl::Context *context,
                                const std::deque<gl::AccelerationStructureInstance> &instances,
                                GLsizei count,
                                GLbitfield flags) override;
    const auto &getGeneration() const { return mGeneration; }

  private:
    angle::Result build(ContextVk *context,
                        VkAccelerationStructureGeometryKHR geometry,
                        uint32_t count,
                        GLbitfield flags,
                        const std::vector<vk::BufferHelper *> &inputs,
                        std::vector<std::shared_ptr<AccelerationStructureGenerationVk>> children);
    std::shared_ptr<AccelerationStructureGenerationVk> mGeneration;
};
}  // namespace rx
#endif
