// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
#include "libANGLE/renderer/metal/AccelerationStructureMtl.h"
#include "common/unsafe_buffers.h"
#include "libANGLE/renderer/metal/BufferMtl.h"
#include "libANGLE/renderer/metal/ContextMtl.h"
#include "libANGLE/renderer/metal/DisplayMtl.h"
#include "libANGLE/renderer/metal/mtl_utils.h"
#include <unordered_map>

namespace rx
{
namespace
{
angle::Result CheckSoftwareBuildStatus(const gl::Context *glContext,
                                       angle::EntryPoint entryPoint,
                                       const mtl::BufferRef &nodes)
{
    ContextMtl *context = mtl::GetImpl(glContext);
    mtl::BufferRef readback;
    ANGLE_TRY(mtl::Buffer::MakeBufferWithStorageMode(context, MTLStorageModeShared, sizeof(float),
                                                     &readback));
    context->getBlitCommandEncoder()->copyBuffer(nodes, software_bvh::kRootStatusOffset,
                                                 readback, 0, sizeof(float));
    const auto data = readback->mapReadOnly(context, 0, sizeof(float));
    float status;
    memcpy(&status, data.data(), sizeof(status));
    readback->unmapNoFlush(context);
    ANGLE_TRY(context->checkCommandBufferError());
    if (!(status >= 0.0f))
    {
        glContext->getMutableErrorSetForValidation()->validationError(
            entryPoint, GL_INVALID_OPERATION, "Software BVH construction failed");
        return angle::Result::Stop;
    }
    return angle::Result::Continue;
}
}  // namespace

AccelerationStructureGenerationMtl::AccelerationStructureGenerationMtl(
    id<MTLAccelerationStructure> structure,
    size_t bytes)
    : mStructure(structure), mBytes(bytes)
{}

void AccelerationStructureMtl::onDestroy(const gl::Context *)
{
    mGeneration.reset();
    mStagedSoftwareBottom.reset();
    mStagedSoftwareTop.reset();
}

angle::Result AccelerationStructureMtl::buildSoftwareBvhInstances(
    ContextMtl *context, const mtl::BufferRef &bottom, const mtl::BufferRef &instances,
    const mtl::BufferRef &world, uint32_t bottomNodeCount, uint32_t instanceCount,
    uint32_t leafCount)
{
    ANGLE_CHECK(context, leafCount && (leafCount & (leafCount - 1)) == 0 &&
        leafCount <= (uint32_t{1} << 30), "Invalid software TLAS leaf count", GL_INVALID_VALUE);
    const uint64_t nodeCount = uint64_t(leafCount) * 2 - 1;
    const uint64_t recordOffset = nodeCount * 2;
    const uint64_t worldBytes =
        recordOffset * 16 + uint64_t(instanceCount) * software_bvh::kWorldBytesPerInstance;
    ANGLE_CHECK(context, bottom && instances && world && world != bottom && world != instances &&
        bottomNodeCount && instanceCount && leafCount && (leafCount & (leafCount - 1)) == 0 &&
        leafCount <= (uint32_t{1} << 30) && instanceCount <= leafCount &&
        worldBytes / 16 <= UINT32_MAX && worldBytes <= world->size() &&
        uint64_t(bottomNodeCount) * 32 <= bottom->size() &&
        uint64_t(instanceCount) * 96 <= instances->size(),
        "Invalid software TLAS buffers", GL_INVALID_VALUE);
    if (!mSoftwareBvhInstancesFunction)
    {
        id<MTLLibrary> library = context->getDisplay()->getDefaultShadersLib();
        mSoftwareBvhInstancesFunction = angle::adoptObjCPtr([library newFunctionWithName:@"softwareBvhInstances"]);
        ANGLE_CHECK(context, mSoftwareBvhInstancesFunction, "Missing software TLAS shader", GL_INVALID_OPERATION);
    }
    angle::ObjCPtr<id<MTLComputePipelineState>> pipeline;
    ANGLE_TRY(context->getPipelineCache().getComputePipeline(context, mSoftwareBvhInstancesFunction, &pipeline));
    const NSUInteger group = std::min(NSUInteger(64),
        std::min([pipeline.get() maxTotalThreadsPerThreadgroup],
                 [context->getMetalDevice().get() maxThreadsPerThreadgroup].width));
    ANGLE_CHECK(context, group, "No software TLAS compute threads", GL_INVALID_OPERATION);
    struct Params { uint32_t leaves, instances, bottoms, records, first, padding[3]; };
    auto *encoder = context->getComputeCommandEncoder();
    encoder->setComputePipelineState(pipeline);
    encoder->setBuffer(bottom, 0, 0);
    encoder->setBuffer(instances, 0, 1);
    encoder->setBufferForWrite(world, 0, 2);
    const uint64_t capacity = uint64_t(group) * 65535;
    for (uint32_t first = 0; first < leafCount;)
    {
        uint32_t batch = static_cast<uint32_t>(std::min(uint64_t(leafCount - first), capacity));
        Params params = {leafCount, instanceCount, bottomNodeCount, uint32_t(recordOffset), first, {0,0,0}};
        encoder->setData(params, 3);
        encoder->dispatch(MTLSizeMake((uint64_t(batch) + group - 1) / group, 1, 1), MTLSizeMake(group, 1, 1));
        first += batch;
    }
    return buildSoftwareBvhLevels(context, world, 0, leafCount);
}

angle::Result AccelerationStructureMtl::buildSoftwareTopLevel(
    const gl::Context *glContext, const std::vector<SoftwareBvhInstanceMtl> &instances,
    std::shared_ptr<SoftwareBvhTopGenerationMtl> *out)
{
    ContextMtl *context = mtl::GetImpl(glContext);
    ANGLE_CHECK(context, out && !instances.empty() && instances.size() <= UINT32_MAX,
                "Invalid software TLAS instances", GL_INVALID_VALUE);
    const GLint64 glLimit = glContext->getCaps().maxShaderStorageBlockSize;
    const uint64_t deviceLimit = [context->getMetalDevice().get() maxBufferLength];
    ANGLE_CHECK(context, glLimit > 0 && deviceLimit > 0, "No software TLAS storage", GL_INVALID_OPERATION);
    const auto maxThreads = [context->getMetalDevice().get() maxThreadsPerThreadgroup];
    const uint32_t groupSize = static_cast<uint32_t>(std::min(NSUInteger(64), maxThreads.width));
    software_bvh::Limits limits = {std::min(uint64_t(glLimit), deviceLimit), deviceLimit,
        static_cast<uint32_t>(std::min(maxThreads.width, NSUInteger(UINT32_MAX))), groupSize, 65535};
    auto candidate = std::make_shared<SoftwareBvhTopGenerationMtl>();
    const uint32_t count = static_cast<uint32_t>(instances.size());
    ANGLE_CHECK(context, software_bvh::MakeLayout(count, groupSize, limits, &candidate->layout),
                "Software TLAS exceeds device limits", GL_OUT_OF_MEMORY);
    const uint64_t worldBytes =
        candidate->layout.boundsBytes + uint64_t(count) * software_bvh::kWorldBytesPerInstance;
    const uint64_t inputBytes = uint64_t(count) * 96;
    ANGLE_CHECK(context, worldBytes / 16 <= UINT32_MAX && worldBytes <= limits.maxStorageBlockBytes &&
        worldBytes <= limits.maxAllocationBytes && inputBytes <= limits.maxStorageBlockBytes &&
        inputBytes <= limits.maxAllocationBytes, "Software TLAS buffers exceed limits", GL_OUT_OF_MEMORY);
    std::vector<std::shared_ptr<SoftwareAccelerationStructureGenerationMtl>> sources;
    sources.reserve(count);
    for (const auto &instance : instances) sources.push_back(instance.blas);
    ANGLE_TRY(buildSoftwareBvhArena(glContext, sources, &candidate->arena));
    struct alignas(16) InstanceInput
    {
        std::array<GLfloat, 12> transform;
        uint32_t metadata[4], blas0[4], blas1[4];
    };
    static_assert(sizeof(InstanceInput) == 96, "TLAS input layout");
    std::vector<InstanceInput> records(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto &instance = instances[i];
        const auto &entry = candidate->arena->entries[i];
        records[i] = {instance.transform,
                      {instance.mask, instance.customIndex, instance.flags, entry.nodeBase},
                      {entry.leafBase, entry.primitiveCount, entry.geometryOffsetWords,
                       entry.geometryStrideWords},
                      {entry.indexOffsetBytes, entry.indexType, 0, 0}};
    }
    ANGLE_TRY(mtl::Buffer::MakeBuffer(context, inputBytes, &candidate->instanceInput));
    auto mapped = candidate->instanceInput->mapNoSync(context);
    ANGLE_UNSAFE_TODO(memcpy(mapped.data(), records.data(), static_cast<size_t>(inputBytes)));
    candidate->instanceInput->unmapAndFlushSubset(context, 0, static_cast<size_t>(inputBytes));
    ANGLE_TRY(mtl::Buffer::MakeBufferWithStorageMode(context, MTLStorageModePrivate, worldBytes,
                                                     &candidate->world));
    candidate->recordOffsetWords = candidate->layout.nodeCount * 2;
    ANGLE_TRY(buildSoftwareBvhInstances(context, candidate->arena->nodes, candidate->instanceInput,
        candidate->world, static_cast<uint32_t>(candidate->arena->nodeBytes / 32), count,
        candidate->layout.leafCount));
    // The caller validates the GPU-produced root before publishing.
    *out = std::move(candidate);
    return angle::Result::Continue;
}

angle::Result SoftwareBvhTopGenerationMtl::bindForShader(
    ContextMtl *context, gl::ShaderType stage, mtl::RenderCommandEncoder *render,
    mtl::ComputeCommandEncoder *compute, uint32_t firstBinding) const
{
    ANGLE_CHECK(context, arena && world && arena->nodes && arena->geometry && arena->indices &&
        ((compute && !render && stage == gl::ShaderType::Compute) ||
         (render && !compute && (stage == gl::ShaderType::Vertex || stage == gl::ShaderType::Fragment))) &&
        firstBinding <= mtl::kMaxShaderBuffers - kBindingCount,
        "Invalid software ray-query shader bindings", GL_INVALID_OPERATION);
    const std::array<mtl::BufferRef, 4> buffers = {world, arena->nodes, arena->geometry, arena->indices};
    const std::array<uint32_t, 4> metadata = {layout.leafBase, layout.primitiveCount,
                                               recordOffsetWords, 0};
    for (uint32_t i = 0; i < buffers.size(); ++i)
    {
        // setBuffer records read dependencies and retains the resource for
        // queued work, including if the owning GL object is rebuilt/deleted.
        if (compute) compute->setBuffer(buffers[i], 0, firstBinding + i);
        else render->setBuffer(stage, buffers[i], 0, firstBinding + i);
    }
    if (compute) compute->setData(metadata, firstBinding + 4);
    else render->setData(stage, metadata, firstBinding + 4);
    return angle::Result::Continue;
}

angle::Result SoftwareBvhTopGenerationMtl::encodeArgumentBuffer(
    ContextMtl *context, gl::ShaderType stage, mtl::RenderCommandEncoder *render,
    mtl::ComputeCommandEncoder *compute, id<MTLArgumentEncoder> encoder,
    uint32_t sceneBinding) const
{
    uint32_t metadataIndex = 0;
    ANGLE_CHECK(context, arena && world && arena->nodes && arena->geometry && arena->indices &&
        encoder && angle::software_ray::MetalArgumentIndex(
                       sceneBinding, angle::software_ray::ScenePart::Metadata, &metadataIndex) &&
        ((compute && !render && stage == gl::ShaderType::Compute) ||
         (render && !compute && (stage == gl::ShaderType::Vertex || stage == gl::ShaderType::Fragment))),
        "Invalid software ray-query argument buffer", GL_INVALID_OPERATION);
    const uint32_t base = metadataIndex - static_cast<uint32_t>(angle::software_ray::ScenePart::Metadata);
    const std::array<mtl::BufferRef, 4> buffers = {world, arena->nodes, arena->geometry, arena->indices};
    for (uint32_t i = 0; i < buffers.size(); ++i)
    {
        [encoder setBuffer:buffers[i]->get() offset:0 atIndex:base + i];
        if (compute)
            compute->useResource(buffers[i], MTLResourceUsageRead);
        else
            render->useResource(buffers[i], MTLResourceUsageRead,
                stage == gl::ShaderType::Vertex ? MTLRenderStageVertex : MTLRenderStageFragment);
    }
    const std::array<uint32_t, 4> metadata = {layout.leafBase, layout.primitiveCount,
                                               recordOffsetWords, 0};
    void *destination = [encoder constantDataAtIndex:metadataIndex];
    ANGLE_CHECK(context, destination, "Missing software ray-query argument metadata", GL_INVALID_OPERATION);
    memcpy(destination, metadata.data(), sizeof(metadata));
    return angle::Result::Continue;
}

angle::Result AccelerationStructureMtl::stageSoftwareTriangles(
    const gl::Context *context, const gl::AccelerationStructureTriangles &triangles)
{
    std::shared_ptr<SoftwareAccelerationStructureGenerationMtl> candidate;
    ANGLE_TRY(buildSoftwareTriangles(context, triangles, &candidate));
    ANGLE_TRY(CheckSoftwareBuildStatus(context, angle::EntryPoint::GLBuildTriangleAccelerationStructure,
                                      candidate->nodes));
    mStagedSoftwareBottom = std::move(candidate);
    mStagedSoftwareTop.reset();
    return angle::Result::Continue;
}

angle::Result AccelerationStructureMtl::stageSoftwareAabbs(
    const gl::Context *context, const gl::AccelerationStructureAabbs &aabbs)
{
    std::shared_ptr<SoftwareAccelerationStructureGenerationMtl> candidate;
    ANGLE_TRY(buildSoftwareAabbs(context, aabbs, &candidate));
    ANGLE_TRY(CheckSoftwareBuildStatus(context, angle::EntryPoint::GLBuildAabbAccelerationStructure,
                                      candidate->nodes));
    mStagedSoftwareBottom = std::move(candidate);
    mStagedSoftwareTop.reset();
    return angle::Result::Continue;
}

angle::Result AccelerationStructureMtl::stageSoftwareTopLevel(
    const gl::Context *context, const std::deque<gl::AccelerationStructureInstance> &instances,
    GLsizei count)
{
    auto *backend = mtl::GetImpl(context);
    ANGLE_CHECK(backend, count > 0 && static_cast<size_t>(count) <= instances.size(),
                "Invalid staged TLAS instances", GL_INVALID_VALUE);
    std::vector<SoftwareBvhInstanceMtl> resolved;
    resolved.reserve(static_cast<size_t>(count));
    for (GLsizei i = 0; i < count; ++i)
    {
        const auto &instance = instances[static_cast<size_t>(i)];
        ANGLE_CHECK(backend, instance.blas.get() != nullptr, "Missing staged BLAS", GL_INVALID_OPERATION);
        auto *blas = static_cast<AccelerationStructureMtl *>(instance.blas->getImplementation());
        ANGLE_CHECK(backend, blas->mStagedSoftwareBottom != nullptr, "Unbuilt staged BLAS", GL_INVALID_OPERATION);
        resolved.push_back({blas->mStagedSoftwareBottom, instance.transform,
                             instance.mask, instance.customIndex, instance.flags});
    }
    std::shared_ptr<SoftwareBvhTopGenerationMtl> candidate;
    ANGLE_TRY(buildSoftwareTopLevel(context, resolved, &candidate));
    ANGLE_TRY(CheckSoftwareBuildStatus(context, angle::EntryPoint::GLBuildTopLevelAccelerationStructure,
                                      candidate->world));
    mStagedSoftwareTop = std::move(candidate);
    mStagedSoftwareBottom.reset();
    return angle::Result::Continue;
}

angle::Result AccelerationStructureMtl::buildSoftwareBvhArena(
    const gl::Context *glContext,
    const std::vector<std::shared_ptr<SoftwareAccelerationStructureGenerationMtl>> &sources,
    std::shared_ptr<SoftwareBvhArenaGenerationMtl> *out)
{
    ContextMtl *context = mtl::GetImpl(glContext);
    ANGLE_CHECK(context, out && !sources.empty(), "Invalid software BLAS arena", GL_INVALID_VALUE);
    const GLint64 glLimit = glContext->getCaps().maxShaderStorageBlockSize;
    ANGLE_CHECK(context, glLimit > 0, "No software BLAS storage", GL_INVALID_OPERATION);
    const uint64_t limit = std::min({uint64_t(glLimit),
        uint64_t([context->getMetalDevice().get() maxBufferLength]), uint64_t(UINT32_MAX)});
    auto arena = std::make_shared<SoftwareBvhArenaGenerationMtl>();
    std::unordered_map<const SoftwareAccelerationStructureGenerationMtl *, size_t> unique;
    std::vector<std::shared_ptr<SoftwareAccelerationStructureGenerationMtl>> distinct;
    for (const auto &source : sources)
    {
        ANGLE_CHECK(context, source && source->nodes && source->geometry &&
            source->geometrySnapshotBytes && source->geometrySnapshotBytes % 4 == 0 &&
            source->geometrySnapshotBytes <= source->geometry->size() &&
            source->layout.leafCount && (source->layout.leafCount & (source->layout.leafCount - 1)) == 0 &&
            source->layout.primitiveCount <= source->layout.leafCount &&
            uint64_t(source->layout.nodeCount) == uint64_t(source->layout.leafCount) * 2 - 1 &&
            source->layout.leafBase == source->layout.leafCount - 1 &&
            source->layout.boundsBytes == uint64_t(source->layout.nodeCount) * 32 &&
            source->layout.boundsBytes <= source->nodes->size() && source->indexType <= 2 &&
            (source->indexType == 0 ? source->indexSnapshotBytes == 0 :
                (source->indices && source->indexSnapshotBytes && source->indexSnapshotBytes % 4 == 0 &&
                 source->indexSnapshotBytes <= source->indices->size())),
            "Invalid software BLAS candidate", GL_INVALID_VALUE);
        auto found = unique.find(source.get());
        if (found != unique.end())
        {
            arena->entries.push_back(arena->entries[found->second]);
            continue;
        }
        ANGLE_CHECK(context, arena->nodeBytes <= limit && source->layout.boundsBytes <= limit - arena->nodeBytes &&
            arena->geometryBytes <= limit && source->geometrySnapshotBytes <= limit - arena->geometryBytes &&
            arena->indexBytes <= limit && source->indexSnapshotBytes <= limit - arena->indexBytes &&
            arena->nodeBytes / 32 <= UINT32_MAX && arena->geometryBytes / 4 <= UINT32_MAX &&
            arena->geometryBytes / 4 + source->geometryOffsetWords <= UINT32_MAX &&
            arena->indexBytes + source->indexOffsetBytes <= UINT32_MAX,
            "Software BLAS arena exceeds device limits", GL_OUT_OF_MEMORY);
        SoftwareBvhArenaEntryMtl entry = {
            static_cast<uint32_t>(arena->nodeBytes / 32), source->layout.leafBase,
            source->layout.primitiveCount,
            static_cast<uint32_t>(arena->geometryBytes / 4 + source->geometryOffsetWords),
            source->geometryStrideWords,
            static_cast<uint32_t>(arena->indexBytes + source->indexOffsetBytes),
            source->indexType, source->geometryType};
        unique.emplace(source.get(), arena->entries.size());
        distinct.push_back(source);
        arena->entries.push_back(entry);
        arena->nodeBytes += source->layout.boundsBytes;
        arena->geometryBytes += source->geometrySnapshotBytes;
        arena->indexBytes += source->indexSnapshotBytes;
    }
    const size_t allocatedIndexBytes = std::max(size_t{4}, arena->indexBytes);
    ANGLE_CHECK(context, allocatedIndexBytes <= limit, "Software BLAS indices exceed device limits", GL_OUT_OF_MEMORY);
    ANGLE_TRY(mtl::Buffer::MakeBufferWithStorageMode(context, MTLStorageModePrivate, arena->nodeBytes, &arena->nodes));
    ANGLE_TRY(mtl::Buffer::MakeBufferWithStorageMode(context, MTLStorageModePrivate, arena->geometryBytes, &arena->geometry));
    ANGLE_TRY(mtl::Buffer::MakeBufferWithStorageMode(context, MTLStorageModePrivate, allocatedIndexBytes, &arena->indices));
    auto *blit = context->getBlitCommandEncoder();
    size_t nodeOffset = 0, geometryOffset = 0, indexOffset = 0;
    for (const auto &source : distinct)
    {
        blit->copyBuffer(source->nodes, 0, arena->nodes, nodeOffset, source->layout.boundsBytes);
        blit->copyBuffer(source->geometry, 0, arena->geometry, geometryOffset, source->geometrySnapshotBytes);
        if (source->indexSnapshotBytes)
            blit->copyBuffer(source->indices, 0, arena->indices, indexOffset, source->indexSnapshotBytes);
        nodeOffset += source->layout.boundsBytes;
        geometryOffset += source->geometrySnapshotBytes;
        indexOffset += source->indexSnapshotBytes;
    }
    // Build status remains in the copied roots and has not been consumed.
    *out = std::move(arena);
    return angle::Result::Continue;
}

angle::Result AccelerationStructureMtl::buildSoftwareBottomLevel(
    const gl::Context *glContext, gl::Buffer *geometryBuffer, uint64_t geometryOffset,
    uint64_t geometryBytes, uint32_t geometryStrideWords, uint32_t vertexCount,
    gl::Buffer *indexBuffer, uint64_t indexOffset, uint64_t indexBytes,
    uint32_t indexType, uint32_t primitiveCount, uint32_t geometryType,
    std::shared_ptr<SoftwareAccelerationStructureGenerationMtl> *out)
{
    ContextMtl *context = mtl::GetImpl(glContext);
    ANGLE_CHECK(context, out && geometryBuffer && primitiveCount, "Invalid software BLAS", GL_INVALID_VALUE);
    const GLint64 glLimit = glContext->getCaps().maxShaderStorageBlockSize;
    const uint64_t deviceLimit = [context->getMetalDevice().get() maxBufferLength];
    ANGLE_CHECK(context, glLimit > 0 && deviceLimit > 0, "No software BLAS storage", GL_INVALID_OPERATION);
    const auto maxThreads = [context->getMetalDevice().get() maxThreadsPerThreadgroup];
    const uint32_t groupSize = static_cast<uint32_t>(std::min(NSUInteger(64), maxThreads.width));
    software_bvh::Limits limits = {std::min(uint64_t(glLimit), deviceLimit), deviceLimit,
                                   static_cast<uint32_t>(std::min(maxThreads.width, NSUInteger(UINT32_MAX))),
                                   groupSize, 65535};
    auto candidate = std::make_shared<SoftwareAccelerationStructureGenerationMtl>();
    ANGLE_CHECK(context, software_bvh::MakeLayout(primitiveCount, groupSize, limits, &candidate->layout),
                "Software BLAS exceeds device limits", GL_OUT_OF_MEMORY);
    ANGLE_TRY(mtl::Buffer::MakeBufferWithStorageMode(context, MTLStorageModePrivate,
                                                     candidate->layout.boundsBytes, &candidate->nodes));
    auto snapshot = [&](gl::Buffer *source, uint64_t offset, uint64_t bytes,
                        mtl::BufferRef *destination, uint32_t *prefixOut,
                        size_t *snapshotBytes) -> angle::Result {
        const uint64_t alignedOffset = offset & ~uint64_t{3};
        const uint64_t prefix = offset - alignedOffset;
        ANGLE_CHECK(context, bytes && bytes <= UINT64_MAX - prefix - 3,
                    "Invalid software geometry range", GL_INVALID_VALUE);
        const uint64_t written = prefix + bytes;
        const uint64_t allocation = (written + 3) & ~uint64_t{3};
        // A Metal backing buffer may be larger than the GL buffer. Validate
        // against the logical size before reading any application data.
        const GLint64 logicalSize = source->getSize();
        ANGLE_CHECK(context, logicalSize >= 0 && offset <= uint64_t(logicalSize) &&
                                 bytes <= uint64_t(logicalSize) - offset,
                    "Software geometry exceeds GL buffer range", GL_INVALID_VALUE);
        mtl::BufferRef src = mtl::GetImpl(source)->getCurrentBuffer();
        ANGLE_CHECK(context, src && alignedOffset <= src->size() && written <= src->size() - alignedOffset &&
                                 allocation <= limits.maxStorageBlockBytes && allocation <= limits.maxAllocationBytes,
                    "Software geometry exceeds buffer limits", GL_INVALID_VALUE);
        ANGLE_TRY(mtl::Buffer::MakeBufferWithStorageMode(context, MTLStorageModePrivate,
                                                         allocation, destination));
        auto *encoder = context->getBlitCommandEncoder();
        if (allocation != written)
            encoder->fillBuffer(*destination, NSMakeRange(0, static_cast<NSUInteger>(allocation)), 0);
        encoder->copyBuffer(src, static_cast<size_t>(alignedOffset), *destination, 0,
                            static_cast<size_t>(written));
        *prefixOut = static_cast<uint32_t>(prefix);
        *snapshotBytes = static_cast<size_t>(allocation);
        return angle::Result::Continue;
    };
    uint32_t geometryPrefix = 0;
    ANGLE_TRY(snapshot(geometryBuffer, geometryOffset, geometryBytes, &candidate->geometry,
                       &geometryPrefix, &candidate->geometrySnapshotBytes));
    ANGLE_CHECK(context, geometryPrefix % 4 == 0, "Unaligned software geometry", GL_INVALID_VALUE);
    uint32_t indexPrefix = 0;
    if (indexBuffer)
        ANGLE_TRY(snapshot(indexBuffer, indexOffset, indexBytes, &candidate->indices,
                           &indexPrefix, &candidate->indexSnapshotBytes));
    candidate->geometryOffsetWords = geometryPrefix / 4;
    candidate->geometryStrideWords = geometryStrideWords;
    candidate->indexOffsetBytes = indexPrefix;
    candidate->indexType = indexType;
    candidate->vertexCount = vertexCount;
    candidate->geometryType = geometryType;
    SoftwareBvhGeometry params = {0, candidate->layout.leafCount, primitiveCount, geometryType,
                                  0, candidate->geometryOffsetWords, geometryStrideWords,
                                  vertexCount, indexPrefix, indexType};
    ANGLE_TRY(buildSoftwareBvhGeometry(context, candidate->nodes, candidate->geometry,
                                       candidate->indices, params));
    // The root may report a GPU build error. Do not publish this candidate.
    *out = std::move(candidate);
    return angle::Result::Continue;
}

angle::Result AccelerationStructureMtl::buildSoftwareTriangles(
    const gl::Context *context, const gl::AccelerationStructureTriangles &triangles,
    std::shared_ptr<SoftwareAccelerationStructureGenerationMtl> *out)
{
    ContextMtl *mtlContext = mtl::GetImpl(context);
    ANGLE_CHECK(mtlContext, triangles.vertexBuffer && triangles.vertexOffset >= 0 &&
        triangles.vertexOffset % 4 == 0 && triangles.vertexCount >= 3 &&
        triangles.vertexStride >= 12 && triangles.vertexStride % 4 == 0 &&
        (triangles.indexBuffer ?
             (triangles.indexOffset >= 0 && triangles.indexCount > 0 && triangles.indexCount % 3 == 0 &&
              (triangles.indexType == GL_UNSIGNED_SHORT || triangles.indexType == GL_UNSIGNED_INT) &&
              triangles.indexOffset % (triangles.indexType == GL_UNSIGNED_SHORT ? 2 : 4) == 0) :
             (triangles.indexOffset == 0 && triangles.indexCount == 0 && triangles.indexType == GL_NONE &&
              triangles.vertexCount % 3 == 0)), "Invalid software triangles", GL_INVALID_VALUE);
    const uint32_t count = triangles.indexBuffer ? triangles.indexCount / 3 : triangles.vertexCount / 3;
    const uint64_t bytes = uint64_t(triangles.vertexCount - 1) * triangles.vertexStride + 12;
    const uint32_t indexType = !triangles.indexBuffer ? 0 : triangles.indexType == GL_UNSIGNED_SHORT ? 1 : 2;
    const uint64_t indexBytes = triangles.indexBuffer ? uint64_t(triangles.indexCount) * (indexType == 1 ? 2 : 4) : 0;
    return buildSoftwareBottomLevel(context, triangles.vertexBuffer, triangles.vertexOffset, bytes,
        triangles.vertexStride / 4, triangles.vertexCount, triangles.indexBuffer, triangles.indexOffset,
        indexBytes, indexType, count, 0, out);
}

angle::Result AccelerationStructureMtl::buildSoftwareAabbs(
    const gl::Context *context, const gl::AccelerationStructureAabbs &aabbs,
    std::shared_ptr<SoftwareAccelerationStructureGenerationMtl> *out)
{
    ContextMtl *mtlContext = mtl::GetImpl(context);
    ANGLE_CHECK(mtlContext, aabbs.buffer && aabbs.offset >= 0 && aabbs.offset % 4 == 0 &&
        aabbs.count > 0 && aabbs.stride >= 24 && aabbs.stride % 4 == 0,
        "Invalid software AABBs", GL_INVALID_VALUE);
    const uint64_t bytes = uint64_t(aabbs.count - 1) * aabbs.stride + 24;
    return buildSoftwareBottomLevel(context, aabbs.buffer, aabbs.offset, bytes, aabbs.stride / 4,
                                   0, nullptr, 0, 0, 0, aabbs.count, 1, out);
}

angle::Result AccelerationStructureMtl::buildSoftwareBvhGeometry(
    ContextMtl *context, const mtl::BufferRef &tree, const mtl::BufferRef &geometry,
    const mtl::BufferRef &indices, const SoftwareBvhGeometry &p)
{
    const bool triangles = p.geometryType == 0;
    ANGLE_CHECK(context, tree && geometry && tree != geometry && (!indices || tree != indices) &&
        p.leafCount && (p.leafCount & (p.leafCount - 1)) == 0 && p.leafCount <= (uint32_t{1} << 30) &&
        p.primitiveCount <= p.leafCount && p.geometryType <= 1 && p.geometryOpaque <= 1 && p.indexType <= 2 &&
        (triangles || p.indexType == 0) && (p.indexType == 0 || indices) &&
        p.geometryStrideWords >= (triangles ? 3u : 6u) &&
        (!triangles || !p.primitiveCount || p.vertexCount) &&
        (!triangles || p.indexType != 0 || uint64_t(p.primitiveCount) * 3 <= p.vertexCount) &&
        (p.indexType == 0 || p.indexOffsetBytes % (p.indexType == 1 ? 2 : 4) == 0),
        "Invalid software BVH geometry", GL_INVALID_VALUE);
    const uint64_t elements = triangles ? p.vertexCount : p.primitiveCount;
    const uint64_t endWords = elements ? uint64_t(p.geometryOffsetWords) +
        (elements - 1) * p.geometryStrideWords + (triangles ? 3 : 6) : 1;
    const uint64_t indexEnd = p.indexType == 0 ? 0 : uint64_t(p.indexOffsetBytes) +
        uint64_t(p.primitiveCount) * 3 * (p.indexType == 1 ? 2 : 4);
    const uint64_t indexBytes = p.indexType == 0 ? 4 : std::max(uint64_t{4}, (indexEnd + 3) & ~uint64_t{3});
    const uint64_t endNode = uint64_t(p.nodeBase) + uint64_t(p.leafCount) * 2 - 1;
    const mtl::BufferRef &indexBuffer = indices ? indices : geometry;
    ANGLE_CHECK(context, endWords <= uint64_t{UINT32_MAX} + 1 && endWords * 4 <= geometry->size() &&
        indexEnd <= UINT32_MAX && indexBytes <= indexBuffer->size() &&
        endNode <= UINT32_MAX && endNode * 32 <= tree->size(),
        "Software BVH geometry exceeds buffer bounds", GL_INVALID_VALUE);
    if (!mSoftwareBvhLeavesFunction)
    {
        id<MTLLibrary> library = context->getDisplay()->getDefaultShadersLib();
        mSoftwareBvhLeavesFunction = angle::adoptObjCPtr([library newFunctionWithName:@"softwareBvhLeaves"]);
        ANGLE_CHECK(context, mSoftwareBvhLeavesFunction, "Missing software BVH leaves shader", GL_INVALID_OPERATION);
    }
    angle::ObjCPtr<id<MTLComputePipelineState>> pipeline;
    ANGLE_TRY(context->getPipelineCache().getComputePipeline(context, mSoftwareBvhLeavesFunction, &pipeline));
    const NSUInteger groupSize = std::min(NSUInteger(64),
        std::min([pipeline.get() maxTotalThreadsPerThreadgroup],
                 [context->getMetalDevice().get() maxThreadsPerThreadgroup].width));
    ANGLE_CHECK(context, groupSize, "No software BVH compute threads", GL_INVALID_OPERATION);
    struct ShaderParams { SoftwareBvhGeometry geometry; uint32_t baseInvocation, padding; };
    static_assert(sizeof(ShaderParams) == 48, "Metal BVH geometry parameter layout");
    auto *encoder = context->getComputeCommandEncoder();
    encoder->setComputePipelineState(pipeline);
    encoder->setBufferForWrite(tree, 0, 0);
    encoder->setBuffer(geometry, 0, 1);
    encoder->setBuffer(indexBuffer, 0, 2);
    const uint64_t capacity = uint64_t(groupSize) * 65535;
    for (uint32_t first = 0; first < p.leafCount;)
    {
        uint32_t batch = static_cast<uint32_t>(std::min(uint64_t(p.leafCount - first), capacity));
        ShaderParams params = {p, first, 0};
        encoder->setData(params, 3);
        encoder->dispatch(MTLSizeMake((uint64_t(batch) + groupSize - 1) / groupSize, 1, 1),
                          MTLSizeMake(groupSize, 1, 1));
        first += batch;
    }
    return buildSoftwareBvhLevels(context, tree, p.nodeBase, p.leafCount);
}

angle::Result AccelerationStructureMtl::buildSoftwareBvhLevels(
    ContextMtl *context, const mtl::BufferRef &tree, uint32_t nodeBase, uint32_t leafCount)
{
    ANGLE_CHECK(context, tree && leafCount && (leafCount & (leafCount - 1)) == 0 &&
                             leafCount <= (uint32_t{1} << 30) &&
                             (uint64_t(nodeBase) + uint64_t(leafCount) * 2 - 1) * 32 <= tree->size() &&
                             uint64_t(nodeBase) + uint64_t(leafCount) * 2 - 1 <= UINT32_MAX,
                "Invalid software BVH bounds", GL_INVALID_VALUE);
    if (leafCount == 1) return angle::Result::Continue;
    if (!mSoftwareBvhLevelFunction)
    {
        id<MTLLibrary> library = context->getDisplay()->getDefaultShadersLib();
        mSoftwareBvhLevelFunction = angle::adoptObjCPtr([library newFunctionWithName:@"softwareBvhLevel"]);
        ANGLE_CHECK(context, mSoftwareBvhLevelFunction, "Missing software BVH shader", GL_INVALID_OPERATION);
    }
    angle::ObjCPtr<id<MTLComputePipelineState>> pipeline;
    ANGLE_TRY(context->getPipelineCache().getComputePipeline(context, mSoftwareBvhLevelFunction, &pipeline));
    NSUInteger groupSize = std::min(NSUInteger(64),
        std::min([pipeline.get() maxTotalThreadsPerThreadgroup],
                 [context->getMetalDevice().get() maxThreadsPerThreadgroup].width));
    ANGLE_CHECK(context, groupSize, "No software BVH compute threads", GL_INVALID_OPERATION);
    struct Params { uint32_t nodeBase, firstNode, nodeCount, baseInvocation; };
    constexpr uint32_t kGroupsPerDispatch = 65535;
    for (uint32_t count = leafCount / 2; count; count /= 2)
    {
        // Encoder boundaries order this level after preceding GPU writes.
        context->endEncoding(true);
        auto *encoder = context->getComputeCommandEncoder();
        encoder->setComputePipelineState(pipeline);
        encoder->setBufferForWrite(tree, 0, 0);
        const uint64_t capacity = uint64_t(groupSize) * kGroupsPerDispatch;
        for (uint32_t first = 0; first < count;)
        {
            uint32_t batch = static_cast<uint32_t>(std::min(uint64_t(count - first), capacity));
            Params params = {nodeBase, count - 1, count, first};
            encoder->setData(params, 1);
            encoder->dispatch(MTLSizeMake((uint64_t(batch) + groupSize - 1) / groupSize, 1, 1),
                              MTLSizeMake(groupSize, 1, 1));
            first += batch;
        }
    }
    return angle::Result::Continue;
}

angle::Result AccelerationStructureMtl::build(
    ContextMtl *context,
    MTLAccelerationStructureDescriptor *descriptor,
    const std::vector<mtl::ResourceRef> &inputs,
    std::vector<std::shared_ptr<AccelerationStructureGenerationMtl>> children)
{
    const auto &device = context->getMetalDevice();
    MTLAccelerationStructureSizes sizes =
        [device.get() accelerationStructureSizesWithDescriptor:descriptor];
    auto native = angle::adoptObjCPtr(
        [device.get() newAccelerationStructureWithSize:sizes.accelerationStructureSize]);
    ANGLE_CHECK(context, native, "Cannot allocate Metal acceleration structure", GL_OUT_OF_MEMORY);
    device.setOwnerWithIdentity(native.get());
    mtl::BufferRef scratch;
    ANGLE_TRY(mtl::Buffer::MakeBufferWithStorageMode(context, MTLStorageModePrivate,
                                                     sizes.buildScratchBufferSize, &scratch));
    auto generation = std::make_shared<AccelerationStructureGenerationMtl>(
        native.get(), sizes.accelerationStructureSize);
    generation->children = std::move(children);
    // Ending previous encoders orders GPU geometry writes and preceding builds.
    // Metal's tracked resources also cover cross-command-buffer dependencies.
    auto &commands = context->getNativeCommandBuffer();
    for (const auto &input : inputs)
    {
        commands.setReadDependency(input, false);
    }
    for (const auto &child : generation->children)
    {
        commands.setReadDependency(child, false);
    }
    commands.setWriteDependency(generation, false);
    commands.setWriteDependency(scratch, false);
    id<MTLAccelerationStructureCommandEncoder> encoder =
        [commands.get() accelerationStructureCommandEncoder];
    ANGLE_CHECK(context, encoder, "Cannot create Metal acceleration structure encoder",
                GL_OUT_OF_MEMORY);
    [encoder buildAccelerationStructure:native.get()
                             descriptor:descriptor
                          scratchBuffer:scratch->get()
                    scratchBufferOffset:0];
    [encoder endEncoding];
    mGeneration = std::move(generation);
    return angle::Result::Continue;
}

angle::Result AccelerationStructureMtl::buildTriangles(
    const gl::Context *glContext,
    const gl::AccelerationStructureTriangles &triangles)
{
    ContextMtl *context     = mtl::GetImpl(glContext);
    if (!context->getDisplay()->supportsNativeNGERayQuery())
    {
        // Software candidates are not advertised until shader lowering and
        // status handling are complete. This path remains unreachable from
        // validated public calls while the fallback is disabled.
        ANGLE_CHECK(context, glContext->getClientVersion() >= gl::Version(3, 1),
                    "Software ray queries require GLES 3.1", GL_INVALID_OPERATION);
        return stageSoftwareTriangles(glContext, triangles);
    }
    mtl::BufferRef vertices = mtl::GetImpl(triangles.vertexBuffer)->getCurrentBuffer();
    ANGLE_CHECK(context, vertices, "Missing Metal geometry storage", GL_INVALID_OPERATION);
    @autoreleasepool
    {
        auto geometry               = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
        geometry.vertexBuffer       = vertices->get();
        geometry.vertexBufferOffset = triangles.vertexOffset;
        geometry.vertexStride       = triangles.vertexStride;
        geometry.vertexFormat       = MTLAttributeFormatFloat3;
        geometry.opaque             = NO;
        geometry.allowDuplicateIntersectionFunctionInvocation = NO;
        std::vector<mtl::ResourceRef> inputs                  = {vertices};
        if (triangles.indexBuffer)
        {
            mtl::BufferRef indices = mtl::GetImpl(triangles.indexBuffer)->getCurrentBuffer();
            ANGLE_CHECK(context, indices, "Missing Metal index storage", GL_INVALID_OPERATION);
            geometry.indexBuffer       = indices->get();
            geometry.indexBufferOffset = triangles.indexOffset;
            geometry.indexType =
                triangles.indexType == GL_UNSIGNED_SHORT ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32;
            geometry.triangleCount = triangles.indexCount / 3;
            inputs.push_back(indices);
        }
        else
        {
            geometry.triangleCount = triangles.vertexCount / 3;
        }
        auto descriptor                = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
        descriptor.geometryDescriptors = @[ geometry ];
        descriptor.usage = (triangles.flags & GL_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT)
                               ? MTLAccelerationStructureUsagePreferFastBuild
                               : MTLAccelerationStructureUsageNone;
        return build(context, descriptor, inputs, {});
    }
}

angle::Result AccelerationStructureMtl::buildAabbs(
    const gl::Context *glContext,
    const gl::AccelerationStructureAabbs &aabbs)
{
    ContextMtl *context = mtl::GetImpl(glContext);
    if (!context->getDisplay()->supportsNativeNGERayQuery())
    {
        ANGLE_CHECK(context, glContext->getClientVersion() >= gl::Version(3, 1),
                    "Software ray queries require GLES 3.1", GL_INVALID_OPERATION);
        return stageSoftwareAabbs(glContext, aabbs);
    }
    mtl::BufferRef buffer = mtl::GetImpl(aabbs.buffer)->getCurrentBuffer();
    ANGLE_CHECK(context, buffer, "Missing Metal AABB storage", GL_INVALID_OPERATION);
    @autoreleasepool
    {
        auto geometry = [MTLAccelerationStructureBoundingBoxGeometryDescriptor descriptor];
        geometry.boundingBoxBuffer = buffer->get();
        geometry.boundingBoxBufferOffset = aabbs.offset;
        geometry.boundingBoxStride = aabbs.stride;
        geometry.boundingBoxCount = aabbs.count;
        geometry.opaque = NO;
        geometry.allowDuplicateIntersectionFunctionInvocation = NO;
        auto descriptor = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
        descriptor.geometryDescriptors = @[ geometry ];
        descriptor.usage = (aabbs.flags & GL_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT)
                               ? MTLAccelerationStructureUsagePreferFastBuild
                               : MTLAccelerationStructureUsageNone;
        return build(context, descriptor, {buffer}, {});
    }
}

angle::Result AccelerationStructureMtl::buildTopLevel(
    const gl::Context *glContext,
    const std::deque<gl::AccelerationStructureInstance> &instances,
    GLsizei count,
    GLbitfield flags)
{
    ContextMtl *context = mtl::GetImpl(glContext);
    if (!context->getDisplay()->supportsNativeNGERayQuery())
    {
        ANGLE_CHECK(context, glContext->getClientVersion() >= gl::Version(3, 1),
                    "Software ray queries require GLES 3.1", GL_INVALID_OPERATION);
        return stageSoftwareTopLevel(glContext, instances, count);
    }
    std::vector<MTLAccelerationStructureUserIDInstanceDescriptor> descriptors(count);
    std::vector<std::shared_ptr<AccelerationStructureGenerationMtl>> children;
    auto nativeChildren = angle::adoptObjCPtr([[NSMutableArray alloc] initWithCapacity:count]);
    for (GLsizei index = 0; index < count; ++index)
    {
        const auto &instance = instances[index];
        auto *blas = static_cast<AccelerationStructureMtl *>(instance.blas->getImplementation());
        const auto &generation = blas->getGeneration();
        ANGLE_CHECK(context, generation, "Unbuilt Metal BLAS", GL_INVALID_OPERATION);
        children.push_back(generation);
        [nativeChildren.get() addObject:generation->get()];
        auto &descriptor = descriptors[index];
        // GLES transforms are row-major 3x4; Metal's packed matrix is column-major.
        float *matrix = reinterpret_cast<float *>(&descriptor.transformationMatrix);
        for (size_t column = 0; column < 4; ++column)
        {
            for (size_t row = 0; row < 3; ++row)
            {
                ANGLE_UNSAFE_TODO(matrix[column * 3 + row] = instance.transform[row * 4 + column]);
            }
        }
        // Both APIs use clockwise front faces by default. Metal's counterclockwise
        // instance bit implements the extension's Vulkan-compatible facing flip.
        descriptor.options = static_cast<MTLAccelerationStructureInstanceOptions>(instance.flags);
        descriptor.mask    = instance.mask;
        descriptor.intersectionFunctionTableOffset = 0;
        descriptor.accelerationStructureIndex      = index;
        descriptor.userID                          = instance.customIndex;
    }
    const size_t bytes = descriptors.size() * sizeof(descriptors[0]);
    mtl::BufferRef buffer;
    ANGLE_TRY(mtl::Buffer::MakeBuffer(context, bytes, &buffer));
    auto mapped = buffer->mapNoSync(context);
    ANGLE_UNSAFE_TODO(memcpy(mapped.data(), descriptors.data(), bytes));
    buffer->unmapAndFlushSubset(context, 0, bytes);
    // The calling render thread may have no per-frame pool. Descriptors retain the
    // instance buffer and all BLAS objects even after encoding has finished.
    @autoreleasepool
    {
        auto descriptor = [MTLInstanceAccelerationStructureDescriptor descriptor];
        descriptor.instancedAccelerationStructures = nativeChildren.get();
        descriptor.instanceDescriptorBuffer        = buffer->get();
        descriptor.instanceDescriptorStride        = sizeof(descriptors[0]);
        descriptor.instanceDescriptorType = MTLAccelerationStructureInstanceDescriptorTypeUserID;
        descriptor.instanceCount          = count;
        descriptor.usage = (flags & GL_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT)
                               ? MTLAccelerationStructureUsagePreferFastBuild
                               : MTLAccelerationStructureUsageNone;
        return build(context, descriptor, {buffer}, std::move(children));
    }
}

namespace
{
void UseGeneration(const std::shared_ptr<AccelerationStructureGenerationMtl> &generation,
                   mtl::RenderCommandEncoder *render,
                   mtl::ComputeCommandEncoder *compute,
                   gl::ShaderType stage)
{
    if (render)
    {
        render->useResource(
            generation, MTLResourceUsageRead,
            stage == gl::ShaderType::Vertex ? MTLRenderStageVertex : MTLRenderStageFragment);
    }
    else
    {
        compute->useResource(generation, MTLResourceUsageRead);
    }
    // The command buffer retains every indirect resource, including BLAS objects
    // referenced by the TLAS, until the GPU has finished using that generation.
    for (const auto &child : generation->children)
    {
        UseGeneration(child, render, compute, stage);
    }
}
}  // namespace
void AccelerationStructureMtl::useForRead(mtl::RenderCommandEncoder *render,
                                          mtl::ComputeCommandEncoder *compute,
                                          gl::ShaderType stage) const
{
    ASSERT(mGeneration);
    UseGeneration(mGeneration, render, compute, stage);
}
}  // namespace rx
