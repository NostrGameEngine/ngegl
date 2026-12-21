// Copyright 2026 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "libANGLE/renderer/vulkan/AccelerationStructureVk.h"

#include "common/unsafe_buffers.h"

#include <unordered_map>
#include "libANGLE/renderer/vulkan/BufferVk.h"
#include "libANGLE/renderer/vulkan/ContextVk.h"
#include "libANGLE/renderer/vulkan/vk_renderer.h"

namespace rx
{
namespace
{
// Scratch and geometry copies retire through ANGLE's queue serials, including
// when allocation or command recording fails part way through a build.
class BuildBuffers
{
  public:
    explicit BuildBuffers(ContextVk *context) : mContext(context) {}
    ~BuildBuffers()
    {
        for (auto &buffer : mBuffers)
        {
            buffer->release(mContext->getRenderer());
        }
    }

    angle::Result allocate(VkDeviceSize size,
                           VkBufferUsageFlags usage,
                           VkMemoryPropertyFlags memory,
                           vk::BufferHelper **out)
    {
        auto buffer = std::make_unique<vk::BufferHelper>();
        *out        = buffer.get();
        mBuffers.push_back(std::move(buffer));
        VkBufferCreateInfo info = {};
        info.sType              = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size               = size;
        info.usage              = usage;
        info.sharingMode        = VK_SHARING_MODE_EXCLUSIVE;
        return (*out)->init(mContext, info, memory);
    }

    angle::Result copyGeometry(gl::Buffer *source,
                               VkDeviceSize offset,
                               VkDeviceSize bytes,
                               vk::BufferHelper **out,
                               VkDeviceAddress *address)
    {
        // GLES permits 16-bit indices at a two-byte offset. Vulkan buffer copies
        // operate in four-byte units; BufferVk pads its allocations to four bytes.
        VkDeviceSize alignedOffset = offset & ~VkDeviceSize(3);
        VkDeviceSize prefix        = offset - alignedOffset;
        VkDeviceSize copyBytes     = (prefix + bytes + 3) & ~VkDeviceSize(3);
        auto &src                  = vk::GetImpl(source)->getBuffer();
        ASSERT(alignedOffset + copyBytes <= src.getSize());
        ANGLE_TRY(allocate(copyBytes,
                           VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                               VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, out));
        vk::CommandResources resources;
        resources.onBufferTransferRead(&src);
        resources.onBufferTransferWrite(*out);
        vk::OutsideRenderPassCommandBuffer *commands;
        ANGLE_TRY(mContext->getOutsideRenderPassCommandBuffer(resources, &commands));
        VkBufferCopy copy = {src.getOffset() + alignedOffset, (*out)->getOffset(), copyBytes};
        commands->copyBuffer(src.getBuffer(), (*out)->getBuffer(), 1, &copy);
        *address = (*out)->getDeviceAddress(mContext) + (*out)->getOffset() + prefix;
        return angle::Result::Continue;
    }

