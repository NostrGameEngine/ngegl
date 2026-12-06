// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LIBANGLE_RENDERER_VULKAN_ACCELERATIONSTRUCTUREVK_H_
#define LIBANGLE_RENDERER_VULKAN_ACCELERATIONSTRUCTUREVK_H_

#include "libANGLE/renderer/AccelerationStructureImpl.h"
#include "libANGLE/renderer/SoftwareBvhLayout.h"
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

// A candidate software build owns immutable geometry snapshots and its BVH.
// Root status has not yet been consumed; this must not be exposed as a usable
// GL acceleration structure until validation and shader binding are integrated.
class SoftwareAccelerationStructureGenerationVk final
{
  public:
    explicit SoftwareAccelerationStructureGenerationVk(vk::Renderer *renderer) : mRenderer(renderer) {}
    ~SoftwareAccelerationStructureGenerationVk();

    // Declare all reads before acquiring the command buffer. ANGLE uses
    // these declarations to insert barriers and track queue-serial lifetime.
    void addReadResources(vk::CommandResources *resources,
                          VkAccessFlags access,
                          vk::PipelineStage stage);

    vk::BufferHelper nodes;
    vk::BufferHelper geometry;
    vk::BufferHelper indices;
    software_bvh::Layout layout = {};
    VkDeviceSize geometrySnapshotBytes = 0;
    VkDeviceSize indexSnapshotBytes = 0;
    uint32_t geometryOffsetWords = 0;
    uint32_t geometryStrideWords = 0;
    uint32_t indexOffsetBytes = 0;
    uint32_t indexType = 0;
    uint32_t vertexCount = 0;
    uint32_t geometryType = 0;

  private:
    vk::Renderer *mRenderer;
};

// Packed, GPU-owned copies of distinct BLAS candidates. Entries correspond to
// the input order; duplicate generations share offsets in the arena.
struct SoftwareBvhArenaEntryVk
{
    uint32_t nodeBase;
    uint32_t leafBase;
    uint32_t primitiveCount;
    uint32_t geometryOffsetWords;
    uint32_t geometryStrideWords;
    uint32_t indexOffsetBytes;
    uint32_t indexType;
    uint32_t geometryType;
};
class SoftwareBvhArenaGenerationVk final
{
  public:
    explicit SoftwareBvhArenaGenerationVk(vk::Renderer *renderer) : mRenderer(renderer) {}
    ~SoftwareBvhArenaGenerationVk();
    void addReadResources(vk::CommandResources *resources,
                          VkAccessFlags access,
                          vk::PipelineStage stage);
    vk::BufferHelper nodes;
    vk::BufferHelper geometry;
    vk::BufferHelper indices;
    VkDeviceSize nodeBytes = 0;
    VkDeviceSize geometryBytes = 0;
    VkDeviceSize indexBytes = 0;
    std::vector<SoftwareBvhArenaEntryVk> entries;

  private:
    vk::Renderer *mRenderer;
};

// Input and output remain private candidates until all build status is consumed.
struct SoftwareBvhInstanceVk
{
    std::shared_ptr<SoftwareAccelerationStructureGenerationVk> blas;
    std::array<GLfloat, 12> transform;
    uint32_t mask;
    uint32_t customIndex;
    uint32_t flags;
};
class SoftwareBvhTopGenerationVk final
{
  public:
    explicit SoftwareBvhTopGenerationVk(vk::Renderer *renderer) : mRenderer(renderer) {}
    ~SoftwareBvhTopGenerationVk();
    // Declare reads before obtaining a command buffer, then use these buffer
    // descriptors and metadata with the future software shader layout.
    void addReadResources(vk::CommandResources *resources, VkAccessFlags access,
                          vk::PipelineStage stage);
    std::array<VkDescriptorBufferInfo, 4> getShaderBuffers() const;
    // Five storage descriptors per scene: world, nodes, geometry, indices,
    // then immutable uint4 metadata. Resource reads must be declared first.
    std::array<VkDescriptorBufferInfo, 5> getShaderDescriptors() const;
    void useForShaderRead(ContextVk *context, vk::CommandBufferHelperCommon *commands,
                          const gl::ShaderBitSet &stages);
    std::array<uint32_t, 4> getShaderMetadata() const;
    std::shared_ptr<SoftwareBvhArenaGenerationVk> arena;
    vk::BufferHelper world;
    vk::BufferHelper instanceInput;
    vk::BufferHelper shaderMetadata;
    software_bvh::Layout layout = {};
    uint32_t recordOffsetWords = 0;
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

    angle::Result buildSoftwareTopLevel(
        const gl::Context *context, const std::vector<SoftwareBvhInstanceVk> &instances,
        std::shared_ptr<SoftwareBvhTopGenerationVk> *out);

    // Pack immutable BLAS candidates for later TLAS construction and traversal.
    // The arena remains internal until build status and shader binding exist.
    angle::Result buildSoftwareBvhArena(
        const gl::Context *context,
        const std::vector<std::shared_ptr<SoftwareAccelerationStructureGenerationVk>> &sources,
        std::shared_ptr<SoftwareBvhArenaGenerationVk> *out);

    // Stage candidates on their owning backend objects without publishing them.
    // GPU root status and shader lowering must be handled before exposure.
    angle::Result stageSoftwareTriangles(const gl::Context *context,
        const gl::AccelerationStructureTriangles &triangles);
    angle::Result stageSoftwareAabbs(const gl::Context *context,
        const gl::AccelerationStructureAabbs &aabbs);
    angle::Result stageSoftwareTopLevel(const gl::Context *context,
        const std::deque<gl::AccelerationStructureInstance> &instances, GLsizei count);
    const auto &getStagedSoftwareBottom() const { return mStagedSoftwareBottom; }
    const auto &getStagedSoftwareTop() const { return mStagedSoftwareTop; }

    // Internal candidate-building entry points. These do not publish a GL
    // generation or select the software fallback.
    angle::Result buildSoftwareTriangles(
        const gl::Context *context, const gl::AccelerationStructureTriangles &triangles,
        std::shared_ptr<SoftwareAccelerationStructureGenerationVk> *out);
    angle::Result buildSoftwareAabbs(
        const gl::Context *context, const gl::AccelerationStructureAabbs &aabbs,
        std::shared_ptr<SoftwareAccelerationStructureGenerationVk> *out);

  private:
    angle::Result buildSoftwareBottomLevel(
        const gl::Context *context, gl::Buffer *geometry, VkDeviceSize geometryOffset,
        VkDeviceSize geometryBytes, uint32_t geometryStrideWords, uint32_t vertexCount,
        gl::Buffer *indices, VkDeviceSize indexOffset, VkDeviceSize indexBytes,
        uint32_t indexType, uint32_t primitiveCount, uint32_t geometryType,
        std::shared_ptr<SoftwareAccelerationStructureGenerationVk> *out);
    angle::Result build(ContextVk *context,
                        VkAccelerationStructureGeometryKHR geometry,
                        uint32_t count,
                        GLbitfield flags,
                        const std::vector<vk::BufferHelper *> &inputs,
                        std::vector<std::shared_ptr<AccelerationStructureGenerationVk>> children);
    std::shared_ptr<AccelerationStructureGenerationVk> mGeneration;
    std::shared_ptr<SoftwareAccelerationStructureGenerationVk> mStagedSoftwareBottom;
    std::shared_ptr<SoftwareBvhTopGenerationVk> mStagedSoftwareTop;
};
}  // namespace rx
#endif
