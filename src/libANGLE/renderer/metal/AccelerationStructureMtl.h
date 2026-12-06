// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
#ifndef LIBANGLE_RENDERER_METAL_ACCELERATIONSTRUCTUREMTL_H_
#define LIBANGLE_RENDERER_METAL_ACCELERATIONSTRUCTUREMTL_H_

#include "common/SoftwareRayQuerySceneABI.h"
#include "libANGLE/renderer/AccelerationStructureImpl.h"
#include "libANGLE/renderer/SoftwareBvhLayout.h"
#include "libANGLE/renderer/metal/mtl_command_buffer.h"
#include "libANGLE/renderer/metal/mtl_resources.h"

namespace rx
{
// Each build is immutable. A TLAS pins the precise BLAS generations it was built
// against; later rebuilds of the GL names do not alter already queued traversal.
class AccelerationStructureGenerationMtl final : public mtl::Resource
{
  public:
    AccelerationStructureGenerationMtl(id<MTLAccelerationStructure> structure, size_t bytes);
    size_t estimatedByteSize() const override { return mBytes; }
    id getID() const override { return mStructure.get(); }
    id<MTLAccelerationStructure> get() const { return mStructure.get(); }
    std::vector<std::shared_ptr<AccelerationStructureGenerationMtl>> children;

  private:
    angle::ObjCPtr<id<MTLAccelerationStructure>> mStructure;
    size_t mBytes;
};

// Immutable GPU snapshots and bounds for an unpublished software BLAS candidate.
// The root status is not yet consumed, so this is not a usable GL generation.
struct SoftwareAccelerationStructureGenerationMtl
{
    mtl::BufferRef nodes, geometry, indices;
    software_bvh::Layout layout = {};
    size_t geometrySnapshotBytes = 0, indexSnapshotBytes = 0;
    uint32_t geometryOffsetWords = 0, geometryStrideWords = 0;
    uint32_t indexOffsetBytes = 0, indexType = 0, vertexCount = 0, geometryType = 0;
};

struct SoftwareBvhArenaEntryMtl
{
    uint32_t nodeBase, leafBase, primitiveCount, geometryOffsetWords;
    uint32_t geometryStrideWords, indexOffsetBytes, indexType, geometryType;
};
// Entries preserve input order, and repeated generations share packed offsets.
struct SoftwareBvhArenaGenerationMtl
{
    mtl::BufferRef nodes, geometry, indices;
    size_t nodeBytes = 0, geometryBytes = 0, indexBytes = 0;
    std::vector<SoftwareBvhArenaEntryMtl> entries;
};

struct SoftwareBvhInstanceMtl
{
    std::shared_ptr<SoftwareAccelerationStructureGenerationMtl> blas;
    std::array<GLfloat, 12> transform;
    uint32_t mask, customIndex, flags;
};
// Private candidate: root status and shader integration have not been handled.
struct SoftwareBvhTopGenerationMtl
{
    std::shared_ptr<SoftwareBvhArenaGenerationMtl> arena;
    mtl::BufferRef world, instanceInput;
    software_bvh::Layout layout = {};
    uint32_t recordOffsetWords = 0;
    // The caller must reserve five non-overlapping buffer slots for this stage.
    // This internal ABI is not yet connected to public shader lowering.
    static constexpr uint32_t kBindingCount = angle::software_ray::kScenePartCount;
    angle::Result bindForShader(ContextMtl *context, gl::ShaderType stage,
                                mtl::RenderCommandEncoder *render,
                                mtl::ComputeCommandEncoder *compute,
                                uint32_t firstBinding) const;
    // Four buffer references and one uint4 use five argument IDs per scene.
    // The caller owns, maps and flushes the argument buffer.
    angle::Result encodeArgumentBuffer(ContextMtl *context, gl::ShaderType stage,
                                       mtl::RenderCommandEncoder *render,
                                       mtl::ComputeCommandEncoder *compute,
                                       id<MTLArgumentEncoder> encoder,
                                       uint32_t sceneBinding) const;
};

class AccelerationStructureMtl final : public AccelerationStructureImpl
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

    // Internal software BVH construction; does not expose the extension.
    angle::Result buildSoftwareTopLevel(
        const gl::Context *context, const std::vector<SoftwareBvhInstanceMtl> &instances,
        std::shared_ptr<SoftwareBvhTopGenerationMtl> *out);
    angle::Result buildSoftwareBvhInstances(ContextMtl *context, const mtl::BufferRef &bottom,
        const mtl::BufferRef &instances, const mtl::BufferRef &world,
        uint32_t bottomNodeCount, uint32_t instanceCount, uint32_t leafCount);
    angle::Result buildSoftwareBvhArena(
        const gl::Context *context,
        const std::vector<std::shared_ptr<SoftwareAccelerationStructureGenerationMtl>> &sources,
        std::shared_ptr<SoftwareBvhArenaGenerationMtl> *out);
    angle::Result buildSoftwareTriangles(
        const gl::Context *context, const gl::AccelerationStructureTriangles &triangles,
        std::shared_ptr<SoftwareAccelerationStructureGenerationMtl> *out);
    angle::Result buildSoftwareAabbs(
        const gl::Context *context, const gl::AccelerationStructureAabbs &aabbs,
        std::shared_ptr<SoftwareAccelerationStructureGenerationMtl> *out);
    struct SoftwareBvhGeometry
    {
        uint32_t nodeBase, leafCount, primitiveCount, geometryType;
        uint32_t geometryOpaque, geometryOffsetWords, geometryStrideWords, vertexCount;
        uint32_t indexOffsetBytes, indexType;
    };
    angle::Result buildSoftwareBvhGeometry(ContextMtl *context, const mtl::BufferRef &tree,
                                           const mtl::BufferRef &geometry, const mtl::BufferRef &indices,
                                           const SoftwareBvhGeometry &params);
    angle::Result buildSoftwareBvhLevels(ContextMtl *context, const mtl::BufferRef &tree,
                                         uint32_t nodeBase, uint32_t leafCount);
    const auto &getGeneration() const { return mGeneration; }
    void useForRead(mtl::RenderCommandEncoder *render,
                    mtl::ComputeCommandEncoder *compute,
                    gl::ShaderType stage) const;

  private:
    angle::Result buildSoftwareBottomLevel(
        const gl::Context *context, gl::Buffer *geometry, uint64_t geometryOffset,
        uint64_t geometryBytes, uint32_t geometryStrideWords, uint32_t vertexCount,
        gl::Buffer *indices, uint64_t indexOffset, uint64_t indexBytes,
        uint32_t indexType, uint32_t primitiveCount, uint32_t geometryType,
        std::shared_ptr<SoftwareAccelerationStructureGenerationMtl> *out);
    angle::Result build(ContextMtl *context,
                        MTLAccelerationStructureDescriptor *descriptor,
                        const std::vector<mtl::ResourceRef> &inputs,
                        std::vector<std::shared_ptr<AccelerationStructureGenerationMtl>> children);
    std::shared_ptr<AccelerationStructureGenerationMtl> mGeneration;
    std::shared_ptr<SoftwareAccelerationStructureGenerationMtl> mStagedSoftwareBottom;
    std::shared_ptr<SoftwareBvhTopGenerationMtl> mStagedSoftwareTop;
    angle::ObjCPtr<id<MTLFunction>> mSoftwareBvhLevelFunction;
    angle::ObjCPtr<id<MTLFunction>> mSoftwareBvhLeavesFunction;
    angle::ObjCPtr<id<MTLFunction>> mSoftwareBvhInstancesFunction;
};
}  // namespace rx
#endif