  private:
    ContextVk *mContext;
    std::vector<std::unique_ptr<vk::BufferHelper>> mBuffers;
};

angle::Result CheckSoftwareBuildStatus(const gl::Context *glContext,
                                       angle::EntryPoint entryPoint,
                                       vk::BufferHelper *nodes)
{
    auto *context = vk::GetImpl(glContext);
    BuildBuffers buffers(context);
    vk::BufferHelper *readback;
    ANGLE_TRY(buffers.allocate(sizeof(float), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, &readback));
    vk::CommandResources resources;
    resources.onBufferTransferRead(nodes);
    resources.onBufferTransferWrite(readback);
    vk::OutsideRenderPassCommandBuffer *commands;
    ANGLE_TRY(context->getOutsideRenderPassCommandBuffer(resources, &commands));
    const VkBufferCopy copy = {nodes->getOffset() + software_bvh::kRootStatusOffset,
                               readback->getOffset(), sizeof(float)};
    commands->copyBuffer(nodes->getBuffer(), readback->getBuffer(), 1, &copy);
    ANGLE_TRY(readback->waitForIdle(context, nullptr, QueueSubmitReason::DeviceLocalBufferMap));
    uint8_t *mapped;
    ANGLE_TRY(readback->map(context, &mapped));
    ANGLE_TRY(readback->invalidate(context->getRenderer()));
    float status;
    memcpy(&status, mapped, sizeof(status));
    if (!(status >= 0.0f))
    {
        glContext->getMutableErrorSetForValidation()->validationError(
            entryPoint, GL_INVALID_OPERATION, "Software BVH construction failed");
        return angle::Result::Stop;
    }
    return angle::Result::Continue;
}
}  // namespace

SoftwareAccelerationStructureGenerationVk::~SoftwareAccelerationStructureGenerationVk()
{
    nodes.release(mRenderer);
    geometry.release(mRenderer);
    indices.release(mRenderer);
}

void SoftwareAccelerationStructureGenerationVk::addReadResources(
    vk::CommandResources *resources, VkAccessFlags access, vk::PipelineStage stage)
{
    resources->onBufferReadAccess(access, stage, &nodes);
    resources->onBufferReadAccess(access, stage, &geometry);
    if (indices.valid())
    {
        resources->onBufferReadAccess(access, stage, &indices);
    }
}

SoftwareBvhArenaGenerationVk::~SoftwareBvhArenaGenerationVk()
{
    nodes.release(mRenderer);
    geometry.release(mRenderer);
    indices.release(mRenderer);
}

void SoftwareBvhArenaGenerationVk::addReadResources(
    vk::CommandResources *resources, VkAccessFlags access, vk::PipelineStage stage)
{
    resources->onBufferReadAccess(access, stage, &nodes);
    resources->onBufferReadAccess(access, stage, &geometry);
    resources->onBufferReadAccess(access, stage, &indices);
}

SoftwareBvhTopGenerationVk::~SoftwareBvhTopGenerationVk()
{
    world.release(mRenderer);
    instanceInput.release(mRenderer);
    shaderMetadata.release(mRenderer);
}

void SoftwareBvhTopGenerationVk::addReadResources(vk::CommandResources *resources,
                                                   VkAccessFlags access,
                                                   vk::PipelineStage stage)
{
    resources->onBufferReadAccess(access, stage, &world);
    arena->addReadResources(resources, access, stage);
    resources->onBufferReadAccess(access, stage, &shaderMetadata);
}

void SoftwareBvhTopGenerationVk::useForShaderRead(ContextVk *context,
                                                    vk::CommandBufferHelperCommon *commands,
                                                    const gl::ShaderBitSet &stages)
{
    for (gl::ShaderType stage : stages)
    {
        const auto vkStage = vk::GetPipelineStage(stage);
        commands->bufferRead(context, VK_ACCESS_SHADER_READ_BIT, vkStage, &world);
        commands->bufferRead(context, VK_ACCESS_SHADER_READ_BIT, vkStage, &arena->nodes);
        commands->bufferRead(context, VK_ACCESS_SHADER_READ_BIT, vkStage, &arena->geometry);
        commands->bufferRead(context, VK_ACCESS_SHADER_READ_BIT, vkStage, &arena->indices);
        commands->bufferRead(context, VK_ACCESS_SHADER_READ_BIT, vkStage, &shaderMetadata);
    }
}

std::array<VkDescriptorBufferInfo, 4> SoftwareBvhTopGenerationVk::getShaderBuffers() const
{
    ASSERT(arena && world.valid() && arena->nodes.valid() && arena->geometry.valid() && arena->indices.valid());
    return {{{world.getBuffer().getHandle(), world.getOffset(),
              layout.boundsBytes +
                  uint64_t(layout.primitiveCount) * software_bvh::kWorldBytesPerInstance},
             {arena->nodes.getBuffer().getHandle(), arena->nodes.getOffset(), arena->nodeBytes},
             {arena->geometry.getBuffer().getHandle(), arena->geometry.getOffset(), arena->geometryBytes},
             {arena->indices.getBuffer().getHandle(), arena->indices.getOffset(),
              std::max(VkDeviceSize{4}, arena->indexBytes)}}};
}

std::array<VkDescriptorBufferInfo, 5> SoftwareBvhTopGenerationVk::getShaderDescriptors() const
{
    ASSERT(shaderMetadata.valid());
    const auto buffers = getShaderBuffers();
    return {{buffers[0], buffers[1], buffers[2], buffers[3],
             {shaderMetadata.getBuffer().getHandle(), shaderMetadata.getOffset(),
              sizeof(uint32_t) * 4}}};
}

std::array<uint32_t, 4> SoftwareBvhTopGenerationVk::getShaderMetadata() const
{
    return {layout.leafBase, layout.primitiveCount, recordOffsetWords, 0};
}

AccelerationStructureGenerationVk::~AccelerationStructureGenerationVk()
{
    mRenderer->collectGarbage(storage.getResourceUse(), &structure);
    storage.release(mRenderer);
}

void AccelerationStructureGenerationVk::useForRead(ContextVk *context,
                                                   vk::CommandBufferHelperCommon *commands,
                                                   VkAccessFlags access,
                                                   vk::PipelineStage stage)
{
    commands->bufferRead(context, access, stage, &storage);
    for (const auto &child : children)
    {
        child->useForRead(context, commands, access, stage);
    }
}

void AccelerationStructureVk::onDestroy(const gl::Context *)
{
    mGeneration.reset();
    mStagedSoftwareBottom.reset();
    mStagedSoftwareTop.reset();
}

angle::Result AccelerationStructureVk::build(
    ContextVk *context,
    VkAccelerationStructureGeometryKHR geometry,
    uint32_t count,
    GLbitfield flags,
    const std::vector<vk::BufferHelper *> &inputs,
    std::vector<std::shared_ptr<AccelerationStructureGenerationVk>> children)
{
    auto *renderer        = context->getRenderer();
    const auto &functions = renderer->getRayQueryFunctions();
    bool topLevel         = geometry.geometryType == VK_GEOMETRY_TYPE_INSTANCES_KHR;
    VkAccelerationStructureBuildGeometryInfoKHR info = {};
    info.sType         = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    info.type          = topLevel ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR
                                  : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    info.flags         = flags & GL_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT
                             ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR
                             : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    info.mode          = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.geometryCount = 1;
    info.pGeometries   = &geometry;
    VkAccelerationStructureBuildSizesInfoKHR sizes = {};
    sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    functions.getBuildSizes(context->getDevice(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                            &info, &count, &sizes);

    auto generation               = std::make_shared<AccelerationStructureGenerationVk>(renderer);
    generation->children          = std::move(children);
    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType              = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size               = sizes.accelerationStructureSize;
    bufferInfo.usage              = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    ANGLE_TRY(generation->storage.init(context, bufferInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
    VkAccelerationStructureCreateInfoKHR create = {};
    create.sType  = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    create.buffer = generation->storage.getBuffer().getHandle();
    create.offset = generation->storage.getOffset();
    create.size   = sizes.accelerationStructureSize;
    create.type   = info.type;
    ANGLE_VK_TRY(context,
                 generation->structure.init(context->getDevice(), create, functions.create));
    info.dstAccelerationStructure = generation->structure.getHandle();

    BuildBuffers transient(context);
    vk::BufferHelper *scratch;
    VkDeviceSize alignment = renderer->getAccelerationStructureProperties()
                                 .minAccelerationStructureScratchOffsetAlignment;
    ANGLE_TRY(transient.allocate(sizes.buildScratchSize + alignment - 1,
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &scratch));
    VkDeviceAddress scratchAddress = scratch->getDeviceAddress(context) + scratch->getOffset();
    info.scratchData.deviceAddress = (scratchAddress + alignment - 1) & ~(alignment - 1);

    vk::CommandResources resources;
    for (auto *input : inputs)
    {
        resources.onAccelerationStructureInputRead(input);
    }
    for (const auto &child : generation->children)
    {
        resources.onAccelerationStructureRead(&child->storage);
    }
    resources.onAccelerationStructureWrite(&generation->storage);
    resources.onAccelerationStructureScratch(scratch);
    vk::OutsideRenderPassCommandBufferHelper *commands;
    ANGLE_TRY(context->getOutsideRenderPassCommandBufferHelper(resources, &commands));
    // Propagate use to every indirect generation before any frontend name can
    // be deleted or rebuilt. Destruction remains asynchronous.
    for (const auto &child : generation->children)
    {
        child->useForRead(context, commands, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR,
                          vk::PipelineStage::AccelerationStructureBuild);
    }
    VkAccelerationStructureBuildRangeInfoKHR range = {};
    range.primitiveCount                           = count;
    commands->getCommandBuffer().buildAccelerationStructure(functions.cmdBuild, info, geometry,
                                                            range);

    VkAccelerationStructureDeviceAddressInfoKHR addressInfo = {};
    addressInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
    addressInfo.accelerationStructure = generation->structure.getHandle();
    generation->address               = functions.getAddress(context->getDevice(), &addressInfo);
    mGeneration                       = std::move(generation);
    return angle::Result::Continue;
}

angle::Result AccelerationStructureVk::stageSoftwareTriangles(
    const gl::Context *context, const gl::AccelerationStructureTriangles &triangles)
{
    std::shared_ptr<SoftwareAccelerationStructureGenerationVk> candidate;
    ANGLE_TRY(buildSoftwareTriangles(context, triangles, &candidate));
    // Only GPU-resident indices can fail the leaf shader's bounds check.
    if (triangles.indexBuffer)
    {
        ANGLE_TRY(CheckSoftwareBuildStatus(context, angle::EntryPoint::GLBuildTriangleAccelerationStructure,
                                          &candidate->nodes));
    }
    mStagedSoftwareBottom = std::move(candidate);
    mStagedSoftwareTop.reset();
    return angle::Result::Continue;
}

angle::Result AccelerationStructureVk::stageSoftwareAabbs(
    const gl::Context *context, const gl::AccelerationStructureAabbs &aabbs)
{
    std::shared_ptr<SoftwareAccelerationStructureGenerationVk> candidate;
    ANGLE_TRY(buildSoftwareAabbs(context, aabbs, &candidate));
    mStagedSoftwareBottom = std::move(candidate);
    mStagedSoftwareTop.reset();
    return angle::Result::Continue;
}

angle::Result AccelerationStructureVk::stageSoftwareTopLevel(
    const gl::Context *context, const std::deque<gl::AccelerationStructureInstance> &instances,
    GLsizei count)
{
    auto *backend = vk::GetImpl(context);
    ANGLE_VK_CHECK(backend, count > 0 && static_cast<size_t>(count) <= instances.size(),
                   VK_ERROR_INITIALIZATION_FAILED);
    std::vector<SoftwareBvhInstanceVk> resolved;
    resolved.reserve(static_cast<size_t>(count));
    for (GLsizei i = 0; i < count; ++i)
    {
        const auto &instance = instances[static_cast<size_t>(i)];
        ANGLE_VK_CHECK(backend, instance.blas.get() != nullptr, VK_ERROR_INITIALIZATION_FAILED);
        auto *blas = static_cast<AccelerationStructureVk *>(instance.blas->getImplementation());
        ANGLE_VK_CHECK(backend, blas->mStagedSoftwareBottom != nullptr, VK_ERROR_INITIALIZATION_FAILED);
        resolved.push_back({blas->mStagedSoftwareBottom, instance.transform,
                             instance.mask, instance.customIndex, instance.flags});
    }
    std::shared_ptr<SoftwareBvhTopGenerationVk> candidate;
    ANGLE_TRY(buildSoftwareTopLevel(context, resolved, &candidate));
    // Validated transforms passed the same finite/exact determinant test as
    // SoftwareBvhInstances. Node bases are checked below and all BLASes are built.
    if (context->skipValidation())
    {
        ANGLE_TRY(CheckSoftwareBuildStatus(context, angle::EntryPoint::GLBuildTopLevelAccelerationStructure,
                                          &candidate->world));
    }
    mStagedSoftwareTop = std::move(candidate);
    mStagedSoftwareBottom.reset();
    return angle::Result::Continue;
}

angle::Result AccelerationStructureVk::buildSoftwareBvhArena(
    const gl::Context *glContext,
    const std::vector<std::shared_ptr<SoftwareAccelerationStructureGenerationVk>> &sources,
    SoftwareBvhTopGenerationVk *top, std::vector<size_t> *instanceSlots)
{
    auto *context = vk::GetImpl(glContext);
    auto *renderer = context->getRenderer();
    ANGLE_VK_CHECK(context, top && instanceSlots && !sources.empty(), VK_ERROR_INITIALIZATION_FAILED);
    const GLint64 glLimit = glContext->getCaps().maxShaderStorageBlockSize;
    ANGLE_VK_CHECK(context, glLimit > 0, VK_ERROR_FEATURE_NOT_PRESENT);
    const uint64_t limit = std::min({uint64_t(glLimit),
        uint64_t(renderer->getPhysicalDeviceProperties().limits.maxStorageBufferRange),
        uint64_t(renderer->getMaxMemoryAllocationSize()), uint64_t(UINT32_MAX)});
    instanceSlots->reserve(sources.size());
    auto &slots = top->slots;
    auto &used = top->used;
    std::unordered_map<const SoftwareAccelerationStructureGenerationVk *, size_t> unique;
    std::vector<std::shared_ptr<SoftwareAccelerationStructureGenerationVk>> distinct;
    for (const auto &source : sources)
    {
        ANGLE_VK_CHECK(context,
                       source && source->nodes.valid() && source->geometry.valid() &&
                           source->geometrySnapshotBytes && source->geometrySnapshotBytes % 4 == 0 &&
                           source->geometrySnapshotBytes <= source->geometry.getSize() &&
                           source->layout.leafCount &&
                           (source->layout.leafCount & (source->layout.leafCount - 1)) == 0 &&
                           source->layout.primitiveCount <= source->layout.leafCount &&
                           uint64_t(source->layout.nodeCount) == uint64_t(source->layout.leafCount) * 2 - 1 &&
                           source->layout.leafBase == source->layout.leafCount - 1 &&
                           source->layout.boundsBytes == uint64_t(source->layout.nodeCount) * 32 &&
                           source->layout.boundsBytes <= source->nodes.getSize() &&
                           source->indexType <= 2 &&
                           (source->indexType == 0 ? source->indexSnapshotBytes == 0 :
                                (source->indices.valid() && source->indexSnapshotBytes &&
                                 source->indexSnapshotBytes % 4 == 0 &&
                                 source->indexSnapshotBytes <= source->indices.getSize())),
                       VK_ERROR_INITIALIZATION_FAILED);
        const auto found = unique.find(source.get());
        if (found != unique.end())
        {
            instanceSlots->push_back(found->second);
            continue;
        }
        const std::array<VkDeviceSize, 3> sizes = {
            source->layout.boundsBytes, source->geometrySnapshotBytes, source->indexSnapshotBytes};
        unique.emplace(source.get(), slots.size());
        instanceSlots->push_back(slots.size());
        distinct.push_back(source);
        slots.push_back({source, sizes, used});
        for (size_t i = 0; i < used.size(); ++i)
        {
            ANGLE_VK_CHECK(context, sizes[i] <= limit - used[i], VK_ERROR_OUT_OF_DEVICE_MEMORY);
            used[i] += sizes[i];
        }
    }

    // Refit the fixed topology without copying unchanged BLASes. A replaced
    // BLAS alternates between two ranges. Never overwrite another live generation.
    const auto &previous = mStagedSoftwareTop;
    bool reuse = previous && previous.use_count() == 1 && previous->arena.use_count() == 1 &&
                 previous->slots.size() == slots.size();
    if (reuse)
    {
        const auto &storage = *previous->arena;
        const std::array<VkDeviceSize, 3> capacity = {
            storage.nodeBytes, storage.geometryBytes, storage.indexBytes};
        auto next = previous->used;
        for (size_t i = 0; reuse && i < slots.size(); ++i)
        {
            const auto &old = previous->slots[i];
            reuse = old.sizes == slots[i].sizes;
            if (reuse && !old.hasAlternate && old.source.lock() != distinct[i])
            {
                for (size_t k = 0; k < next.size(); ++k)
                {
                    next[k] += old.sizes[k];
                    reuse &= next[k] <= capacity[k];
                }
            }
        }
    }
    if (reuse)
    {
        top->arena = previous->arena;
        used = previous->used;
        slots = previous->slots;
        for (size_t i = 0; i < slots.size(); ++i)
        {
            auto &slot = slots[i];
            if (slot.source.lock() == distinct[i])
                continue;
            if (!slot.hasAlternate)
            {
                slot.alternate = used;
                for (size_t k = 0; k < used.size(); ++k)
                    used[k] += slot.sizes[k];
                slot.hasAlternate = true;
            }
            slot.offsets.swap(slot.alternate);
            slot.source = distinct[i];
        }
    }
    auto allocate = [&](vk::BufferHelper *buffer, VkDeviceSize size) {
        VkBufferCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size = size;
        info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        return buffer->init(context, info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    };
    if (!reuse)
    {
        top->arena = std::make_shared<SoftwareBvhArenaGenerationVk>(renderer);
        auto &arena = *top->arena;
        // Bound extra storage for streamed poses. Fall back to a compact
        // rebuild when the spare ranges do not fit the device's SSBO limit.
        auto capacity = [limit](VkDeviceSize bytes, VkDeviceSize alignment) {
            VkDeviceSize extra = std::min<VkDeviceSize>(8 * 1024 * 1024, bytes / 16);
            return bytes + std::min<VkDeviceSize>(extra, limit - bytes) / alignment * alignment;
        };
        arena.nodeBytes = capacity(used[0], 32);
        arena.geometryBytes = capacity(used[1], 4);
        arena.indexBytes = capacity(used[2], 4);
        ANGLE_TRY(allocate(&arena.nodes, arena.nodeBytes));
        ANGLE_TRY(allocate(&arena.geometry, arena.geometryBytes));
        ANGLE_TRY(allocate(&arena.indices, std::max(VkDeviceSize{4}, arena.indexBytes)));
    }
    auto &arena = top->arena;
    auto copy = [&](vk::BufferHelper *source, vk::BufferHelper *destination,
                    VkDeviceSize dstOffset, VkDeviceSize bytes) -> angle::Result {
        vk::CommandResources resources;
        resources.onBufferTransferRead(source);
        resources.onBufferTransferWrite(destination);
        vk::OutsideRenderPassCommandBuffer *commands;
        ANGLE_TRY(context->getOutsideRenderPassCommandBuffer(resources, &commands));
        VkBufferCopy region = {source->getOffset(), destination->getOffset() + dstOffset, bytes};
        commands->copyBuffer(source->getBuffer(), destination->getBuffer(), 1, &region);
        return angle::Result::Continue;
    };
    for (size_t i = 0; i < distinct.size(); ++i)
    {
        const auto &source = distinct[i];
        if (reuse && slots[i].offsets == previous->slots[i].offsets)
            continue;
        const auto &offset = slots[i].offsets;
        ANGLE_TRY(copy(&source->nodes, &arena->nodes, offset[0], source->layout.boundsBytes));
        ANGLE_TRY(copy(&source->geometry, &arena->geometry, offset[1], source->geometrySnapshotBytes));
        if (source->indexSnapshotBytes)
            ANGLE_TRY(copy(&source->indices, &arena->indices, offset[2], source->indexSnapshotBytes));
    }
    return angle::Result::Continue;
}

angle::Result AccelerationStructureVk::buildSoftwareTopLevel(
    const gl::Context *glContext, const std::vector<SoftwareBvhInstanceVk> &instances,
    std::shared_ptr<SoftwareBvhTopGenerationVk> *out)
{
    auto *context = vk::GetImpl(glContext);
    auto *renderer = context->getRenderer();
    ANGLE_VK_CHECK(context, out && !instances.empty() && instances.size() <= UINT32_MAX,
                   VK_ERROR_INITIALIZATION_FAILED);
    const auto &deviceLimits = renderer->getPhysicalDeviceProperties().limits;
    const GLint64 glLimit = glContext->getCaps().maxShaderStorageBlockSize;
    ANGLE_VK_CHECK(context, glLimit > 0, VK_ERROR_FEATURE_NOT_PRESENT);
    software_bvh::Limits limits = {
        std::min(uint64_t(glLimit), uint64_t(deviceLimits.maxStorageBufferRange)),
        renderer->getMaxMemoryAllocationSize(), deviceLimits.maxComputeWorkGroupSize[0],
        deviceLimits.maxComputeWorkGroupInvocations, deviceLimits.maxComputeWorkGroupCount[0]};
    auto candidate = std::make_shared<SoftwareBvhTopGenerationVk>(renderer);
    const uint32_t count = static_cast<uint32_t>(instances.size());
    ANGLE_VK_CHECK(context, software_bvh::MakeLayout(count, 64, limits, &candidate->layout),
                   VK_ERROR_OUT_OF_DEVICE_MEMORY);
    const uint64_t worldBytes =
        candidate->layout.boundsBytes + uint64_t(count) * software_bvh::kWorldBytesPerInstance;
    const uint64_t inputBytes = uint64_t(count) * 96;
    ANGLE_VK_CHECK(context, worldBytes / 16 <= UINT32_MAX &&
                                worldBytes <= limits.maxStorageBlockBytes &&
                                worldBytes <= limits.maxAllocationBytes &&
                                inputBytes <= limits.maxStorageBlockBytes &&
                                inputBytes <= limits.maxAllocationBytes,
                   VK_ERROR_OUT_OF_DEVICE_MEMORY);
    std::vector<std::shared_ptr<SoftwareAccelerationStructureGenerationVk>> sources;
    sources.reserve(count);
    for (const auto &instance : instances)
        sources.push_back(instance.blas);
    std::vector<size_t> instanceSlots;
    ANGLE_TRY(buildSoftwareBvhArena(glContext, sources, candidate.get(), &instanceSlots));
    struct alignas(16) InstanceInput
    {
        std::array<GLfloat, 12> transform;
        uint32_t metadata[4];
        uint32_t blas0[4];
        uint32_t blas1[4];
    };
    static_assert(sizeof(InstanceInput) == 96, "TLAS input must match std430");
    std::vector<InstanceInput> records(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto &instance = instances[i];
        const auto &offset = candidate->slots[instanceSlots[i]].offsets;
        const auto &blas = *instance.blas;
        ANGLE_VK_CHECK(context, offset[0] < candidate->arena->nodeBytes &&
                            offset[1] / 4 + blas.geometryOffsetWords <= UINT32_MAX &&
                            offset[2] + blas.indexOffsetBytes <= UINT32_MAX,
                       VK_ERROR_INITIALIZATION_FAILED);
        records[i] = {instance.transform,
                      {instance.mask, instance.customIndex, instance.flags,
                       static_cast<uint32_t>(offset[0] / 32)},
                      {blas.layout.leafBase, blas.layout.primitiveCount,
                       static_cast<uint32_t>(offset[1] / 4 + blas.geometryOffsetWords),
                       blas.geometryStrideWords},
                      {static_cast<uint32_t>(offset[2] + blas.indexOffsetBytes), blas.indexType, 0, 0}};
    }
    VkBufferCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.size = inputBytes;
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    ANGLE_TRY(candidate->instanceInput.init(context, info, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT));
    uint8_t *mapped;
    ANGLE_TRY(candidate->instanceInput.map(context, &mapped));
    ANGLE_UNSAFE_TODO(memcpy(mapped, records.data(), static_cast<size_t>(inputBytes)));
    ANGLE_TRY(candidate->instanceInput.flush(renderer));
    info.size = worldBytes;
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    ANGLE_TRY(candidate->world.init(context, info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
    candidate->recordOffsetWords = candidate->layout.nodeCount * 2;
    // Metadata is owned by the same immutable generation and can be read by
    // all shader stages, without per-draw push-constant state or host readback.
    info.size = sizeof(uint32_t) * 4;
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    ANGLE_TRY(candidate->shaderMetadata.init(context, info, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT));
    uint8_t *metadataMapped;
    ANGLE_TRY(candidate->shaderMetadata.map(context, &metadataMapped));
    const auto metadata = candidate->getShaderMetadata();
    ANGLE_UNSAFE_TODO(memcpy(metadataMapped, metadata.data(), sizeof(metadata)));
    ANGLE_TRY(candidate->shaderMetadata.flush(renderer));
    ANGLE_TRY(context->getUtils().buildSoftwareBvhInstances(
        context, &candidate->arena->nodes, &candidate->instanceInput, &candidate->world,
        static_cast<uint32_t>(candidate->arena->nodeBytes / 32), count,
        candidate->layout.leafCount));
    *out = std::move(candidate);
    return angle::Result::Continue;
}

angle::Result AccelerationStructureVk::buildSoftwareBottomLevel(
    const gl::Context *glContext, gl::Buffer *geometryBuffer, VkDeviceSize geometryOffset,
    VkDeviceSize geometryBytes, uint32_t geometryStrideWords, uint32_t vertexCount,
    gl::Buffer *indexBuffer, VkDeviceSize indexOffset, VkDeviceSize indexBytes,
    uint32_t indexType, uint32_t primitiveCount, uint32_t geometryType,
    std::shared_ptr<SoftwareAccelerationStructureGenerationVk> *out)
{
    auto *context = vk::GetImpl(glContext);
    auto *renderer = context->getRenderer();
    ANGLE_VK_CHECK(context, out && geometryBuffer && primitiveCount > 0,
                   VK_ERROR_INITIALIZATION_FAILED);
    const auto &deviceLimits = renderer->getPhysicalDeviceProperties().limits;
    const GLint64 glLimit = glContext->getCaps().maxShaderStorageBlockSize;
    ANGLE_VK_CHECK(context, glLimit > 0, VK_ERROR_FEATURE_NOT_PRESENT);
    software_bvh::Limits limits = {
        std::min(uint64_t(glLimit), uint64_t(deviceLimits.maxStorageBufferRange)),
        renderer->getMaxMemoryAllocationSize(), deviceLimits.maxComputeWorkGroupSize[0],
        deviceLimits.maxComputeWorkGroupInvocations, deviceLimits.maxComputeWorkGroupCount[0]};
    auto candidate = std::make_shared<SoftwareAccelerationStructureGenerationVk>(renderer);
    ANGLE_VK_CHECK(context, software_bvh::MakeLayout(primitiveCount, 64, limits, &candidate->layout),
                   VK_ERROR_OUT_OF_DEVICE_MEMORY);
    auto allocate = [&](vk::BufferHelper *buffer, VkDeviceSize size, VkBufferUsageFlags usage) {
        VkBufferCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        info.size = size;
        info.usage = usage;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        return buffer->init(context, info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    };
    auto snapshot = [&](gl::Buffer *source, VkDeviceSize offset, VkDeviceSize bytes,
                        vk::BufferHelper *destination, uint32_t *prefixOut) -> angle::Result {
        const VkDeviceSize alignedOffset = offset & ~VkDeviceSize(3);
        const VkDeviceSize prefix = offset - alignedOffset;
        ANGLE_VK_CHECK(context, bytes <= UINT64_MAX - prefix - 3, VK_ERROR_OUT_OF_DEVICE_MEMORY);
        const VkDeviceSize written = prefix + bytes;
        const VkDeviceSize allocationBytes = (written + 3) & ~VkDeviceSize(3);
        // The Vulkan allocation can be larger than the GL buffer. It must not
        // make an out-of-range application request appear valid.
        const GLint64 logicalSize = source->getSize();
        ANGLE_VK_CHECK(context, logicalSize >= 0 && offset <= uint64_t(logicalSize) &&
                                    bytes <= uint64_t(logicalSize) - offset,
                       VK_ERROR_INITIALIZATION_FAILED);
        auto &src = vk::GetImpl(source)->getBuffer();
        ANGLE_VK_CHECK(context, written && alignedOffset <= src.getSize() &&
                                    written <= src.getSize() - alignedOffset &&
                                    allocationBytes <= limits.maxStorageBlockBytes &&
                                    allocationBytes <= limits.maxAllocationBytes,
                       VK_ERROR_OUT_OF_DEVICE_MEMORY);
        ANGLE_TRY(allocate(destination, allocationBytes,
                           VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                               VK_BUFFER_USAGE_TRANSFER_SRC_BIT));
        if (allocationBytes != written)
        {
            // Index data can end halfway through a word. The GL buffer may end
            // there too, so do not copy bytes from the backing allocation beyond
            // the requested range. Initialize the shader-readable padding first.
            vk::CommandResources clearResources;
            clearResources.onBufferTransferWrite(destination);
            vk::OutsideRenderPassCommandBuffer *clearCommands;
            ANGLE_TRY(context->getOutsideRenderPassCommandBuffer(clearResources, &clearCommands));
            clearCommands->fillBuffer(destination->getBuffer(), destination->getOffset(),
                                      allocationBytes, 0);
        }
        vk::CommandResources resources;
        resources.onBufferTransferRead(&src);
        resources.onBufferTransferWrite(destination);
        vk::OutsideRenderPassCommandBuffer *commands;
        ANGLE_TRY(context->getOutsideRenderPassCommandBuffer(resources, &commands));
        VkBufferCopy copy = {src.getOffset() + alignedOffset, destination->getOffset(), written};
        commands->copyBuffer(src.getBuffer(), destination->getBuffer(), 1, &copy);
        *prefixOut = static_cast<uint32_t>(prefix);
        return angle::Result::Continue;
    };
    ANGLE_TRY(allocate(&candidate->nodes, candidate->layout.boundsBytes,
                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT));
    uint32_t geometryPrefix = 0;
    ANGLE_TRY(snapshot(geometryBuffer, geometryOffset, geometryBytes, &candidate->geometry,
                       &geometryPrefix));
    ANGLE_VK_CHECK(context, geometryPrefix % 4 == 0, VK_ERROR_INITIALIZATION_FAILED);
    uint32_t indexPrefix = 0;
    if (indexBuffer)
    {
        ANGLE_TRY(snapshot(indexBuffer, indexOffset, indexBytes, &candidate->indices, &indexPrefix));
    }
    candidate->geometrySnapshotBytes = (geometryPrefix + geometryBytes + 3) & ~VkDeviceSize(3);
    candidate->indexSnapshotBytes = indexBuffer ? (indexPrefix + indexBytes + 3) & ~VkDeviceSize(3) : 0;
    candidate->geometryOffsetWords = geometryPrefix / 4;
    candidate->geometryStrideWords = geometryStrideWords;
    candidate->indexOffsetBytes = indexPrefix;
    candidate->indexType = indexType;
    candidate->vertexCount = vertexCount;
    candidate->geometryType = geometryType;
    UtilsVk::SoftwareBvhGeometry params;
    params.leafCount = candidate->layout.leafCount;
    params.primitiveCount = primitiveCount;
    params.geometryType = geometryType;
    params.geometryOffsetWords = candidate->geometryOffsetWords;
    params.geometryStrideWords = geometryStrideWords;
    params.vertexCount = vertexCount;
    params.indexOffsetBytes = indexPrefix;
    params.indexType = indexType;
    ANGLE_TRY(context->getUtils().buildSoftwareBvhGeometry(
        context, &candidate->nodes, &candidate->geometry,
        indexBuffer ? &candidate->indices : nullptr, params));
    *out = std::move(candidate);
    return angle::Result::Continue;
}

angle::Result AccelerationStructureVk::buildSoftwareTriangles(
    const gl::Context *context, const gl::AccelerationStructureTriangles &triangles,
    std::shared_ptr<SoftwareAccelerationStructureGenerationVk> *out)
{
    auto *vkContext = vk::GetImpl(context);
    ANGLE_VK_CHECK(vkContext,
                   triangles.vertexBuffer && triangles.vertexOffset >= 0 &&
                       triangles.vertexOffset % 4 == 0 && triangles.vertexCount >= 3 &&
                       triangles.vertexStride >= 12 && triangles.vertexStride % 4 == 0 &&
                       (triangles.indexBuffer ?
                            (triangles.indexOffset >= 0 && triangles.indexCount > 0 &&
                             triangles.indexCount % 3 == 0 &&
                             (triangles.indexType == GL_UNSIGNED_SHORT ||
                              triangles.indexType == GL_UNSIGNED_INT) &&
                             triangles.indexOffset %
                                 (triangles.indexType == GL_UNSIGNED_SHORT ? 2 : 4) == 0) :
                            (triangles.indexOffset == 0 && triangles.indexCount == 0 &&
                             triangles.indexType == GL_NONE && triangles.vertexCount % 3 == 0)),
                   VK_ERROR_INITIALIZATION_FAILED);
    const uint32_t count = triangles.indexBuffer ? triangles.indexCount / 3 : triangles.vertexCount / 3;
    const VkDeviceSize geometryBytes = VkDeviceSize(triangles.vertexCount - 1) * triangles.vertexStride + 12;
    const uint32_t indexType = !triangles.indexBuffer ? 0 : triangles.indexType == GL_UNSIGNED_SHORT ? 1 : 2;
    const VkDeviceSize indexBytes = triangles.indexBuffer ? VkDeviceSize(triangles.indexCount) *
        (indexType == 1 ? 2 : 4) : 0;
    return buildSoftwareBottomLevel(context, triangles.vertexBuffer, triangles.vertexOffset,
                                    geometryBytes, triangles.vertexStride / 4, triangles.vertexCount,
                                    triangles.indexBuffer, triangles.indexOffset, indexBytes,
                                    indexType, count, 0, out);
}

angle::Result AccelerationStructureVk::buildSoftwareAabbs(
    const gl::Context *context, const gl::AccelerationStructureAabbs &aabbs,
    std::shared_ptr<SoftwareAccelerationStructureGenerationVk> *out)
{
    auto *vkContext = vk::GetImpl(context);
    ANGLE_VK_CHECK(vkContext, aabbs.buffer && aabbs.offset >= 0 && aabbs.offset % 4 == 0 &&
                                  aabbs.count > 0 && aabbs.stride >= 24 && aabbs.stride % 4 == 0,
                   VK_ERROR_INITIALIZATION_FAILED);
    const VkDeviceSize bytes = VkDeviceSize(aabbs.count - 1) * aabbs.stride + 24;
    return buildSoftwareBottomLevel(context, aabbs.buffer, aabbs.offset, bytes, aabbs.stride / 4,
                                    0, nullptr, 0, 0, 0, aabbs.count, 1, out);
}

angle::Result AccelerationStructureVk::buildTriangles(
    const gl::Context *glContext,
    const gl::AccelerationStructureTriangles &triangles)
{
    auto *context  = vk::GetImpl(glContext);
    if (!context->getRenderer()->supportsNativeRayQuery())
    {
        // Software candidates are not advertised until shader lowering and
        // status handling are complete. This path remains unreachable from
        // validated public calls while the fallback is disabled.
        ANGLE_CHECK(glContext->getMutableErrorSetForValidation(),
                    glContext->getClientVersion() >= gl::Version(3, 1),
                    "Software ray queries require GLES 3.1", GL_INVALID_OPERATION);
        return stageSoftwareTriangles(glContext, triangles);
    }
    uint32_t count = triangles.indexBuffer ? triangles.indexCount / 3 : triangles.vertexCount / 3;
    ANGLE_CHECK(
        glContext->getMutableErrorSetForValidation(),
        count <= context->getRenderer()->getAccelerationStructureProperties().maxPrimitiveCount,
        "Triangle count exceeds native ray query limits", GL_INVALID_VALUE);
    BuildBuffers transient(context);
    std::vector<vk::BufferHelper *> inputs;
    vk::BufferHelper *vertices;
    VkDeviceAddress vertexAddress;
    VkDeviceSize bytes = VkDeviceSize(triangles.vertexCount - 1) * triangles.vertexStride + 12;
    ANGLE_TRY(transient.copyGeometry(triangles.vertexBuffer, triangles.vertexOffset, bytes,
                                     &vertices, &vertexAddress));
    inputs.push_back(vertices);
    VkAccelerationStructureGeometryKHR geometry = {};
    geometry.sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    auto &data            = geometry.geometry.triangles;
    data.sType            = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    data.vertexFormat     = VK_FORMAT_R32G32B32_SFLOAT;
    data.vertexData.deviceAddress = vertexAddress;
    data.vertexStride             = triangles.vertexStride;
    data.maxVertex                = triangles.vertexCount - 1;
    data.indexType                = VK_INDEX_TYPE_NONE_KHR;
    if (triangles.indexBuffer)
    {
        vk::BufferHelper *indices;
        VkDeviceAddress indexAddress;
        bool shortIndices = triangles.indexType == GL_UNSIGNED_SHORT;
        ANGLE_TRY(transient.copyGeometry(
            triangles.indexBuffer, triangles.indexOffset,
            VkDeviceSize(triangles.indexCount) * (shortIndices ? 2 : 4), &indices, &indexAddress));
        inputs.push_back(indices);
        data.indexData.deviceAddress = indexAddress;
        data.indexType               = shortIndices ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
    }
    return build(context, geometry, count, triangles.flags, inputs, {});
}

angle::Result AccelerationStructureVk::buildAabbs(
    const gl::Context *glContext,
    const gl::AccelerationStructureAabbs &aabbs)
{
    auto *context = vk::GetImpl(glContext);
    if (!context->getRenderer()->supportsNativeRayQuery())
    {
        ANGLE_CHECK(glContext->getMutableErrorSetForValidation(),
                    glContext->getClientVersion() >= gl::Version(3, 1),
                    "Software ray queries require GLES 3.1", GL_INVALID_OPERATION);
        return stageSoftwareAabbs(glContext, aabbs);
    }
    ANGLE_CHECK(glContext->getMutableErrorSetForValidation(),
                uint64_t(aabbs.count) <=
                    context->getRenderer()->getAccelerationStructureProperties().maxPrimitiveCount,
                "AABB count exceeds native ray query limits", GL_INVALID_VALUE);
    BuildBuffers transient(context);
    vk::BufferHelper *boxes;
    VkDeviceAddress address;
    VkDeviceSize bytes = VkDeviceSize(aabbs.count - 1) * aabbs.stride + 24;
    ANGLE_TRY(transient.copyGeometry(aabbs.buffer, aabbs.offset, bytes, &boxes, &address));
    VkAccelerationStructureGeometryKHR geometry = {};
    geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geometry.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
    geometry.geometry.aabbs.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
    geometry.geometry.aabbs.data.deviceAddress = address;
    geometry.geometry.aabbs.stride = aabbs.stride;
    return build(context, geometry, aabbs.count, aabbs.flags, {boxes}, {});
}

angle::Result AccelerationStructureVk::buildTopLevel(
    const gl::Context *glContext,
    const std::deque<gl::AccelerationStructureInstance> &instances,
    GLsizei count,
    GLbitfield flags)
{
    auto *context = vk::GetImpl(glContext);
    if (!context->getRenderer()->supportsNativeRayQuery())
    {
        ANGLE_CHECK(glContext->getMutableErrorSetForValidation(),
                    glContext->getClientVersion() >= gl::Version(3, 1),
                    "Software ray queries require GLES 3.1", GL_INVALID_OPERATION);
        return stageSoftwareTopLevel(glContext, instances, count);
    }
    ANGLE_CHECK(glContext->getMutableErrorSetForValidation(),
                uint64_t(count) <=
                    context->getRenderer()->getAccelerationStructureProperties().maxInstanceCount,
                "Instance count exceeds native ray query limits", GL_INVALID_VALUE);
    std::vector<VkAccelerationStructureInstanceKHR> descriptors(count);
    std::vector<std::shared_ptr<AccelerationStructureGenerationVk>> children;
    for (GLsizei index = 0; index < count; ++index)
    {
        const auto &instance = instances[index];
        const auto &generation =
            static_cast<AccelerationStructureVk *>(instance.blas->getImplementation())
                ->getGeneration();
        ASSERT(generation);
        children.push_back(generation);
        auto &descriptor = descriptors[index];
        ANGLE_UNSAFE_TODO(
            memcpy(&descriptor.transform, instance.transform.data(), sizeof(descriptor.transform)));
        descriptor.instanceCustomIndex                    = instance.customIndex;
        descriptor.mask                                   = instance.mask;
        descriptor.flags                                  = instance.flags;
        descriptor.instanceShaderBindingTableRecordOffset = 0;
        descriptor.accelerationStructureReference         = generation->address;
    }
    BuildBuffers transient(context);
    vk::BufferHelper *buffer;
    ANGLE_TRY(transient.allocate(
        descriptors.size() * sizeof(descriptors[0]),
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &buffer));
    uint8_t *mapped;
    ANGLE_TRY(buffer->map(context, &mapped));
    ANGLE_UNSAFE_TODO(
        memcpy(mapped, descriptors.data(), descriptors.size() * sizeof(descriptors[0])));
    ANGLE_TRY(buffer->flush(context->getRenderer()));
    VkAccelerationStructureGeometryKHR geometry = {};
    geometry.sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geometry.geometry.instances.sType =
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geometry.geometry.instances.data.deviceAddress =
        buffer->getDeviceAddress(context) + buffer->getOffset();
    return build(context, geometry, count, flags, {buffer}, std::move(children));
}
}  // namespace rx
