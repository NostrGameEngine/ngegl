//
// Copyright 2023 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// ProgramExecutableMtl.cpp: Implementation of ProgramExecutableMtl.
//

#include "libANGLE/renderer/metal/ProgramExecutableMtl.h"

#include <algorithm>
#include <array>
#include <limits>

#include "common/metal_shader_bindings.h"
#include "common/span_util.h"
#include "common/unsafe_buffers.h"
#include "libANGLE/VertexArray.h"
#include "libANGLE/renderer/metal/AccelerationStructureMtl.h"
#include "libANGLE/renderer/metal/BufferMtl.h"
#include "libANGLE/renderer/metal/ContextMtl.h"
#include "libANGLE/renderer/metal/DisplayMtl.h"
#include "libANGLE/renderer/metal/TextureMtl.h"
#include "libANGLE/renderer/metal/blocklayoutMetal.h"
#include "libANGLE/renderer/metal/renderermtl_utils.h"

namespace rx
{
namespace
{
#define SHADER_ENTRY_NAME @"main0"

Serial GenerateProgramSerialId()
{
    static AtomicSerialFactory gProgramSerialFactory;
    return gProgramSerialFactory.generate();
}

bool CompareBlockInfo(const sh::BlockMemberInfo &a, const sh::BlockMemberInfo &b)
{
    return a.offset < b.offset;
}

// Metal requires a single read/write argument for overlapping writable images.
// Separate readonly arguments may share a texture.
bool ImageBindingsOverlap(const gl::ImageUnit &a, const gl::ImageUnit &b)
{
    // A single full-mip view covers layered images and individual slices.
    return a.texture.get() && a.texture.get() == b.texture.get() && a.level == b.level;
}

GLenum GetAliasedReadWriteFormat(id<MTLDevice> device, GLenum format)
{
    switch (format)
    {
        case GL_R32F:
        case GL_R32I:
        case GL_R32UI:
        case GL_RGBA8_SNORM:
        case GL_RGBA8:
        case GL_RGBA8I:
        case GL_RGBA8UI:
            return device.readWriteTextureSupport >= MTLReadWriteTextureTier1 ? GL_R32UI : GL_NONE;
        case GL_RGBA16F:
        case GL_RGBA16I:
        case GL_RGBA16UI:
            return device.readWriteTextureSupport >= MTLReadWriteTextureTier2 ? GL_RGBA16UI : GL_NONE;
        case GL_RGBA32F:
        case GL_RGBA32I:
        case GL_RGBA32UI:
            return device.readWriteTextureSupport >= MTLReadWriteTextureTier2 ? GL_RGBA32UI : GL_NONE;
        default:
            return GL_NONE;
    }
}

angle::Result CollectImageAliases(const gl::Context *glContext,
                                          const gl::ProgramExecutable &executable,
                                          const mtl::TranslatedShaderInfo &shaderInfo,
                                          std::array<uint32_t, 4> *aliases)
{
    ContextMtl *context    = mtl::GetImpl(glContext);
    const gl::State &state = glContext->getState();
    struct ImageUse
    {
        const gl::ImageUnit *unit;
        uint32_t slot;
        bool readOnly;
        bool readWrite;
    };
    std::array<ImageUse, 4> usedImages = {};
    size_t usedImageCount = 0;
    std::array<uint32_t, 4> roots = {0, 1, 2, 3};
    aliases->fill(0);
    auto findRoot = [&](uint32_t slot) {
        while (roots[slot] != slot)
        {
            slot = roots[slot];
        }
        return slot;
    };
    const auto &bindings = executable.getImageBindings();
    for (size_t imageIndex = 0; imageIndex < bindings.size(); ++imageIndex)
    {
        if (imageIndex >= shaderInfo.actualComputeImageBindings.size())
        {
            continue;
        }
        const uint32_t reflectedSlot = shaderInfo.actualComputeImageBindings[imageIndex];
        const uint32_t firstSlot = reflectedSlot & ~angle::metal::kImageBindingFlags;
        if (firstSlot >= mtl::kMaxComputeTextures)
        {
            continue;
        }
        const bool readOnly = (reflectedSlot & angle::metal::kReadOnlyImageBindingBit) != 0;
        const bool readWrite = (reflectedSlot & angle::metal::kReadWriteImageBindingBit) != 0;
        const auto &units = bindings[imageIndex].boundImageUnits;
        for (size_t element = 0; element < units.size(); ++element)
        {
            const gl::ImageUnit &image = state.getImageUnit(units[element]);
            if (!image.texture.get())
            {
                continue;
            }
            const uint32_t slot = firstSlot + static_cast<uint32_t>(element);
            ANGLE_CHECK(context, slot < usedImages.size(), "Invalid Metal image slot",
                        GL_INVALID_OPERATION);
            for (size_t index = 0; index < usedImageCount; ++index)
            {
                const ImageUse &other = usedImages[index];
                if (!ImageBindingsOverlap(image, *other.unit) || (readOnly && other.readOnly))
                {
                    continue;
                }
                const GLenum rawFormat = GetAliasedReadWriteFormat(
                    context->getDisplay()->getMetalDevice(), image.format);
                const bool sameView = rawFormat != GL_NONE &&
                    rawFormat == GetAliasedReadWriteFormat(
                        context->getDisplay()->getMetalDevice(), other.unit->format);
                ANGLE_CHECK(context, sameView,
                            "Incompatible overlapping writable Metal images",
                            GL_INVALID_OPERATION);
                const uint32_t a = findRoot(slot);
                const uint32_t b = findRoot(other.slot);
                roots[std::max(a, b)] = std::min(a, b);
            }
            ANGLE_CHECK(context, usedImageCount < usedImages.size(),
                        "Too many Metal image arguments", GL_INVALID_OPERATION);
            usedImages[usedImageCount++] = {&image, slot, readOnly, readWrite};
            if (readOnly)
            {
                continue;
            }
            for (size_t samplerIndex = 0; samplerIndex < executable.getSamplerBindings().size();
                 ++samplerIndex)
            {
                const auto &metalSampler = shaderInfo.actualSamplerBindings[samplerIndex];
                if (metalSampler.samplerBinding >= mtl::kMaxShaderSamplers ||
                    metalSampler.textureBinding >= mtl::kMaxComputeTextures)
                {
                    continue;
                }
                const auto &sampler = executable.getSamplerBindings()[samplerIndex];
                for (uint32_t samplerElement = 0; samplerElement < sampler.textureUnitsCount;
                     ++samplerElement)
                {
                    const GLuint unit = sampler.getTextureUnit(
                        executable.getSamplerBoundTextureUnits(), samplerElement);
                    ANGLE_CHECK(context, state.getActiveTexturesCache()[unit] != image.texture.get(),
                                "Sampling a writable Metal image is not supported",
                                GL_INVALID_OPERATION);
                }
            }
        }
    }
    for (size_t index = 0; index < usedImageCount; ++index)
    {
        const uint32_t slot = usedImages[index].slot;
        const uint32_t root = findRoot(slot);
        bool shared = root != slot;
        if (!shared)
        {
            for (size_t other = 0; other < usedImageCount; ++other)
            {
                if (usedImages[other].slot != slot && findRoot(usedImages[other].slot) == root)
                {
                    shared = true;
                    break;
                }
            }
        }
        // A native read/write image also uses the shared raw view when it is
        // the sole image: the other two handles then remain read-only/write-only,
        // keeping the total within Metal's eight read/write texture arguments.
        if (shared || usedImages[index].readWrite)
        {
            // The low byte stores a one-based native slot. The remaining bits
            // carry this image unit's GL format for the shader conversion.
            (*aliases)[slot] = (static_cast<uint32_t>(usedImages[index].unit->format) << 8) |
                               (root + 1);
        }
    }
    return angle::Result::Continue;
}

size_t GetAlignmentOfUniformGroup(sh::BlockLayoutMap *blockLayoutMap)
{
    size_t align = 1;
    for (const auto &layoutEntry : *blockLayoutMap)
    {
        align = std::max(mtl::GetMetalAlignmentForGLType(layoutEntry.second.type), align);
    }
    return align;
}

void InitDefaultUniformBlock(const std::vector<sh::Uniform> &uniforms,
                             sh::BlockLayoutMap *blockLayoutMapOut,
                             size_t *blockSizeOut)
{
    if (uniforms.empty())
    {
        *blockSizeOut = 0;
        return;
    }

    // Atomic counters reside exclusively in their indexed device buffer. The
    // default-uniform encoder must never assign them a native value layout.
    std::vector<sh::Uniform> defaultUniforms;
    std::copy_if(uniforms.begin(), uniforms.end(), std::back_inserter(defaultUniforms),
                 [](const sh::Uniform &uniform) { return !gl::IsAtomicCounterType(uniform.type) &&
                        uniform.type != GL_ACCELERATION_STRUCTURE; });
    mtl::BlockLayoutEncoderMTL blockEncoder;
    sh::GetActiveUniformBlockInfo(defaultUniforms, "", &blockEncoder, blockLayoutMapOut);
    size_t blockAlign = GetAlignmentOfUniformGroup(blockLayoutMapOut);
    size_t blockSize  = roundUp(blockEncoder.getCurrentOffset(), blockAlign);

    // TODO(jmadill): I think we still need a valid block for the pipeline even if zero sized.
    if (blockSize == 0)
    {
        *blockSizeOut = 0;
        return;
    }

    *blockSizeOut = blockSize;
    return;
}

template <typename T>
class [[nodiscard]] ScopedAutoClearVector
{
  public:
    ScopedAutoClearVector(std::vector<T> *array) : mArray(*array) {}
    ~ScopedAutoClearVector() { mArray.clear(); }

  private:
    std::vector<T> &mArray;
};

constexpr size_t PipelineParametersToFragmentShaderVariantIndex(bool multisampledRendering,
                                                                bool allowFragDepthWrite)
{
    const size_t index = (allowFragDepthWrite << 1) | multisampledRendering;
    ASSERT(index < kFragmentShaderVariants);
    return index;
}

void InitArgumentBufferEncoder(mtl::Context *context,
                               id<MTLFunction> function,
                               uint32_t bufferIndex,
                               ProgramArgumentBufferEncoderMtl *encoder)
{
    encoder->metalArgBufferEncoder =
        angle::adoptObjCPtr([function newArgumentEncoderWithBufferIndex:bufferIndex]);
    if (encoder->metalArgBufferEncoder)
    {
        const NSUInteger encodedLength      = encoder->metalArgBufferEncoder.get().encodedLength;
        constexpr size_t kArgBufferPoolSize = 64 * 1024;
        const size_t poolSize = std::max(static_cast<size_t>(encodedLength), kArgBufferPoolSize);
        encoder->bufferPool.initialize(context, poolSize, mtl::kArgumentBufferOffsetAlignment, 0);
    }
}

template <typename T>
void UpdateDefaultUniformBlockWithElementSize(GLsizei count,
                                              uint32_t arrayIndex,
                                              int componentCount,
                                              const T *v,
                                              size_t baseElementSize,
                                              const sh::BlockMemberInfo &layoutInfo,
                                              angle::MemoryBuffer *uniformData)
{
    const int elementSize = (int)(baseElementSize * componentCount);

    uint8_t *dst = ANGLE_UNSAFE_TODO(uniformData->data() + layoutInfo.offset);
    if (layoutInfo.arrayStride == 0 || layoutInfo.arrayStride == elementSize)
    {
        uint32_t arrayOffset = arrayIndex * layoutInfo.arrayStride;
        uint8_t *writePtr    = ANGLE_UNSAFE_TODO(dst + arrayOffset);
        ANGLE_UNSAFE_TODO({
            ASSERT(writePtr + (elementSize * count) <= uniformData->data() + uniformData->size());
            memcpy(writePtr, v, elementSize * count);
        })
    }
    else
    {
        // Have to respect the arrayStride between each element of the array.
        int maxIndex = arrayIndex + count;
        for (int writeIndex = arrayIndex, readIndex = 0; writeIndex < maxIndex;
             writeIndex++, readIndex++)
        {
            const int arrayOffset = writeIndex * layoutInfo.arrayStride;
            uint8_t *writePtr     = ANGLE_UNSAFE_TODO(dst + arrayOffset);
            const T *readPtr      = ANGLE_UNSAFE_TODO(v + (readIndex * componentCount));
            ANGLE_UNSAFE_TODO({
                ASSERT(writePtr + elementSize <= uniformData->data() + uniformData->size());
                memcpy(writePtr, readPtr, elementSize);
            })
        }
    }
}
template <typename T>
void ReadFromDefaultUniformBlock(int componentCount,
                                 uint32_t arrayIndex,
                                 T *dst,
                                 size_t elementSize,
                                 const sh::BlockMemberInfo &layoutInfo,
                                 const angle::MemoryBuffer *uniformData)
{
    ReadFromDefaultUniformBlockWithElementSize(componentCount, arrayIndex, dst, sizeof(T),
                                               layoutInfo, uniformData);
}

void ReadFromDefaultUniformBlockWithElementSize(int componentCount,
                                                uint32_t arrayIndex,
                                                void *dst,
                                                size_t baseElementSize,
                                                const sh::BlockMemberInfo &layoutInfo,
                                                const angle::MemoryBuffer *uniformData)
{
    ASSERT(layoutInfo.offset != -1);

    const size_t elementSize = (baseElementSize * componentCount);
    const uint8_t *source    = ANGLE_UNSAFE_TODO(uniformData->data() + layoutInfo.offset);

    if (layoutInfo.arrayStride == 0 || (size_t)layoutInfo.arrayStride == elementSize)
    {
        const uint8_t *readPtr = ANGLE_UNSAFE_TODO(source + arrayIndex * layoutInfo.arrayStride);
        ANGLE_UNSAFE_TODO(memcpy(dst, readPtr, elementSize));
    }
    else
    {
        // Have to respect the arrayStride between each element of the array.
        const int arrayOffset  = arrayIndex * layoutInfo.arrayStride;
        const uint8_t *readPtr = ANGLE_UNSAFE_TODO(source + arrayOffset);
        ANGLE_UNSAFE_TODO(memcpy(dst, readPtr, elementSize));
    }
}

class Std140BlockLayoutEncoderFactory : public gl::CustomBlockLayoutEncoderFactory
{
  public:
    sh::BlockLayoutEncoder *makeEncoder() override { return new sh::Std140BlockEncoder(); }
};

class Std430BlockLayoutEncoderFactory : public gl::CustomBlockLayoutEncoderFactory
{
  public:
    sh::BlockLayoutEncoder *makeEncoder() override { return new sh::Std430BlockEncoder(); }
};

class StdMTLBLockLayoutEncoderFactory : public gl::CustomBlockLayoutEncoderFactory
{
  public:
    sh::BlockLayoutEncoder *makeEncoder() override { return new mtl::BlockLayoutEncoderMTL(); }
};
}  // anonymous namespace

angle::Result UBOConversionInfo::getByteConversionMap(ContextMtl *context,
                                                      mtl::BufferRef *mapOut) const
{
    if (!mByteConversionMap)
    {
        // Each destination byte either copies one source byte, normalizes a
        // four-byte GL boolean, or is padding. Reflection supplies every offset;
        // no application buffer contents are inspected on the CPU.
        constexpr uint32_t kBoolean = 0x80000000u;
        constexpr uint32_t kPadding = 0xffffffffu;
        std::vector<uint32_t> map(metalSize(), kPadding);
        const auto &source      = stdInfo();
        const auto &destination = metalInfo();
        ASSERT(source.size() == destination.size());
        for (size_t member = 0; member < source.size(); ++member)
        {
            const auto &src = source[member];
            const auto &dst = destination[member];
            for (int element = 0; element < src.arraySize; ++element)
            {
                const size_t srcBase = src.offset + element * src.arrayStride;
                const size_t dstBase = dst.offset + element * dst.arrayStride;
                if (gl::IsMatrixType(dst.type))
                {
                    for (int col = 0; col < gl::VariableColumnCount(dst.type); ++col)
                    {
                        for (int row = 0; row < gl::VariableRowCount(dst.type); ++row)
                        {
                            const size_t from =
                                srcBase + (src.isRowMajorMatrix ? row * src.matrixStride + col * 4
                                                                : col * src.matrixStride + row * 4);
                            const size_t to = dstBase + col * dst.matrixStride + row * 4;
                            ASSERT(to + 4 <= map.size());
                            for (size_t byte = 0; byte < 4; ++byte)
                            {
                                map[to + byte] = static_cast<uint32_t>(from + byte);
                            }
                        }
                    }
                }
                else if (gl::VariableComponentType(dst.type) == GL_BOOL)
                {
                    for (int component = 0; component < gl::VariableComponentCount(dst.type);
                         ++component)
                    {
                        ASSERT(dstBase + component < map.size());
                        map[dstBase + component] =
                            kBoolean | static_cast<uint32_t>(srcBase + component * 4);
                    }
                }
                else
                {
                    const size_t bytes = gl::VariableComponentCount(dst.type) * 4;
                    ASSERT(dstBase + bytes <= map.size());
                    for (size_t byte = 0; byte < bytes; ++byte)
                    {
                        map[dstBase + byte] = static_cast<uint32_t>(srcBase + byte);
                    }
                }
            }
        }
        mtl::BufferRef buffer;
        ANGLE_TRY(mtl::Buffer::MakeBuffer(context, map.size() * sizeof(uint32_t), &buffer));
        auto data = buffer->mapNoSync(context);
        ANGLE_UNSAFE_TODO(memcpy(data.data(), map.data(), map.size() * sizeof(uint32_t)));
        buffer->unmapAndFlushSubset(context, 0, map.size() * sizeof(uint32_t));
        mByteConversionMap = std::move(buffer);
    }
    *mapOut = mByteConversionMap;
    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::convertUniformBufferData(ContextMtl *context,
                                                             const UBOConversionInfo &info,
                                                             mtl::BufferPool *pool,
                                                             const mtl::BufferRef &source,
                                                             size_t sourceOffset,
                                                             size_t sourceSize,
                                                             mtl::BufferSlice *destination)
{
    if (!mUniformConversionFunction)
    {
        mtl::TranslatedShaderInfo shader;
        shader.metalShaderSource = std::make_shared<const std::string>(R"(
#include <metal_stdlib>
using namespace metal;
struct CopyParams {
    uint sourceOffsetLow, sourceOffsetHigh, sourceSizeLow, sourceSizeHigh;
    uint sourceStride, destinationStride, totalSize;
};
kernel void main0(const device uchar *source [[buffer(0)]],
                  device uchar *destination [[buffer(1)]],
                  const device uint *map [[buffer(2)]],
                  constant CopyParams &params [[buffer(3)]],
                  uint index [[thread_position_in_grid]])
{
    if (ulong(index) >= params.totalSize) return;
    const ulong sourceOffset = ulong(params.sourceOffsetLow) | (ulong(params.sourceOffsetHigh) << 32u);
    const ulong sourceSize = ulong(params.sourceSizeLow) | (ulong(params.sourceSizeHigh) << 32u);
    const ulong block = ulong(index) / params.destinationStride;
    const uint entry = map[ulong(index) % params.destinationStride];
    uchar value = 0;
    if (entry != 0xffffffffu)
    {
        const ulong offset = block * params.sourceStride + ulong(entry & 0x7fffffffu);
        if ((entry & 0x80000000u) != 0u)
        {
            // Byte reads also handle incomplete trailing source blocks without
            // alignment assumptions or reading beyond the allocation.
            for (uint byte = 0; byte < 4u; ++byte)
                if (offset + byte < sourceSize)
                    value |= source[sourceOffset + offset + byte];
            value = value != 0;
        }
        else if (offset < sourceSize)
            value = source[sourceOffset + offset];
    }
    destination[index] = value;
}
)");
        gl::InfoLog log;
        ANGLE_TRY(CreateMslShaderLib(context, log, &shader, {}));
        mUniformConversionFunction =
            angle::adoptObjCPtr([shader.metalLibrary.get() newFunctionWithName:@"main0"]);
        ANGLE_CHECK(context, mUniformConversionFunction, "Missing uniform conversion kernel",
                    GL_INVALID_OPERATION);
    }
    angle::ObjCPtr<id<MTLComputePipelineState>> pipeline;
    ANGLE_TRY(context->getPipelineCache().getComputePipeline(
        context, mUniformConversionFunction.get(), &pipeline));
    mtl::BufferRef map;
    ANGLE_TRY(info.getByteConversionMap(context, &map));
    const size_t blocks =
        std::max<size_t>(1, sourceSize / info.stdSize() + (sourceSize % info.stdSize() != 0));
    ANGLE_CHECK(context, info.metalSize() && blocks <= UINT32_MAX / info.metalSize(),
                "Uniform conversion allocation exceeds the GPU index range", GL_OUT_OF_MEMORY);
    const size_t totalSize = blocks * info.metalSize();
    pool->releaseInFlightBuffers(context);
    ANGLE_TRY(pool->allocate(context, totalSize, destination));
    ANGLE_TRY(pool->commit(context));
    // MSL 2.1 permits 64-bit arithmetic, but not ulong members in buffer
    // parameter types. Preserve full source offsets through pairs of uints.
    const std::array<uint32_t, 7> params = {
        static_cast<uint32_t>(sourceOffset),   static_cast<uint32_t>(sourceOffset >> 32),
        static_cast<uint32_t>(sourceSize),     static_cast<uint32_t>(sourceSize >> 32),
        static_cast<uint32_t>(info.stdSize()), static_cast<uint32_t>(info.metalSize()),
        static_cast<uint32_t>(totalSize)};
    auto *encoder = context->getComputeCommandEncoder();
    encoder->setComputePipelineState(pipeline.get());
    encoder->setBuffer(source, 0, 0);
    encoder->setBufferForWrite(destination->buffer(), destination->offset(), 1);
    encoder->setBuffer(map, 0, 2);
    encoder->setData(params, 3);
    const size_t width = std::min<size_t>(64, pipeline.get().maxTotalThreadsPerThreadgroup);
    encoder->dispatch(MTLSizeMake((totalSize + width - 1) / width, 1, 1), MTLSizeMake(width, 1, 1));
    return angle::Result::Continue;
}

angle::Result CreateMslShaderLib(mtl::Context *context,
                                 gl::InfoLog &infoLog,
                                 mtl::TranslatedShaderInfo *translatedMslInfo,
                                 const std::map<std::string, std::string> &substitutionMacros)
{
    ANGLE_MTL_OBJC_SCOPE
    {
        mtl::LibraryCache &libraryCache = context->getDisplay()->getLibraryCache();

        // Convert to actual binary shader
        angle::ObjCPtr<NSError> err;
        const bool disableFastMath      = translatedMslInfo->hasIsnanOrIsinf;
        const bool usesInvariance       = translatedMslInfo->hasInvariant;
        auto macros                     = substitutionMacros;
        if (translatedMslInfo->requiresComputeMemoryFences)
        {
            macros["ANGLE_METAL_COMPUTE_MEMORY_FENCES"] = "1";
        }
        translatedMslInfo->metalLibrary = libraryCache.getOrCompileShaderLibrary(
            context->getDisplay(), translatedMslInfo->metalShaderSource, macros, disableFastMath,
            usesInvariance, &err);
        if (err || !translatedMslInfo->metalLibrary)
        {
            infoLog << "Internal error while linking shader. MSL compilation error:\n"
                    << (err ? err.get().localizedDescription.UTF8String : "unknown error")
                    << ".\nTranslated source:\n"
                    << *(translatedMslInfo->metalShaderSource);
            ANGLE_MTL_CHECK(context, translatedMslInfo->metalLibrary, err);
        }
        return angle::Result::Continue;
    }
}
DefaultUniformBlockMtl::DefaultUniformBlockMtl() {}

DefaultUniformBlockMtl::~DefaultUniformBlockMtl() = default;

ProgramExecutableMtl::ProgramExecutableMtl(const gl::ProgramExecutable *executable)
    : ProgramExecutableImpl(executable),
      mProgramSerialId(GenerateProgramSerialId())
{
    mCurrentShaderVariants.fill(nullptr);

    for (gl::ShaderType shaderType : gl::AllShaderTypes())
    {
        mMslShaderTranslateInfo[shaderType].reset();
    }
    mMslXfbOnlyVertexShaderInfo.reset();
    mMslXfbRasterVertexShaderInfo.reset();
}

ProgramExecutableMtl::~ProgramExecutableMtl() {}

void ProgramExecutableMtl::destroy(const gl::Context *context)
{
    auto contextMtl = mtl::GetImpl(context);
    reset(contextMtl);
}

void ProgramExecutableMtl::reset(ContextMtl *context)
{
    mFlatAttributeSources      = 0;
    mUniformConversionFunction = nil;
    mLegalizedOffsetedUniformBuffers.clear();

    for (auto &block : mDefaultUniformBlocks)
    {
        block.uniformLayout.clear();
    }

    for (gl::ShaderType shaderType : gl::AllShaderTypes())
    {
        mMslShaderTranslateInfo[shaderType].reset();
        mCurrentShaderVariants[shaderType] = nullptr;
    }
    mMslXfbOnlyVertexShaderInfo.reset();
    mMslXfbRasterVertexShaderInfo.reset();

    for (auto &specialization : mVertexShaderVariants)
    {
        for (ProgramShaderObjVariantMtl &var : specialization)
        {
            var.reset(context);
        }
    }
    for (ProgramShaderObjVariantMtl &var : mFragmentShaderVariants)
    {
        var.reset(context);
    }

    mComputeAccelerationStructureEncoder.reset(context);
    mComputeFunction = nil;
    mComputePipeline = nil;
    for (gl::ShaderType shaderType : gl::AllShaderTypes())
    {
        if (mDefaultUniformBufferPools[shaderType])
        {
            mDefaultUniformBufferPools[shaderType]->destroy(context);
            mDefaultUniformBufferPools[shaderType].reset();
        }
    }
}

angle::Result ProgramExecutableMtl::load(ContextMtl *contextMtl, gl::BinaryInputStream *stream)
{
    mComputeFunction = nil;
    mComputePipeline = nil;
    loadTranslatedShaders(stream);
    loadShaderInternalInfo(stream);
    mMslXfbRasterVertexShaderInfo = mMslShaderTranslateInfo[gl::ShaderType::Vertex];
    mMslXfbRasterVertexShaderInfo.metalLibrary = nullptr;
    ANGLE_TRY(loadDefaultUniformBlocksInfo(contextMtl, stream));
    return loadInterfaceBlockInfo(stream);
}

void ProgramExecutableMtl::save(gl::BinaryOutputStream *stream)
{
    saveTranslatedShaders(stream);
    saveShaderInternalInfo(stream);
    saveDefaultUniformBlocksInfo(stream);
    saveInterfaceBlockInfo(stream);
}

void ProgramExecutableMtl::saveInterfaceBlockInfo(gl::BinaryOutputStream *stream)
{
    // Serializes the uniformLayout data of mDefaultUniformBlocks
    // First, save the number of Ib's to process
    stream->writeInt<unsigned int>((unsigned int)mUniformBlockConversions.size());
    // Next, iterate through all of the conversions.
    for (const auto &conversion : mUniformBlockConversions)
    {
        // Write the name of the conversion
        stream->writeString(conversion.first);
        // Write the number of entries in the conversion
        const UBOConversionInfo &conversionInfo = conversion.second;
        stream->writeVector(conversionInfo.stdInfo());
        stream->writeVector(conversionInfo.metalInfo());
        stream->writeInt<size_t>(conversionInfo.stdSize());
        stream->writeInt<size_t>(conversionInfo.metalSize());
    }
}

angle::Result ProgramExecutableMtl::loadInterfaceBlockInfo(gl::BinaryInputStream *stream)
{
    mUniformBlockConversions.clear();
    // First, load the number of Ib's to process
    uint32_t numBlocks = stream->readInt<uint32_t>();
    // Next, iterate through all of the conversions.
    for (uint32_t nBlocks = 0; nBlocks < numBlocks; ++nBlocks)
    {
        // Read the name of the conversion
        std::string blockName = stream->readString();
        // Read the number of entries in the conversion
        std::vector<sh::BlockMemberInfo> stdInfo, metalInfo;
        stream->readVector(&stdInfo);
        stream->readVector(&metalInfo);
        size_t stdSize   = stream->readInt<size_t>();
        size_t metalSize = stream->readInt<size_t>();
        mUniformBlockConversions.insert(
            {blockName, UBOConversionInfo(stdInfo, metalInfo, stdSize, metalSize)});
    }
    return angle::Result::Continue;
}

void ProgramExecutableMtl::saveDefaultUniformBlocksInfo(gl::BinaryOutputStream *stream)
{
    // Serializes the uniformLayout data of mDefaultUniformBlocks
    for (gl::ShaderType shaderType : gl::AllShaderTypes())
    {
        stream->writeVector(mDefaultUniformBlocks[shaderType].uniformLayout);
    }

    // Serializes required uniform block memory sizes
    for (gl::ShaderType shaderType : gl::AllShaderTypes())
    {
        stream->writeInt(mDefaultUniformBlocks[shaderType].uniformData.size());
    }
}

angle::Result ProgramExecutableMtl::loadDefaultUniformBlocksInfo(mtl::Context *context,
                                                                 gl::BinaryInputStream *stream)
{
    gl::ShaderMap<size_t> requiredBufferSize;
    requiredBufferSize.fill(0);
    // Deserializes the uniformLayout data of mDefaultUniformBlocks
    for (gl::ShaderType shaderType : gl::AllShaderTypes())
    {
        stream->readVector(&mDefaultUniformBlocks[shaderType].uniformLayout);
    }

    // Deserializes required uniform block memory sizes
    for (gl::ShaderType shaderType : gl::AllShaderTypes())
    {
        requiredBufferSize[shaderType] = stream->readInt<size_t>();
    }

    return resizeDefaultUniformBlocksMemory(context, requiredBufferSize);
}

void ProgramExecutableMtl::saveShaderInternalInfo(gl::BinaryOutputStream *stream)
{
    for (gl::ShaderType shaderType : gl::AllShaderTypes())
    {
        // Preserve the old bit 0 and the binary record size for ordinary shaders.
        const auto &info = mMslShaderTranslateInfo[shaderType];
        stream->writeInt<int>((info.hasUBOArgumentBuffer ? 1 : 0) | (info.hasTextureTable ? 2 : 0));
        for (const mtl::SamplerBinding &binding :
             mMslShaderTranslateInfo[shaderType].actualSamplerBindings)
        {
            stream->writeInt<uint32_t>(binding.textureBinding);
            stream->writeInt<uint32_t>(binding.samplerBinding);
        }
        for (int rwTextureBinding : mMslShaderTranslateInfo[shaderType].actualImageBindings)
        {
            stream->writeInt<int>(rwTextureBinding);
        }

        for (uint32_t uboBinding : mMslShaderTranslateInfo[shaderType].actualUBOBindings)
        {
            stream->writeInt<uint32_t>(uboBinding);
        }
        stream->writeVector(mMslShaderTranslateInfo[shaderType].actualSSBOBindings);
        stream->writeVector(mMslShaderTranslateInfo[shaderType].actualComputeImageBindings);
        stream->writeBool(mMslShaderTranslateInfo[shaderType].requiresComputeMemoryFences);
        stream->writeBool(mMslShaderTranslateInfo[shaderType].hasInvariant);
    }
    for (size_t xfbBindIndex = 0; xfbBindIndex < mtl::kMaxShaderXFBs; xfbBindIndex++)
    {
        stream->writeInt(
            mMslShaderTranslateInfo[gl::ShaderType::Vertex].actualXFBBindings[xfbBindIndex]);
    }

    // Write out XFB info.
    {
        stream->writeInt<int>(mMslXfbOnlyVertexShaderInfo.hasUBOArgumentBuffer);
        for (mtl::SamplerBinding &binding : mMslXfbOnlyVertexShaderInfo.actualSamplerBindings)
        {
            stream->writeInt<uint32_t>(binding.textureBinding);
            stream->writeInt<uint32_t>(binding.samplerBinding);
        }
        for (int rwTextureBinding : mMslXfbOnlyVertexShaderInfo.actualImageBindings)
        {
            stream->writeInt<int>(rwTextureBinding);
        }

        for (uint32_t &uboBinding : mMslXfbOnlyVertexShaderInfo.actualUBOBindings)
        {
            stream->writeInt<uint32_t>(uboBinding);
        }
        for (size_t xfbBindIndex = 0; xfbBindIndex < mtl::kMaxShaderXFBs; xfbBindIndex++)
        {
            stream->writeInt(mMslXfbOnlyVertexShaderInfo.actualXFBBindings[xfbBindIndex]);
        }
    }

    stream->writeInt(mFlatAttributeSources);
}

void ProgramExecutableMtl::loadShaderInternalInfo(gl::BinaryInputStream *stream)
{
    for (gl::ShaderType shaderType : gl::AllShaderTypes())
    {
        const int arguments = stream->readInt<int>();
        mMslShaderTranslateInfo[shaderType].hasUBOArgumentBuffer = (arguments & 1) != 0;
        mMslShaderTranslateInfo[shaderType].hasTextureTable = (arguments & 2) != 0;
        for (mtl::SamplerBinding &binding :
             mMslShaderTranslateInfo[shaderType].actualSamplerBindings)
        {
            binding.textureBinding = stream->readInt<uint32_t>();
            binding.samplerBinding = stream->readInt<uint32_t>();
        }
        for (int &rwTextureBinding : mMslShaderTranslateInfo[shaderType].actualImageBindings)
        {
            rwTextureBinding = stream->readInt<int>();
        }

        for (uint32_t &uboBinding : mMslShaderTranslateInfo[shaderType].actualUBOBindings)
        {
            uboBinding = stream->readInt<uint32_t>();
        }
        stream->readVector(&mMslShaderTranslateInfo[shaderType].actualSSBOBindings);
        stream->readVector(&mMslShaderTranslateInfo[shaderType].actualComputeImageBindings);
        mMslShaderTranslateInfo[shaderType].requiresComputeMemoryFences = stream->readBool();
        mMslShaderTranslateInfo[shaderType].hasInvariant = stream->readBool();
    }

    for (size_t xfbBindIndex = 0; xfbBindIndex < mtl::kMaxShaderXFBs; xfbBindIndex++)
    {
        stream->readInt(
            &mMslShaderTranslateInfo[gl::ShaderType::Vertex].actualXFBBindings[xfbBindIndex]);
    }
    // Load Transform Feedback info
    {
        mMslXfbOnlyVertexShaderInfo.hasUBOArgumentBuffer = stream->readInt<int>() != 0;
        for (mtl::SamplerBinding &binding : mMslXfbOnlyVertexShaderInfo.actualSamplerBindings)
        {
            binding.textureBinding = stream->readInt<uint32_t>();
            binding.samplerBinding = stream->readInt<uint32_t>();
        }
        for (int &rwTextureBinding : mMslXfbOnlyVertexShaderInfo.actualImageBindings)
        {
            rwTextureBinding = stream->readInt<int>();
        }

        for (uint32_t &uboBinding : mMslXfbOnlyVertexShaderInfo.actualUBOBindings)
        {
            uboBinding = stream->readInt<uint32_t>();
        }
        for (size_t xfbBindIndex = 0; xfbBindIndex < mtl::kMaxShaderXFBs; xfbBindIndex++)
        {
            stream->readInt(&mMslXfbOnlyVertexShaderInfo.actualXFBBindings[xfbBindIndex]);
        }
        mMslXfbOnlyVertexShaderInfo.metalLibrary = nullptr;
        mMslXfbOnlyVertexShaderInfo.actualComputeImageBindings =
            mMslShaderTranslateInfo[gl::ShaderType::Vertex].actualComputeImageBindings;
    }

    mFlatAttributeSources = stream->readInt<uint32_t>();
}

void ProgramExecutableMtl::saveTranslatedShaders(gl::BinaryOutputStream *stream)
{
    auto writeTranslatedSource = [](gl::BinaryOutputStream *stream,
                                    const mtl::TranslatedShaderInfo &shaderInfo) {
        const std::string &source =
            shaderInfo.metalShaderSource ? *shaderInfo.metalShaderSource : std::string();
        stream->writeString(source);
    };

    // Write out shader sources for all shader types
    for (const gl::ShaderType shaderType : gl::AllShaderTypes())
    {
        writeTranslatedSource(stream, mMslShaderTranslateInfo[shaderType]);
    }
    writeTranslatedSource(stream, mMslXfbOnlyVertexShaderInfo);
}

void ProgramExecutableMtl::loadTranslatedShaders(gl::BinaryInputStream *stream)
{
    auto readTranslatedSource = [](gl::BinaryInputStream *stream,
                                   mtl::TranslatedShaderInfo &shaderInfo) {
        std::string source = stream->readString();
        if (!source.empty())
        {
            shaderInfo.metalShaderSource = std::make_shared<const std::string>(std::move(source));
        }
        else
        {
            shaderInfo.metalShaderSource = nullptr;
        }
    };

    // Read in shader sources for all shader types
    for (const gl::ShaderType shaderType : gl::AllShaderTypes())
    {
        readTranslatedSource(stream, mMslShaderTranslateInfo[shaderType]);
    }
    readTranslatedSource(stream, mMslXfbOnlyVertexShaderInfo);
}

void ProgramExecutableMtl::linkUpdateHasFlatAttributes(
    const gl::SharedCompiledShaderState &vertexShader,
    const std::unordered_map<std::string, std::string> *copies)
{
    mFlatAttributeSources = 0;
    if (!vertexShader)
    {
        return;
    }
    for (const auto &attribute : mExecutable->getProgramInputs())
    {
        if (attribute.getInterpolation() == sh::INTERPOLATION_FLAT)
        {
            mFlatAttributeSources = 1;
            return;
        }
    }
    for (const auto &output : vertexShader->outputVaryings)
    {
        if (output.interpolation != sh::INTERPOLATION_FLAT)
        {
            continue;
        }
        if (copies)
        {
            auto copy = copies->find(output.name);
            if (copy != copies->end())
            {
                const GLuint location = mExecutable->getAttributeLocation(copy->second);
                if (location < 30)
                {
                    mFlatAttributeSources |= 2u << location;
                    continue;
                }
            }
        }
        mFlatAttributeSources = 1;
        return;
    }
}

angle::Result ProgramExecutableMtl::initDefaultUniformBlocks(
    mtl::Context *context,
    const gl::ShaderMap<gl::SharedCompiledShaderState> &shaders)
{
    // Process vertex and fragment uniforms into std140 packing.
    gl::ShaderMap<sh::BlockLayoutMap> layoutMap;
    gl::ShaderMap<size_t> requiredBufferSize;
    requiredBufferSize.fill(0);

    for (gl::ShaderType shaderType : mExecutable->getLinkedShaderStages())
    {
        const gl::SharedCompiledShaderState &shader = shaders[shaderType];
        if (shader)
        {
            const std::vector<sh::Uniform> &uniforms = shader->uniforms;
            InitDefaultUniformBlock(uniforms, &layoutMap[shaderType],
                                    &requiredBufferSize[shaderType]);
            // Set up block conversion buffer
            if (shaderType != gl::ShaderType::Compute)
            {
                initUniformBlocksRemapper(shader);
            }
        }
    }

    // Init the default block layout info.
    const auto &uniforms         = mExecutable->getUniforms();
    const auto &uniformNames     = mExecutable->getUniformNames();
    const auto &uniformLocations = mExecutable->getUniformLocations();
    for (const gl::VariableLocation &location : uniformLocations)
    {
        gl::ShaderMap<sh::BlockMemberInfo> layoutInfo;

        if (location.used() && !location.ignored)
        {
            const gl::LinkedUniform &uniform = uniforms[location.index];
            if (uniform.isInDefaultBlock() && !uniform.isSampler() && !uniform.isImage() &&
                !uniform.isAtomicCounter() && !uniform.isAccelerationStructure())
            {
                std::string uniformName = uniformNames[location.index];
                if (uniform.isArray())
                {
                    // Remove only the innermost array suffix. Outer array indices
                    // identify distinct entries in the default-block layout map.
                    uniformName = gl::StripLastArrayIndex(uniformName);
                }

                bool found = false;

                for (gl::ShaderType shaderType : mExecutable->getLinkedShaderStages())
                {
                    auto it = layoutMap[shaderType].find(uniformName);
                    if (it != layoutMap[shaderType].end())
                    {
                        found                  = true;
                        layoutInfo[shaderType] = it->second;
                    }
                }

                ASSERT(found);
            }
        }

        for (gl::ShaderType shaderType : mExecutable->getLinkedShaderStages())
        {
            mDefaultUniformBlocks[shaderType].uniformLayout.push_back(layoutInfo[shaderType]);
        }
    }

    return resizeDefaultUniformBlocksMemory(context, requiredBufferSize);
}

angle::Result ProgramExecutableMtl::resizeDefaultUniformBlocksMemory(
    mtl::Context *context,
    const gl::ShaderMap<size_t> &requiredBufferSize)
{
    for (gl::ShaderType shaderType : mExecutable->getLinkedShaderStages())
    {
        if (requiredBufferSize[shaderType] > 0)
        {
            ASSERT(requiredBufferSize[shaderType] <= mtl::kDefaultUniformsMaxSize);

            ANGLE_CHECK_GL_ALLOC(context, mDefaultUniformBlocks[shaderType].uniformData.resize(
                                              requiredBufferSize[shaderType]));
            // Initialize uniform buffer memory to zero by default.
            mDefaultUniformBlocks[shaderType].uniformData.fill(0);
            mDefaultUniformBlocksDirty.set(shaderType);
        }
    }

    return angle::Result::Continue;
}

// TODO(http://anglebug.com/42266442) Upgrade ANGLE Uniform buffer remapper to compute shaders
void ProgramExecutableMtl::initUniformBlocksRemapper(const gl::SharedCompiledShaderState &shader)
{
    std::unordered_map<std::string, UBOConversionInfo> conversionMap;
    const std::vector<sh::InterfaceBlock> ibs = shader->uniformBlocks;
    for (const sh::InterfaceBlock &ib : ibs)
    {

        if (mUniformBlockConversions.find(ib.name) == mUniformBlockConversions.end())
        {
            mtl::BlockLayoutEncoderMTL metalEncoder;
            sh::BlockLayoutEncoder *encoder;
            switch (ib.layout)
            {
                case sh::BLOCKLAYOUT_PACKED:
                case sh::BLOCKLAYOUT_SHARED:
                case sh::BLOCKLAYOUT_STD140:
                {
                    Std140BlockLayoutEncoderFactory factory;
                    encoder = factory.makeEncoder();
                }
                break;
                case sh::BLOCKLAYOUT_STD430:
                {
                    Std430BlockLayoutEncoderFactory factory;
                    encoder = factory.makeEncoder();
                }
                break;
            }
            sh::BlockLayoutMap blockLayoutMapOut, stdMapOut;

            sh::GetInterfaceBlockInfo(ib.fields, "", &metalEncoder, &blockLayoutMapOut);
            sh::GetInterfaceBlockInfo(ib.fields, "", encoder, &stdMapOut);

            auto stdIterator = stdMapOut.begin();
            auto mtlIterator = blockLayoutMapOut.begin();

            std::vector<sh::BlockMemberInfo> stdConversions, mtlConversions;
            while (stdIterator != stdMapOut.end())
            {
                stdConversions.push_back(stdIterator->second);
                mtlConversions.push_back(mtlIterator->second);
                stdIterator++;
                mtlIterator++;
            }
            std::sort(stdConversions.begin(), stdConversions.end(), CompareBlockInfo);
            std::sort(mtlConversions.begin(), mtlConversions.end(), CompareBlockInfo);

            size_t stdSize    = encoder->getCurrentOffset();
            size_t metalAlign = GetAlignmentOfUniformGroup(&blockLayoutMapOut);
            size_t metalSize  = roundUp(metalEncoder.getCurrentOffset(), metalAlign);

            conversionMap.insert(
                {ib.name, UBOConversionInfo(stdConversions, mtlConversions, stdSize, metalSize)});
            SafeDelete(encoder);
        }
    }
    mUniformBlockConversions.insert(conversionMap.begin(), conversionMap.end());
}

mtl::BufferPool *ProgramExecutableMtl::getBufferPool(ContextMtl *context, gl::ShaderType shaderType)
{
    auto &pool = mDefaultUniformBufferPools[shaderType];
    if (pool == nullptr)
    {
        DefaultUniformBlockMtl &uniformBlock = mDefaultUniformBlocks[shaderType];

        // Size each buffer to hold 10 draw calls worth of uniform updates before creating extra
        // buffers. This number was chosen loosely to balance the size of buffers versus the total
        // number allocated. Without any sub-allocation, the total buffer count can reach the
        // thousands when many draw calls are issued with the same program.
        size_t bufferSize =
            std::max(uniformBlock.uniformData.size() * 10, mtl::kDefaultUniformsMaxSize * 2);

        pool.reset(new mtl::BufferPool(false));

        // Allow unbounded growth of the buffer count. Doing a full CPU/GPU sync waiting for new
        // uniform uploads has catastrophic performance cost.
        pool->initialize(context, bufferSize, mtl::kUniformBufferSettingOffsetMinAlignment, 0);
    }
    return pool.get();
}

void ProgramExecutableMtl::installLinkedShaders(gl::ShaderMap<mtl::TranslatedShaderInfo> shaders)
{
    mMslShaderTranslateInfo     = std::move(shaders);
    mMslXfbOnlyVertexShaderInfo = mMslShaderTranslateInfo[gl::ShaderType::Vertex];
    mMslXfbRasterVertexShaderInfo = mMslShaderTranslateInfo[gl::ShaderType::Vertex];
    mMslXfbRasterVertexShaderInfo.metalLibrary = nullptr;
    mComputeFunction            = nil;
    mComputePipeline            = nil;
}

angle::Result ProgramExecutableMtl::initializeComputePipelineForLink(mtl::Context *context,
                                                                     gl::InfoLog &infoLog)
{
    ANGLE_MTL_OBJC_SCOPE
    {
        const auto &info = getComputeShaderInfo();
        auto function = angle::adoptObjCPtr([info.metalLibrary.get() newFunctionWithName:@"main0"]);
        if (!function)
        {
            infoLog << "Metal compute entry point is missing.";
            return angle::Result::Stop;
        }
        id<MTLDevice> device = context->getDisplay()->getMetalDevice();
        NSError *error       = nil;
        auto pipeline =
            angle::adoptObjCPtr([device newComputePipelineStateWithFunction:function.get()
                                                                      error:&error]);
        if (!pipeline || error)
        {
            infoLog << "Metal compute pipeline creation failed: "
                    << (error ? error.localizedDescription.UTF8String : "unknown error");
            return angle::Result::Stop;
        }
        const auto &size         = mExecutable->getComputeShaderLocalSize();
        const size_t invocations = size_t(size[0]) * size_t(size[1]) * size_t(size[2]);
        if (invocations > pipeline.get().maxTotalThreadsPerThreadgroup)
        {
            infoLog << "Compute local size exceeds the Metal pipeline's threadgroup limit.";
            return angle::Result::Stop;
        }
        if (pipeline.get().staticThreadgroupMemoryLength > device.maxThreadgroupMemoryLength)
        {
            infoLog << "Compute static threadgroup memory exceeds the Metal device limit.";
            return angle::Result::Stop;
        }
        mComputeFunction = std::move(function);
        mComputePipeline = std::move(pipeline);
        return angle::Result::Continue;
    }
}

angle::Result ProgramExecutableMtl::getComputePipeline(
    ContextMtl *context,
    angle::ObjCPtr<id<MTLComputePipelineState>> *pipelineOut)
{
    ANGLE_CHECK(context, mExecutable->hasLinkedShaderStage(gl::ShaderType::Compute),
                "Program has no linked compute stage", GL_INVALID_OPERATION);
    if (!mComputePipeline)
    {
        auto &info = mMslShaderTranslateInfo[gl::ShaderType::Compute];
        if (!info.metalLibrary)
        {
            ANGLE_TRY(CreateMslShaderLib(context, mExecutable->getInfoLog(), &info, {}));
        }
        mComputeFunction =
            angle::adoptObjCPtr([info.metalLibrary.get() newFunctionWithName:@"main0"]);
        ANGLE_CHECK(context, mComputeFunction, "Metal compute entry point is missing",
                    GL_INVALID_OPERATION);
        ANGLE_TRY(context->getPipelineCache().getComputePipeline(context, mComputeFunction.get(),
                                                                 &mComputePipeline));
    }
    else
    {
        // Publish the linked state into this context's normal pipeline cache.
        // Linking may run on a worker and must not touch that cache there.
        ANGLE_TRY(context->getPipelineCache().getComputePipeline(
            context, mComputeFunction.get(), &mComputePipeline, mComputePipeline.get()));
    }
    *pipelineOut = mComputePipeline;
    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::setupDispatch(const gl::Context *glContext,
                                                  mtl::ComputeCommandEncoder **encoderOut)
{
    ContextMtl *context = mtl::GetImpl(glContext);
    angle::ObjCPtr<id<MTLComputePipelineState>> pipeline;
    ANGLE_TRY(getComputePipeline(context, &pipeline));
    const auto &size         = mExecutable->getComputeShaderLocalSize();
    const size_t invocations = size[0] * size[1] * size[2];
    ANGLE_CHECK(context, invocations <= pipeline.get().maxTotalThreadsPerThreadgroup,
                "Compute local size exceeds this Metal pipeline's limit", GL_INVALID_OPERATION);
    const auto &glState = glContext->getState();
    const auto &info    = getComputeShaderInfo();
    std::array<uint32_t, 4> imageAliases = {};
    ANGLE_TRY(CollectImageAliases(glContext, *mExecutable, info, &imageAliases));
    mtl::ComputeDriverUniforms driver;
    std::array<mtl::BufferRef, mtl::kMaxComputeStorageBuffers> buffers;
    std::array<size_t, mtl::kMaxComputeStorageBuffers> offsets = {};
    const auto &blocks = mExecutable->getShaderStorageBlocks();
    for (size_t block = 0; block < blocks.size(); ++block)
    {
        const uint32_t slot = info.actualSSBOBindings[block];
        if (slot >= mtl::kMaxComputeStorageBuffers)
        {
            continue;
        }
        const auto &binding =
            glState.getIndexedShaderStorageBuffer(mExecutable->getShaderStorageBlockBinding(block));
        ANGLE_CHECK(context, binding.get(), "Missing shader storage buffer", GL_INVALID_OPERATION);
        buffers[slot] = mtl::GetImpl(binding.get())->getCurrentBuffer();
        offsets[slot] = static_cast<size_t>(binding.getOffset());
        driver.storageBufferSizes[slot] =
            mtl::EncodeStorageBufferSize(gl::GetBoundBufferAvailableSize(binding));
    }
    // Resource classes share the same allocation and dependency tracking used by
    // graphics. MarkShaderStorageUsage in the frontend invalidates GL caches.
    auto &uniform = mDefaultUniformBlocks[gl::ShaderType::Compute].uniformData;
    mtl::BufferSlice uploaded;
    if (uniform.size() > mtl::kInlineConstDataMaxSize)
    {
        auto *pool = getBufferPool(context, gl::ShaderType::Compute);
        pool->releaseInFlightBuffers(context);
        angle::Span<uint8_t> mapped;
        ANGLE_TRY(pool->allocateAndMap(context, uniform.size(), &mapped, &uploaded));
        angle::SpanMemcpy(mapped, uniform.span());
        ANGLE_TRY(pool->commit(context));
    }
    std::array<mtl::BufferRef, mtl::kMaxShaderBuffers> uniformBuffers;
    std::array<size_t, mtl::kMaxShaderBuffers> uniformOffsets = {};
    for (size_t i = 0; i < mExecutable->getUniformBlocks().size(); ++i)
    {
        const uint32_t slot = info.actualUBOBindings[i];
        if (slot >= mtl::kMaxShaderBuffers)
        {
            continue;
        }
        const auto &binding =
            glState.getIndexedUniformBuffer(mExecutable->getUniformBlockBinding(i));
        ANGLE_CHECK(context, binding.get(), "Missing compute uniform buffer", GL_INVALID_OPERATION);
        uniformBuffers[slot] = mtl::GetImpl(binding.get())->getCurrentBuffer();
        uniformOffsets[slot] = static_cast<size_t>(binding.getOffset());
    }
    mtl::BufferRef atomicBuffer;
    size_t atomicOffset = 0;
    if (!mExecutable->getAtomicCounterBuffers().empty())
    {
        const auto &binding = glState.getIndexedAtomicCounterBuffer(0);
        ANGLE_CHECK(context, binding.get(), "Missing compute atomic counter buffer",
                    GL_INVALID_OPERATION);
        atomicBuffer = mtl::GetImpl(binding.get())->getCurrentBuffer();
        atomicOffset = static_cast<size_t>(binding.getOffset());
    }
    struct SampledTexture
    {
        TextureMtl *texture;
        gl::Sampler *sampler;
        uint32_t textureSlot;
        uint32_t samplerSlot;
    };
    std::vector<SampledTexture> sampledTextures;
    const auto &completeTextures = glState.getActiveTexturesCache();
    for (size_t i = 0; i < mExecutable->getSamplerBindings().size(); ++i)
    {
        const auto &binding      = mExecutable->getSamplerBindings()[i];
        const auto &metalBinding = info.actualSamplerBindings[i];
        if (metalBinding.samplerBinding >= mtl::kMaxShaderSamplers ||
            metalBinding.textureBinding >= mtl::kMaxComputeTextures)
        {
            continue;
        }
        for (uint32_t element = 0; element < binding.textureUnitsCount; ++element)
        {
            const GLuint unit =
                binding.getTextureUnit(mExecutable->getSamplerBoundTextureUnits(), element);
            gl::Texture *texture = completeTextures[unit];
            if (!texture)
            {
                ANGLE_TRY(context->getIncompleteTexture(glContext, binding.textureType,
                                                        binding.format, &texture));
            }
            TextureMtl *backend = mtl::GetImpl(texture);
            ANGLE_TRY(backend->ensureNativeStorageCreated(glContext, true,
                                                          ImageMipLevels::EnabledLevels));
            sampledTextures.push_back({backend, context->getState().getSampler(unit),
                                       metalBinding.textureBinding + element,
                                       metalBinding.samplerBinding + element});
        }
    }
    struct StorageImage
    {
        TextureMtl *texture;
        const gl::ImageUnit *unit;
        uint32_t slot;
        bool planar;
    };
    std::array<std::array<uint32_t, 2>, 4> imageMetadata = {};
    std::vector<StorageImage> storageImages;
    for (size_t i = 0; i < mExecutable->getImageBindings().size(); ++i)
    {
        const uint32_t slot = info.actualComputeImageBindings[i] &
                              ~angle::metal::kImageBindingFlags;
        if (slot >= mtl::kMaxComputeTextures)
        {
            continue;
        }
        const auto &binding = mExecutable->getImageBindings()[i];
        for (size_t element = 0; element < binding.boundImageUnits.size(); ++element)
        {
            const auto &unit = glState.getImageUnit(binding.boundImageUnits[element]);
            const bool planar = binding.textureType == gl::TextureType::_2D;
            ASSERT(slot + element < imageMetadata.size());
            imageMetadata[slot + element][0] = unit.texture.get() &&
                    unit.texture->getType() == gl::TextureType::_2D
                ? 0 : static_cast<uint32_t>(unit.layer);
            imageMetadata[slot + element][1] = imageAliases[slot + element];
            if (!unit.texture.get())
            {
                storageImages.push_back(
                    {nullptr, &unit, static_cast<uint32_t>(slot + element), planar});
                continue;
            }
            TextureMtl *texture = mtl::GetImpl(unit.texture.get());
            ANGLE_TRY(texture->ensureNativeStorageCreated(glContext, true,
                                                          ImageMipLevels::EnabledLevels));
            storageImages.push_back(
                {texture, &unit, static_cast<uint32_t>(slot + element), planar});
        }
    }
    // Texture allocation/uploads can end the current compute encoder. Obtain
    // it only after every resource is ready, then bind this dispatch's state.
    auto *encoder = context->getComputeCommandEncoder();
    encoder->setComputePipelineState(pipeline.get());
    for (size_t slot = 0; slot < buffers.size(); ++slot)
    {
        if (buffers[slot])
        {
            encoder->setBufferForWrite(buffers[slot], offsets[slot], static_cast<uint32_t>(slot));
        }
    }
    for (size_t slot = 0; slot < uniformBuffers.size(); ++slot)
    {
        if (uniformBuffers[slot])
        {
            encoder->setBuffer(uniformBuffers[slot], uniformOffsets[slot],
                               static_cast<uint32_t>(slot));
        }
    }
    if (atomicBuffer)
    {
        encoder->setBufferForWrite(atomicBuffer, atomicOffset, 22);
    }
    encoder->setData(driver, mtl::kDriverUniformsBindingIndex);
    if (uniform.size())
    {
        if (uploaded.buffer())
        {
            encoder->setBuffer(uploaded.buffer(), uploaded.offset(),
                               mtl::kDefaultUniformsBindingIndex);
        }
        else
        {
            encoder->setBytes(uniform.data(), uniform.size(), mtl::kDefaultUniformsBindingIndex);
        }
    }
    for (const auto &texture : sampledTextures)
    {
        ANGLE_TRY(texture.texture->bindToComputeShader(glContext, encoder, texture.sampler,
                                                       texture.textureSlot, texture.samplerSlot));
    }
    encoder->setData(imageMetadata, mtl::kComputeImageLayerBuffer);
    for (const auto &image : storageImages)
    {
        const uint32_t aliasSlot = angle::metal::kAliasImageSlot + image.slot;
        const uint32_t aliasVolumeSlot = angle::metal::kAliasVolumeSlot + image.slot;
        const bool aliased = imageAliases[image.slot] != 0;
        const bool canonical = (imageAliases[image.slot] & 255u) == image.slot + 1;
        const bool nativeVolume = image.texture &&
                                  image.unit->texture->getType() == gl::TextureType::_3D;
        const bool volume = image.planar && nativeVolume;
        encoder->setTexture({}, aliasSlot);
        encoder->setTexture({}, aliasVolumeSlot);
        if (aliased)
        {
            encoder->setTexture({}, image.slot);
            if (image.planar)
            {
                encoder->setTexture({}, mtl::kComputeImageVolumeSlot + image.slot);
            }
            if (canonical)
            {
                ASSERT(image.texture);
                ANGLE_TRY(image.texture->bindToComputeAliasedImage(
                    glContext, encoder, nativeVolume ? aliasVolumeSlot : aliasSlot,
                    image.unit->level,
                    GetAliasedReadWriteFormat(context->getDisplay()->getMetalDevice(),
                                              image.unit->format)));
            }
            continue;
        }
        if (image.planar)
        {
            const uint32_t volumeSlot = mtl::kComputeImageVolumeSlot + image.slot;
            // Both handles are rebound for every dispatch, including null units.
            encoder->setTexture({}, volume ? image.slot : volumeSlot);
            if (volume)
            {
                ANGLE_TRY(image.texture->bindToComputeImage(glContext, encoder, volumeSlot,
                                                            image.unit->level, true, 0,
                                                            image.unit->format));
                continue;
            }
        }
        if (!image.texture)
        {
            // Clear the native slot as well as the GL binding. Guarded image
            // helpers define null reads/sizes as zero and discard stores.
            encoder->setTexture({}, image.slot);
            continue;
        }
        ANGLE_TRY(image.texture->bindToComputeImage(glContext, encoder, image.slot,
                                                    image.unit->level, image.unit->layered,
                                                    image.unit->layer, image.unit->format));
    }
    ANGLE_TRY(encodeTextureTable(glContext, gl::ShaderType::Compute, nullptr, encoder));
    ANGLE_TRY(encodeAccelerationStructures(context, gl::ShaderType::Compute, nullptr, encoder));
    *encoderOut = encoder;
    return angle::Result::Continue;
}

ProgramExecutableMtl *ProgramExecutableMtl::getGraphicsStageOwner(gl::ShaderType stage) const
{
    if (!mExecutable->IsPPO())
    {
        return const_cast<ProgramExecutableMtl *>(this);
    }
    const auto &component = mExecutable->getPPOProgramExecutables()[stage];
    return component ? mtl::GetImpl(component.get()) : nullptr;
}

bool ProgramExecutableMtl::needsProvokingVertex(const gl::State &state) const
{
    const auto *vertex = getGraphicsStageOwner(gl::ShaderType::Vertex);
    const uint32_t sources = vertex ? vertex->mFlatAttributeSources : 0;
    if (sources <= 1)
    {
        return sources != 0;
    }

    // Disabled arrays use the current attribute. Instanced inputs are constant
    // across each primitive too. Re-evaluate on every draw, including VAO changes.
    const auto *vao = state.getVertexArray();
    for (size_t location : vao->getEnabledAttributesMask())
    {
        if (location < 30 && (sources & (2u << location)) != 0 &&
            vao->getBindingFromAttribIndex(location).getDivisor() == 0)
        {
            return true;
        }
    }
    return false;
}

angle::Result ProgramExecutableMtl::setupPipelineDraw(const gl::Context *glContext,
                                                      mtl::RenderCommandEncoder *encoder,
                                                      const mtl::RenderPipelineDesc &pipelineDesc,
                                                      bool pipelineDescChanged,
                                                      bool forceTexturesSetting,
                                                      bool uniformBuffersDirty)
{
    auto *context  = mtl::GetImpl(glContext);
    auto *vertex   = getGraphicsStageOwner(gl::ShaderType::Vertex);
    auto *fragment = getGraphicsStageOwner(gl::ShaderType::Fragment);
    if (pipelineDescChanged)
    {
        id<MTLFunction> vertexFunction = nil, fragmentFunction = nil;
        if (vertex)
        {
            ANGLE_TRY(vertex->getSpecializedShader(context, gl::ShaderType::Vertex, pipelineDesc,
                                                   &vertexFunction));
            vertex->mCurrentShaderVariants[gl::ShaderType::Vertex] =
                &vertex->mVertexShaderVariants[pipelineDesc.getArrayDrawEmulation()]
                                              [pipelineDesc.getRasterizationType()];
            vertex->mDefaultUniformBlocksDirty.set(gl::ShaderType::Vertex);
            vertex->mSamplerBindingsDirty.set(gl::ShaderType::Vertex);
        }
        if (fragment)
        {
            ANGLE_TRY(fragment->getSpecializedShader(context, gl::ShaderType::Fragment,
                                                     pipelineDesc, &fragmentFunction));
            const bool multisampled = pipelineDesc.outputDescriptor.getRasterSampleCount() > 1;
            const bool depthWrite = pipelineDesc.outputDescriptor.getDepthAttachmentPixelFormat() !=
                                    MTLPixelFormatInvalid;
            fragment->mCurrentShaderVariants[gl::ShaderType::Fragment] =
                pipelineDesc.rasterizationEnabled()
                    ? &fragment
                           ->mFragmentShaderVariants[PipelineParametersToFragmentShaderVariantIndex(
                               multisampled, depthWrite)]
                    : nullptr;
            fragment->mDefaultUniformBlocksDirty.set(gl::ShaderType::Fragment);
            fragment->mSamplerBindingsDirty.set(gl::ShaderType::Fragment);
        }
        angle::ObjCPtr<id<MTLRenderPipelineState>> pipeline;
        ANGLE_TRY(context->getPipelineCache().getRenderPipeline(
            context, vertexFunction, fragmentFunction, pipelineDesc, &pipeline));
        encoder->setRenderPipelineState(pipeline);
    }
    for (gl::ShaderType stage : {gl::ShaderType::Vertex, gl::ShaderType::Fragment})
    {
        if (auto *owner = getGraphicsStageOwner(stage))
        {
            ANGLE_TRY(owner->encodeGraphicsStorageBuffers(glContext, stage, encoder));
            ANGLE_TRY(owner->encodeTextureTable(glContext, stage, encoder, nullptr));
            ANGLE_TRY(owner->encodeAccelerationStructures(context, stage, encoder, nullptr));
            ANGLE_TRY(owner->commitUniforms(context, encoder, stage));
            ANGLE_TRY(owner->updateTextures(glContext, encoder, forceTexturesSetting, stage));
        }
    }
    if (uniformBuffersDirty || pipelineDescChanged)
    {
        if (vertex && vertex == fragment)
        {
            // The first call consumes/clears the prepared range vector. A program
            // installed in both stages must therefore bind both in one call.
            ANGLE_TRY(vertex->updateUniformBuffers(context, encoder, pipelineDesc));
        }
        else
        {
            for (gl::ShaderType stage : {gl::ShaderType::Vertex, gl::ShaderType::Fragment})
            {
                if (auto *owner = getGraphicsStageOwner(stage))
                {
                    ANGLE_TRY(owner->updateUniformBuffers(context, encoder, pipelineDesc, stage));
                }
            }
        }
    }
    if (pipelineDescChanged && vertex)
    {
        ANGLE_TRY(vertex->updateXfbBuffers(context, encoder, pipelineDesc));
    }
    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::setupDraw(const gl::Context *glContext,
                                              mtl::RenderCommandEncoder *cmdEncoder,
                                              const mtl::RenderPipelineDesc &pipelineDesc,
                                              bool pipelineDescChanged,
                                              bool forceTexturesSetting,
                                              bool uniformBuffersDirty)
{
    if (mExecutable->IsPPO())
    {
        return setupPipelineDraw(glContext, cmdEncoder, pipelineDesc, pipelineDescChanged,
                                 forceTexturesSetting, uniformBuffersDirty);
    }
    ContextMtl *context = mtl::GetImpl(glContext);

    if (pipelineDescChanged)
    {
        id<MTLFunction> vertexShader = nil;
        ANGLE_TRY(
            getSpecializedShader(context, gl::ShaderType::Vertex, pipelineDesc, &vertexShader));

        id<MTLFunction> fragmentShader = nil;
        ANGLE_TRY(
            getSpecializedShader(context, gl::ShaderType::Fragment, pipelineDesc, &fragmentShader));

        angle::ObjCPtr<id<MTLRenderPipelineState>> pipelineState;
        if (meshFunction)
        {
            if (@available(macOS 13.0, iOS 16.0, *))
            {
                if (!meshPipeline || !(meshDesc == pipelineDesc))
                {
                    auto desc = pipelineDesc.createMetalDesc(vertexShader, fragmentShader);
                    auto mesh = angle::adoptObjCPtr([[MTLMeshRenderPipelineDescriptor alloc] init]);
                    mesh.get().objectFunction             = objectFunction.get();
                    mesh.get().meshFunction               = meshFunction.get();
                    mesh.get().fragmentFunction           = fragmentShader;
                    mesh.get().rasterSampleCount          = desc.get().rasterSampleCount;
                    mesh.get().alphaToCoverageEnabled     = desc.get().alphaToCoverageEnabled;
                    mesh.get().alphaToOneEnabled          = desc.get().alphaToOneEnabled;
                    mesh.get().depthAttachmentPixelFormat = desc.get().depthAttachmentPixelFormat;
                    mesh.get().stencilAttachmentPixelFormat =
                        desc.get().stencilAttachmentPixelFormat;
                    for (NSUInteger i = 0; i < 8; ++i)
                    {
                        mesh.get().colorAttachments[i] = desc.get().colorAttachments[i];
                    }
                    NSError *error       = nil;
                    id<MTLDevice> device = context->getDisplay()->getMetalDevice();
                    auto state           = angle::adoptObjCPtr([device
                        newRenderPipelineStateWithMeshDescriptor:mesh.get()
                                                         options:MTLPipelineOptionNone
                                                      reflection:nil
                                                           error:&error]);
                    ANGLE_MTL_CHECK(context, state, error);
                    meshPipeline = std::move(state);
                    meshDesc     = pipelineDesc;
                }
                pipelineState = meshPipeline;
            }
        }
        else
        {
            ANGLE_TRY(context->getPipelineCache().getRenderPipeline(
                context, vertexShader, fragmentShader, pipelineDesc, &pipelineState));
        }

        cmdEncoder->setRenderPipelineState(pipelineState);

        // We need to rebind uniform buffers & textures also
        mDefaultUniformBlocksDirty.set();
        mSamplerBindingsDirty.set();

        // Cache current shader variant references for easier querying.
        mCurrentShaderVariants[gl::ShaderType::Vertex] =
            &mVertexShaderVariants[pipelineDesc.getArrayDrawEmulation()]
                                  [pipelineDesc.getRasterizationType()];

        const bool multisampledRendering = pipelineDesc.outputDescriptor.getRasterSampleCount() > 1;
        const bool allowFragDepthWrite =
            pipelineDesc.outputDescriptor.getDepthAttachmentPixelFormat() != MTLPixelFormatInvalid;
        mCurrentShaderVariants[gl::ShaderType::Fragment] =
            pipelineDesc.rasterizationEnabled()
                ? &mFragmentShaderVariants[PipelineParametersToFragmentShaderVariantIndex(
                      multisampledRendering, allowFragDepthWrite)]
                : nullptr;
    }

    for (gl::ShaderType stage : {gl::ShaderType::Vertex, gl::ShaderType::Fragment})
    {
        if (!meshFunction || stage != gl::ShaderType::Vertex)
            ANGLE_TRY(encodeGraphicsStorageBuffers(glContext, stage, cmdEncoder));
        ANGLE_TRY(encodeTextureTable(glContext, stage, cmdEncoder, nullptr));
        ANGLE_TRY(encodeAccelerationStructures(context, stage, cmdEncoder, nullptr));
        // Image layer metadata and SSBO range sizes share the driver record.
        // Upload both while the record still contains this stage's sizes.
        ANGLE_TRY(commitUniforms(context, cmdEncoder, stage));
        ANGLE_TRY(updateTextures(glContext, cmdEncoder, forceTexturesSetting, stage));
    }

    if (uniformBuffersDirty || pipelineDescChanged)
    {
        ANGLE_TRY(updateUniformBuffers(context, cmdEncoder, pipelineDesc));
    }

    if (pipelineDescChanged)
    {
        ANGLE_TRY(updateXfbBuffers(context, cmdEncoder, pipelineDesc));
    }

    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::getSpecializedShader(
    ContextMtl *context,
    gl::ShaderType shaderType,
    const mtl::RenderPipelineDesc &renderPipelineDesc,
    id<MTLFunction> *shaderOut)
{
    static_assert(YES == 1, "YES should have value of 1");

    mtl::TranslatedShaderInfo *translatedMslInfo = &mMslShaderTranslateInfo[shaderType];
    ProgramShaderObjVariantMtl *shaderVariant;
    angle::ObjCPtr<MTLFunctionConstantValues> funcConstants;

    if (shaderType == gl::ShaderType::Vertex)
    {
        // Cache vertex variants for normal rasterization, emulated or real discard,
        // and transform feedback captured together with rasterization.
        shaderVariant = &mVertexShaderVariants[renderPipelineDesc.getArrayDrawEmulation()]
                                              [renderPipelineDesc.getRasterizationType()];
        if (shaderVariant->metalShader)
        {
            // Already created.
            *shaderOut = shaderVariant->metalShader;
            return angle::Result::Continue;
        }

        const bool xfbOnly = renderPipelineDesc.getRasterizationType() ==
                             mtl::RenderPipelineRasterization::Disabled;
        const bool xfbWithRaster = renderPipelineDesc.getRasterizationType() ==
                                   mtl::RenderPipelineRasterization::EnabledWithTransformFeedback;
        if (xfbOnly || xfbWithRaster)
        {
            ASSERT(!mExecutable->getLinkedTransformFeedbackVaryings().empty());
            translatedMslInfo = xfbOnly ? &mMslXfbOnlyVertexShaderInfo
                                        : &mMslXfbRasterVertexShaderInfo;
            if (!translatedMslInfo->metalLibrary)
            {
                std::map<std::string, std::string> macros = {{"TRANSFORM_FEEDBACK_ENABLED", "1"}};
                if (xfbWithRaster)
                    macros["TRANSFORM_FEEDBACK_WITH_RASTERIZATION"] = "1";
                if (mMslShaderTranslateInfo[gl::ShaderType::Vertex].requiresComputeMemoryFences)
                    macros["ANGLE_METAL_COMPUTE_MEMORY_FENCES"] = "1";
                gl::InfoLog infoLog;
                ANGLE_TRY(CreateMslShaderLib(context, infoLog, translatedMslInfo, macros));
                translatedMslInfo->metalLibrary.get().label = @"TransformFeedback";
            }
        }

        ANGLE_MTL_OBJC_SCOPE
        {
            BOOL emulateDiscard = renderPipelineDesc.getRasterizationType() ==
                                  mtl::RenderPipelineRasterization::EmulatedDiscard;

            NSString *discardEnabledStr =
                [NSString stringWithUTF8String:sh::mtl::kRasterizerDiscardEnabledConstName];

            funcConstants = angle::adoptObjCPtr([[MTLFunctionConstantValues alloc] init]);
            [funcConstants setConstantValue:&emulateDiscard
                                       type:MTLDataTypeBool
                                   withName:discardEnabledStr];
            BOOL emulateArrayDraw = renderPipelineDesc.getArrayDrawEmulation();
            [funcConstants
                setConstantValue:&emulateArrayDraw
                            type:MTLDataTypeBool
                        withName:[NSString
                                     stringWithUTF8String:sh::mtl::kArrayDrawEmulationConstName]];
        }
    }  // if (shaderType == gl::ShaderType::Vertex)
    else if (shaderType == gl::ShaderType::Fragment)
    {
        // For fragment shader, we need to create 4 variants,
        // combining multisampled rendering and depth write enabled states.
        const bool multisampledRendering =
            renderPipelineDesc.outputDescriptor.getRasterSampleCount() > 1;
        const bool allowFragDepthWrite =
            renderPipelineDesc.outputDescriptor.getDepthAttachmentPixelFormat() !=
            MTLPixelFormatInvalid;
        shaderVariant = &mFragmentShaderVariants[PipelineParametersToFragmentShaderVariantIndex(
            multisampledRendering, allowFragDepthWrite)];
        if (shaderVariant->metalShader)
        {
            // Already created.
            *shaderOut = shaderVariant->metalShader;
            return angle::Result::Continue;
        }

        ANGLE_MTL_OBJC_SCOPE
        {
            NSString *multisampledRenderingStr =
                [NSString stringWithUTF8String:sh::mtl::kMultisampledRenderingConstName];

            NSString *depthWriteEnabledStr =
                [NSString stringWithUTF8String:sh::mtl::kDepthWriteEnabledConstName];

            funcConstants = angle::adoptObjCPtr([[MTLFunctionConstantValues alloc] init]);
            [funcConstants setConstantValue:&multisampledRendering
                                       type:MTLDataTypeBool
                                   withName:multisampledRenderingStr];
            [funcConstants setConstantValue:&allowFragDepthWrite
                                       type:MTLDataTypeBool
                                   withName:depthWriteEnabledStr];
        }

    }  // gl::ShaderType::Fragment
    else
    {
        UNREACHABLE();
        return angle::Result::Stop;
    }
    [funcConstants
        setConstantValue:&(context->getDisplay()->getFeatures().allowSamplerCompareGradient.enabled)
                    type:MTLDataTypeBool
                withName:@"ANGLEUseSampleCompareGradient"];
    [funcConstants
        setConstantValue:&(context->getDisplay()->getFeatures().emulateAlphaToCoverage.enabled)
                    type:MTLDataTypeBool
                withName:@"ANGLEEmulateAlphaToCoverage"];
    [funcConstants
        setConstantValue:&(context->getDisplay()->getFeatures().writeHelperSampleMask.enabled)
                    type:MTLDataTypeBool
                withName:@"ANGLEWriteHelperSampleMask"];
    ANGLE_TRY(CreateMslShader(context, translatedMslInfo->metalLibrary, SHADER_ENTRY_NAME,
                              funcConstants.get(), &shaderVariant->metalShader));

    // Store reference to the translated source for easily querying mapped bindings later.
    shaderVariant->translatedSrcInfo = translatedMslInfo;

    // Initialize argument buffer encoder if required
    if (translatedMslInfo->hasUBOArgumentBuffer)
    {
        InitArgumentBufferEncoder(context, shaderVariant->metalShader,
                                  mtl::kUBOArgumentBufferBindingIndex,
                                  &shaderVariant->uboArgBufferEncoder);
    }

    *shaderOut = shaderVariant->metalShader;

    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::commitUniforms(ContextMtl *context,
                                                   mtl::RenderCommandEncoder *cmdEncoder,
                                                   gl::ShaderType selectedStage)
{
    for (gl::ShaderType shaderType : mExecutable->getLinkedShaderStages())
    {
        if (selectedStage != gl::ShaderType::InvalidEnum && selectedStage != shaderType)
        {
            continue;
        }
        if (!mDefaultUniformBlocksDirty[shaderType] || !mCurrentShaderVariants[shaderType])
        {
            continue;
        }
        DefaultUniformBlockMtl &uniformBlock = mDefaultUniformBlocks[shaderType];

        if (!uniformBlock.uniformData.size())
        {
            continue;
        }

        // If we exceed the default inline max size, try to allocate a buffer
        bool needsCommitUniform = true;
        if (needsCommitUniform && uniformBlock.uniformData.size() <= mtl::kInlineConstDataMaxSize)
        {
            ASSERT(uniformBlock.uniformData.size() <= mtl::kInlineConstDataMaxSize);
            cmdEncoder->setBytes(shaderType, uniformBlock.uniformData.data(),
                                 uniformBlock.uniformData.size(),
                                 mtl::kDefaultUniformsBindingIndex);
        }
        else if (needsCommitUniform)
        {
            mtl::BufferPool *bufferPool = getBufferPool(context, shaderType);
            bufferPool->releaseInFlightBuffers(context);

            ASSERT(uniformBlock.uniformData.size() <= mtl::kDefaultUniformsMaxSize);
            mtl::BufferSlice uniformBuffer;
            angle::Span<uint8_t> mapped;
            ANGLE_TRY(bufferPool->allocateAndMap(context, uniformBlock.uniformData.size(), &mapped,
                                                 &uniformBuffer));
            angle::SpanMemcpy(mapped, uniformBlock.uniformData.span());
            ANGLE_TRY(bufferPool->commit(context));
            cmdEncoder->setBuffer(shaderType, uniformBuffer.buffer(), uniformBuffer.offset(),
                                  mtl::kDefaultUniformsBindingIndex);
        }

        mDefaultUniformBlocksDirty.reset(shaderType);
    }
    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::updateTextures(const gl::Context *glContext,
                                                   mtl::RenderCommandEncoder *cmdEncoder,
                                                   bool forceUpdate,
                                                   gl::ShaderType selectedStage)
{
    ContextMtl *contextMtl                          = mtl::GetImpl(glContext);
    const auto &glState                             = glContext->getState();
    const gl::ActiveTexturesCache &completeTextures = glState.getActiveTexturesCache();

    for (gl::ShaderType shaderType : mExecutable->getLinkedShaderStages())
    {
        if (selectedStage != gl::ShaderType::InvalidEnum && selectedStage != shaderType)
        {
            continue;
        }
        if (!mCurrentShaderVariants[shaderType])
        {
            continue;
        }

        const mtl::TranslatedShaderInfo &shaderInfo =
            mCurrentShaderVariants[shaderType]->translatedSrcInfo
                ? *mCurrentShaderVariants[shaderType]->translatedSrcInfo
                : mMslShaderTranslateInfo[shaderType];

        std::array<uint32_t, 4> imageAliases = {};
        ANGLE_TRY(CollectImageAliases(glContext, *mExecutable, shaderInfo, &imageAliases));

        if (mSamplerBindingsDirty[shaderType] || forceUpdate)
        {
            for (uint32_t textureIndex = 0; textureIndex < mExecutable->getSamplerBindings().size();
                 ++textureIndex)
            {
                const gl::SamplerBinding &samplerBinding =
                    mExecutable->getSamplerBindings()[textureIndex];
                const mtl::SamplerBinding &mslBinding = shaderInfo.actualSamplerBindings[textureIndex];
                if (mslBinding.samplerBinding >= mtl::kMaxShaderSamplers ||
                    mslBinding.textureBinding >= mtl::kMaxComputeTextures)
                {
                    // No binding assigned
                    continue;
                }

                gl::TextureType textureType = samplerBinding.textureType;

                for (uint32_t arrayElement = 0; arrayElement < samplerBinding.textureUnitsCount;
                     ++arrayElement)
                {
                    GLuint textureUnit = samplerBinding.getTextureUnit(
                        mExecutable->getSamplerBoundTextureUnits(), arrayElement);
                    gl::Texture *texture = completeTextures[textureUnit];
                    gl::Sampler *sampler = contextMtl->getState().getSampler(textureUnit);
                    uint32_t textureSlot = mslBinding.textureBinding + arrayElement;
                    uint32_t samplerSlot = mslBinding.samplerBinding + arrayElement;
                    if (!texture)
                    {
                        ANGLE_TRY(contextMtl->getIncompleteTexture(glContext, textureType,
                                                                   samplerBinding.format, &texture));
                    }
                    TextureMtl *textureMtl = mtl::GetImpl(texture);
                    if (meshFunction && shaderType == gl::ShaderType::Vertex)
                    {
                        const auto index =
                            mExecutable->getUniformIndexFromSamplerIndex(textureIndex);
                        const auto &name   = mExecutable->getUniformNameByIndex(index);
                        const auto binding = meshSamplers.find(name);
                        ANGLE_CHECK(contextMtl, binding != meshSamplers.end(),
                                    "Missing mesh texture binding", GL_INVALID_OPERATION);
                        using Target = mtl::RenderCommandEncoder::MeshBinding;
                        cmdEncoder->setMeshBinding(
                            name.compare(0, 9, "ngeMeshT_") == 0 ? Target::Object : Target::Mesh);
                        const auto result = textureMtl->bindToShader(
                            glContext, cmdEncoder, shaderType, sampler,
                            binding->second.textureBinding, binding->second.samplerBinding);
                        cmdEncoder->setMeshBinding(Target::None);
                        ANGLE_TRY(result);
                    }
                    else
                    {
                        ANGLE_TRY(textureMtl->bindToShader(glContext, cmdEncoder, shaderType,
                                                           sampler, textureSlot, samplerSlot));
                    }
                }  // for array elements
            }  // for sampler bindings
        }

        std::array<uint32_t, 4> imageLayers = {};
        bool hasWrappedImages = false;
        const auto &imageBindings = mExecutable->getImageBindings();
        const bool stageUsesWrappedImages = std::any_of(
            shaderInfo.actualComputeImageBindings.begin(),
            shaderInfo.actualComputeImageBindings.end(),
            [](uint32_t slot) {
                return (slot & ~angle::metal::kImageBindingFlags) < mtl::kMaxComputeTextures;
            });
        for (size_t imageIndex = 0; imageIndex < imageBindings.size(); ++imageIndex)
        {
            const gl::ImageBinding &imageBinding = imageBindings[imageIndex];
            const uint32_t slot = imageIndex < shaderInfo.actualComputeImageBindings.size()
                                      ? shaderInfo.actualComputeImageBindings[imageIndex] &
                                            ~angle::metal::kImageBindingFlags
                                      : mtl::kMaxComputeTextures;
            if (slot < mtl::kMaxComputeTextures)
            {
                hasWrappedImages = true;
                for (size_t element = 0; element < imageBinding.boundImageUnits.size(); ++element)
                {
                    const uint32_t imageSlot = slot + static_cast<uint32_t>(element);
                    ASSERT(imageSlot < imageLayers.size());
                    const gl::ImageUnit &unit =
                        glState.getImageUnit(imageBinding.boundImageUnits[element]);
                    imageLayers[imageSlot] = unit.texture.get() &&
                            unit.texture->getType() == gl::TextureType::_2D
                        ? 0 : static_cast<uint32_t>(unit.layer);
                    TextureMtl *texture = unit.texture.get() ? mtl::GetImpl(unit.texture.get()) : nullptr;
                    const bool planar = imageBinding.textureType == gl::TextureType::_2D;
                    const uint32_t aliasSlot = angle::metal::kAliasImageSlot + imageSlot;
                    const uint32_t aliasVolumeSlot =
                        angle::metal::kAliasVolumeSlot + imageSlot;
                    const bool aliased = imageAliases[imageSlot] != 0;
                    const bool canonical = (imageAliases[imageSlot] & 255u) == imageSlot + 1;
                    const bool nativeVolume = texture &&
                                              unit.texture->getType() == gl::TextureType::_3D;
                    const bool volume = planar && nativeVolume;
                    // Clear both modes on every draw. A rebinding may turn an
                    // independent image into an alias, or the reverse.
                    cmdEncoder->setTexture(shaderType, {}, aliasSlot);
                    cmdEncoder->setTexture(shaderType, {}, aliasVolumeSlot);
                    if (aliased)
                    {
                        cmdEncoder->setTexture(shaderType, {}, imageSlot);
                        if (planar)
                        {
                            cmdEncoder->setTexture(shaderType, {},
                                                   mtl::kComputeImageVolumeSlot + imageSlot);
                        }
                        if (canonical)
                        {
                            ASSERT(texture);
                            ANGLE_TRY(texture->bindToGraphicsAliasedImage(
                                glContext, cmdEncoder, shaderType,
                                nativeVolume ? aliasVolumeSlot : aliasSlot, unit.level,
                                GetAliasedReadWriteFormat(
                                    contextMtl->getDisplay()->getMetalDevice(), unit.format)));
                        }
                        continue;
                    }
                    if (planar)
                    {
                        const uint32_t volumeSlot = mtl::kComputeImageVolumeSlot + imageSlot;
                        cmdEncoder->setTexture(shaderType, {}, volume ? imageSlot : volumeSlot);
                        if (volume)
                        {
                            ANGLE_TRY(texture->bindToGraphicsImage(glContext, cmdEncoder, shaderType,
                                volumeSlot, unit.level, true, 0, unit.format));
                            continue;
                        }
                    }
                    if (!texture)
                    {
                        cmdEncoder->setTexture(shaderType, {}, imageSlot);
                        continue;
                    }
                    ANGLE_TRY(texture->bindToGraphicsImage(glContext, cmdEncoder, shaderType,
                        imageSlot, unit.level, unit.layered, unit.layer, unit.format));
                }
                continue;
            }
            if (stageUsesWrappedImages)
            {
                continue;  // This image uniform belongs to another shader stage.
            }
            if (imageBinding.boundImageUnits.size() != 1)
            {
                UNIMPLEMENTED();
                continue;
            }

            int glslImageBinding    = imageBinding.boundImageUnits[0];
            int mtlRWTextureBinding = shaderInfo.actualImageBindings[glslImageBinding];
            ASSERT(mtlRWTextureBinding < static_cast<int>(mtl::kMaxShaderImages));
            if (mtlRWTextureBinding < 0)
            {
                continue;  // The program does not have an image bound at this unit.
            }

            const gl::ImageUnit &imageUnit = glState.getImageUnit(glslImageBinding);
            if (!imageUnit.texture.get())
            {
                cmdEncoder->setTexture(shaderType, {}, static_cast<uint32_t>(mtlRWTextureBinding));
                continue;
            }
            TextureMtl *textureMtl         = mtl::GetImpl(imageUnit.texture.get());
            if (imageUnit.layered)
            {
                UNIMPLEMENTED();
                continue;
            }
            ANGLE_TRY(textureMtl->bindToShaderImage(
                glContext, cmdEncoder, shaderType, static_cast<uint32_t>(mtlRWTextureBinding),
                imageUnit.level, imageUnit.layer, imageUnit.format));
        }
        if (hasWrappedImages)
        {
            contextMtl->setGraphicsImageLayers(shaderType, imageLayers, imageAliases, cmdEncoder);
        }
    }  // for shader types

    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::updateUniformBuffers(
    ContextMtl *context,
    mtl::RenderCommandEncoder *cmdEncoder,
    const mtl::RenderPipelineDesc &pipelineDesc,
    gl::ShaderType selectedStage)
{
    const std::vector<gl::InterfaceBlock> &blocks = mExecutable->getUniformBlocks();
    if (blocks.empty())
    {
        return angle::Result::Continue;
    }

    // This array is only used inside this function and its callees.
    ScopedAutoClearVector<uint32_t> scopeArrayClear(&mArgumentBufferRenderStageUsages);
    ScopedAutoClearVector<mtl::BufferSlice> scopeArrayClear2(&mLegalizedOffsetedUniformBuffers);
    mArgumentBufferRenderStageUsages.resize(blocks.size());
    ASSERT(mLegalizedOffsetedUniformBuffers.size() == blocks.size());

    const gl::State &glState = context->getState();

    for (gl::ShaderType shaderType : mExecutable->getLinkedShaderStages())
    {
        if (selectedStage != gl::ShaderType::InvalidEnum && selectedStage != shaderType)
        {
            continue;
        }
        if (!mCurrentShaderVariants[shaderType])
        {
            continue;
        }

        if (mCurrentShaderVariants[shaderType]->translatedSrcInfo->hasUBOArgumentBuffer)
        {
            ANGLE_TRY(encodeUniformBuffersInfoArgumentBuffer(context, cmdEncoder, shaderType));
        }
        else
        {
            ANGLE_TRY(bindUniformBuffersToDiscreteSlots(context, cmdEncoder, shaderType));
        }
    }  // for shader types

    // After encode the uniform buffers into an argument buffer, we need to tell Metal that
    // the buffers are being used by what shader stages.
    for (uint32_t bufferIndex = 0; bufferIndex < blocks.size(); ++bufferIndex)
    {
        const GLuint binding = mExecutable->getUniformBlockBinding(bufferIndex);
        const gl::OffsetBindingPointer<gl::Buffer> &bufferBinding =
            glState.getIndexedUniformBuffer(binding);
        if (bufferBinding.get() == nullptr)
        {
            continue;
        }

        // Remove any other stages other than vertex and fragment.
        uint32_t stages = mArgumentBufferRenderStageUsages[bufferIndex] &
                          (MTLRenderStageVertex | MTLRenderStageFragment);

        if (stages == 0)
        {
            continue;
        }

        cmdEncoder->useResource(mLegalizedOffsetedUniformBuffers[bufferIndex].buffer(),
                                MTLResourceUsageRead, static_cast<MTLRenderStages>(stages));
    }

    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::prepareUniformBuffers(ContextMtl *context,
                                                          gl::ShaderType selectedStage)
{
    if (mExecutable->IsPPO())
    {
        auto *vertex   = getGraphicsStageOwner(gl::ShaderType::Vertex);
        auto *fragment = getGraphicsStageOwner(gl::ShaderType::Fragment);
        if (vertex && vertex == fragment)
        {
            return vertex->prepareUniformBuffers(context);
        }
        for (gl::ShaderType stage : {gl::ShaderType::Vertex, gl::ShaderType::Fragment})
        {
            if (auto *owner = getGraphicsStageOwner(stage))
            {
                ANGLE_TRY(owner->prepareUniformBuffers(context, stage));
            }
        }
        return angle::Result::Continue;
    }
    const gl::State &glState                      = context->getState();
    const std::vector<gl::InterfaceBlock> &blocks = mExecutable->getUniformBlocks();

    mLegalizedOffsetedUniformBuffers.clear();
    mLegalizedOffsetedUniformBuffers.resize(blocks.size());

    for (uint32_t bufferIndex = 0; bufferIndex < blocks.size(); ++bufferIndex)
    {
        const gl::InterfaceBlock &block = blocks[bufferIndex];
        if (selectedStage != gl::ShaderType::InvalidEnum && !block.isActive(selectedStage))
        {
            continue;
        }
        const GLuint binding            = mExecutable->getUniformBlockBinding(bufferIndex);
        const gl::OffsetBindingPointer<gl::Buffer> &bufferBinding =
            glState.getIndexedUniformBuffer(binding);

        if (bufferBinding.get() == nullptr)
        {
            continue;
        }

        BufferMtl *bufferMtl = mtl::GetImpl(bufferBinding.get());
        size_t srcOffset     = std::min<size_t>(bufferBinding.getOffset(), bufferMtl->size());
        ASSERT(mUniformBlockConversions.find(block.name) != mUniformBlockConversions.end());
        const UBOConversionInfo &conversionInfo = mUniformBlockConversions.at(block.name);

        size_t spaceAvailable  = bufferMtl->size() - srcOffset;
        bool haveSpaceInBuffer = conversionInfo.metalSize() <= spaceAvailable;
        if (conversionInfo.needsConversion() || !haveSpaceInBuffer)
        {

            UniformConversionBufferMtl *conversion =
                (UniformConversionBufferMtl *)bufferMtl->getUniformConversionBuffer(
                    context, mProgramSerialId.getValue(),
                    std::pair<size_t, size_t>(bufferIndex, srcOffset), conversionInfo.stdSize());
            // Has the content of the buffer has changed since last conversion?
            if (conversion->dirty)
            {
                const size_t initialOffset = conversion->initialSrcOffset();
                mtl::BufferSlice converted;
                ANGLE_TRY(convertUniformBufferData(context, conversionInfo, &conversion->bufferPool,
                                                   bufferMtl->getCurrentBuffer(), initialOffset,
                                                   bufferMtl->size() - initialOffset, &converted));
                conversion->buffer = std::move(converted);
                conversion->dirty = false;
            }
            // Calculate offset in new block.
            size_t dstOffsetSource = srcOffset - conversion->initialSrcOffset();
            ASSERT(dstOffsetSource % conversionInfo.stdSize() == 0);
            unsigned int numBlocksToOffset =
                (unsigned int)(dstOffsetSource / conversionInfo.stdSize());
            size_t bytesToOffset = numBlocksToOffset * conversionInfo.metalSize();

            mLegalizedOffsetedUniformBuffers[bufferIndex] =
                conversion->buffer.subslice(bytesToOffset);
            // Ensure that the converted info can fit in the buffer.
            ASSERT(bytesToOffset + conversionInfo.metalSize() <= conversion->buffer.size());
        }
        else
        {
            mtl::BufferRef buf   = bufferMtl->getCurrentBuffer();
            size_t bindingOffset = bufferBinding.getOffset();
            mLegalizedOffsetedUniformBuffers[bufferIndex] =
                mtl::BufferSlice(buf).subslice(bindingOffset);
        }
    }
    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::bindUniformBuffersToDiscreteSlots(
    ContextMtl *context,
    mtl::RenderCommandEncoder *cmdEncoder,
    gl::ShaderType shaderType)
{
    const gl::State &glState                      = context->getState();
    const std::vector<gl::InterfaceBlock> &blocks = mExecutable->getUniformBlocks();
    const mtl::TranslatedShaderInfo &shaderInfo =
        *mCurrentShaderVariants[shaderType]->translatedSrcInfo;

    for (uint32_t bufferIndex = 0; bufferIndex < blocks.size(); ++bufferIndex)
    {
        const gl::InterfaceBlock &block = blocks[bufferIndex];
        const GLuint binding            = mExecutable->getUniformBlockBinding(bufferIndex);
        const gl::OffsetBindingPointer<gl::Buffer> &bufferBinding =
            glState.getIndexedUniformBuffer(binding);

        if (bufferBinding.get() == nullptr || !block.activeShaders().test(shaderType))
        {
            continue;
        }

        uint32_t actualBufferIdx = shaderInfo.actualUBOBindings[bufferIndex];

        if (actualBufferIdx >= mtl::kMaxShaderBuffers)
        {
            continue;
        }

        mtl::BufferRef mtlBuffer = mLegalizedOffsetedUniformBuffers[bufferIndex].buffer();
        size_t offset            = mLegalizedOffsetedUniformBuffers[bufferIndex].offset();
        cmdEncoder->setBuffer(shaderType, mtlBuffer, offset, actualBufferIdx);
    }
    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::encodeUniformBuffersInfoArgumentBuffer(
    ContextMtl *context,
    mtl::RenderCommandEncoder *cmdEncoder,
    gl::ShaderType shaderType)
{
    const gl::State &glState                      = context->getState();
    const std::vector<gl::InterfaceBlock> &blocks = mExecutable->getUniformBlocks();

    ASSERT(mCurrentShaderVariants[shaderType]->translatedSrcInfo);
    const mtl::TranslatedShaderInfo &shaderInfo =
        *mCurrentShaderVariants[shaderType]->translatedSrcInfo;

    // Encode all uniform buffers into an argument buffer.
    ProgramArgumentBufferEncoderMtl &bufferEncoder =
        mCurrentShaderVariants[shaderType]->uboArgBufferEncoder;

    mtl::BufferSlice argumentBuffer;
    bufferEncoder.bufferPool.releaseInFlightBuffers(context);
    ANGLE_TRY(bufferEncoder.bufferPool.allocate(
        context, bufferEncoder.metalArgBufferEncoder.get().encodedLength, &argumentBuffer));

    // MTLArgumentEncoder is modifying the buffer indirectly on CPU. We need to call map()
    // so that the buffer's data changes could be flushed to the GPU side later.
    ANGLE_UNUSED_VARIABLE(argumentBuffer.buffer()->mapNoSync(context));

    [bufferEncoder.metalArgBufferEncoder setArgumentBuffer:argumentBuffer.buffer()->get()
                                                    offset:argumentBuffer.offset()];

    constexpr gl::ShaderMap<MTLRenderStages> kShaderStageMap = {
        {gl::ShaderType::Vertex, MTLRenderStageVertex},
        {gl::ShaderType::Fragment, MTLRenderStageFragment},
    };

    auto mtlRenderStage = kShaderStageMap[shaderType];

    for (uint32_t bufferIndex = 0; bufferIndex < blocks.size(); ++bufferIndex)
    {
        const gl::InterfaceBlock &block = blocks[bufferIndex];
        const GLuint binding            = mExecutable->getUniformBlockBinding(bufferIndex);
        const gl::OffsetBindingPointer<gl::Buffer> &bufferBinding =
            glState.getIndexedUniformBuffer(binding);

        if (bufferBinding.get() == nullptr || !block.activeShaders().test(shaderType))
        {
            continue;
        }

        mArgumentBufferRenderStageUsages[bufferIndex] |= mtlRenderStage;

        uint32_t actualBufferIdx = shaderInfo.actualUBOBindings[bufferIndex];
        if (actualBufferIdx >= mtl::kMaxShaderBuffers)
        {
            continue;
        }

        mtl::BufferRef mtlBuffer = mLegalizedOffsetedUniformBuffers[bufferIndex].buffer();
        size_t offset            = mLegalizedOffsetedUniformBuffers[bufferIndex].offset();
        [bufferEncoder.metalArgBufferEncoder setBuffer:mtlBuffer->get()
                                                offset:offset
                                               atIndex:actualBufferIdx];
    }

    // Flush changes made by MTLArgumentEncoder to GPU.
    argumentBuffer.buffer()->unmapAndFlushSubset(
        context, argumentBuffer.offset(), bufferEncoder.metalArgBufferEncoder.get().encodedLength);

    cmdEncoder->setBuffer(shaderType, argumentBuffer.buffer(), argumentBuffer.offset(),
                          mtl::kUBOArgumentBufferBindingIndex);
    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::encodeGraphicsStorageBuffers(
    const gl::Context *glContext, gl::ShaderType stage, mtl::RenderCommandEncoder *encoder)
{
    auto *context = mtl::GetImpl(glContext);
    if (!mCurrentShaderVariants[stage])
    {
        return angle::Result::Continue;
    }
    const auto &info = mMslShaderTranslateInfo[stage];
    const auto &blocks = mExecutable->getShaderStorageBlocks();
    std::array<mtl::StorageBufferSize, mtl::kGraphicsStorageSizeSlots> sizes = {};
    bool active = false;
    for (size_t block = 0; block < blocks.size(); ++block)
    {
        if (block >= info.actualSSBOBindings.size())
        {
            continue;
        }
        const uint32_t slot = info.actualSSBOBindings[block];
        if (slot < mtl::kGraphicsStorageBufferBindingStart ||
            slot >= mtl::kGraphicsStorageBufferBindingStart + mtl::kMaxGraphicsStorageBuffers)
        {
            continue;
        }
        const auto &binding = glContext->getState().getIndexedShaderStorageBuffer(
            mExecutable->getShaderStorageBlockBinding(block));
        ANGLE_CHECK(context, binding.get(), "Missing shader storage buffer", GL_INVALID_OPERATION);
        auto *buffer = mtl::GetImpl(binding.get());
        encoder->setBufferForWrite(stage, buffer->getCurrentBuffer(),
                                   static_cast<size_t>(binding.getOffset()), slot);
        sizes[slot] = mtl::EncodeStorageBufferSize(gl::GetBoundBufferAvailableSize(binding));
        active = true;
    }
    if (active)
    {
        context->setGraphicsStorageBufferSizes(stage, sizes, encoder);
    }
    for (const auto &counter : mExecutable->getAtomicCounterBuffers())
    {
        if (!counter.isActive(stage))
        {
            continue;
        }
        const auto &binding = glContext->getState().getIndexedAtomicCounterBuffer(
            counter.pod.inShaderBinding);
        ANGLE_CHECK(context, binding.get(), "Missing graphics atomic counter buffer",
                    GL_INVALID_OPERATION);
        encoder->setBufferForWrite(stage, mtl::GetImpl(binding.get())->getCurrentBuffer(),
                                   static_cast<size_t>(binding.getOffset()),
                                   angle::metal::kGraphicsStorageEndBinding);
    }
    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::encodeTextureTable(
    const gl::Context *glContext, gl::ShaderType stage, mtl::RenderCommandEncoder *render,
    mtl::ComputeCommandEncoder *compute)
{
    if (stage == gl::ShaderType::Vertex || (!compute && !mCurrentShaderVariants[stage]))
        return angle::Result::Continue;
    if (!mMslShaderTranslateInfo[stage].hasTextureTable)
        return angle::Result::Continue;

    ContextMtl *context = mtl::GetImpl(glContext);
    ANGLE_CHECK(context, glContext->getExtensions().bindlessTextureNGE,
                "Bindless textures unavailable", GL_INVALID_OPERATION);
    const auto &table = glContext->getTextureTable();
    auto &cache = context->getTextureTableCache();
    const uint32_t slot = compute ? angle::bindless::kComputeBuffer : angle::bindless::kFragmentBuffer;
    if (cache.revision != table.revision)
    {
        ANGLE_TRY(glContext->syncTextureTable());
        id<MTLFunction> function = compute ? mComputeFunction.get()
                                          : mCurrentShaderVariants[stage]->metalShader.get();
        auto encoder = angle::adoptObjCPtr([function newArgumentEncoderWithBufferIndex:slot]);
        ANGLE_CHECK(context, encoder, "Missing texture table encoder", GL_INVALID_OPERATION);
        // Never patch a buffer visible to an earlier draw or command buffer.
        mtl::BufferRef arguments;
        const size_t bytes = encoder.get().encodedLength;
        ANGLE_TRY(mtl::Buffer::MakeBuffer(context, bytes, &arguments));
        auto mapped = arguments->mapNoSync(context);
        std::fill(mapped.begin(), mapped.end(), 0);
        [encoder setArgumentBuffer:arguments->get() offset:0];
        std::vector<mtl::TextureRef> resources;
        resources.reserve(table.entries.size());
        for (const auto &item : table.entries)
        {
            gl::Texture *object = item.second.texture.get();
            if (!object->isSamplerComplete(glContext, nullptr))
                continue;
            mtl::TextureRef texture;
            id<MTLSamplerState> sampler = nil;
            ANGLE_TRY(mtl::GetImpl(object)->getTableEntry(glContext, &texture, &sampler));
            ANGLE_CHECK(context, texture && sampler, "Missing texture table resource",
                        GL_INVALID_OPERATION);
            [encoder setTexture:texture->get() atIndex:item.first];
            [encoder setSamplerState:sampler atIndex:angle::bindless::kCount + item.first];
            resources.push_back(std::move(texture));
        }
        arguments->unmapAndFlushSubset(context, 0, bytes);
        cache.arguments = std::move(arguments);
        cache.resources = std::move(resources);
        cache.revision = table.revision;
    }
    for (const auto &texture : cache.resources)
    {
        if (compute)
            compute->useResource(texture, MTLResourceUsageRead);
        else
            render->useResource(texture, MTLResourceUsageRead, MTLRenderStageFragment);
    }
    if (compute)
        compute->setBuffer(cache.arguments, 0, slot);
    else
        render->setBuffer(stage, cache.arguments, 0, slot);
    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::encodeAccelerationStructures(
    ContextMtl *context, gl::ShaderType stage, mtl::RenderCommandEncoder *render,
    mtl::ComputeCommandEncoder *compute)
{
    bool active = false;
    for (const auto &uniform : mExecutable->getUniforms())
        active |= uniform.isAccelerationStructure() && uniform.isActive(stage);
    if (!active)
        return angle::Result::Continue;
    auto *variant = mCurrentShaderVariants[stage];
    if (!compute && !variant)
        return angle::Result::Continue;
    auto &encoder = compute ? mComputeAccelerationStructureEncoder : variant->accelerationStructureEncoder;
    if (!encoder.metalArgBufferEncoder)
        InitArgumentBufferEncoder(context, compute ? mComputeFunction.get() : variant->metalShader.get(),
                                   angle::metal::kRayQueryArgumentBufferBinding, &encoder);
    ANGLE_CHECK(context, encoder.metalArgBufferEncoder, "Missing acceleration structure argument encoder",
                GL_INVALID_OPERATION);
    mtl::BufferSlice arguments;
    encoder.bufferPool.releaseInFlightBuffers(context);
    const size_t bytes = encoder.metalArgBufferEncoder.get().encodedLength;
    ANGLE_TRY(encoder.bufferPool.allocate(context, bytes, &arguments));
    ANGLE_UNUSED_VARIABLE(arguments.buffer()->mapNoSync(context));
    [encoder.metalArgBufferEncoder setArgumentBuffer:arguments.buffer()->get() offset:arguments.offset()];
    for (const auto &uniform : mExecutable->getUniforms())
    {
        if (!uniform.isAccelerationStructure() || !uniform.isActive(stage))
            continue;
        for (uint32_t element = 0; element < uniform.getBasicTypeElementCount(); ++element)
        {
            auto *structure = context->getState().getAccelerationStructureBinding(uniform.getBinding() + uniform.getOuterArrayOffset() + element);
            ANGLE_CHECK(context, structure && structure->isBuilt() &&
                        structure->getKind() == gl::AccelerationStructure::Kind::Top,
                        "Missing built top-level acceleration structure", GL_INVALID_OPERATION);
            auto *native = static_cast<AccelerationStructureMtl *>(structure->getImplementation());
            const uint32_t binding = uniform.getBinding() + uniform.getOuterArrayOffset() + element;
            if (context->getDisplay()->supportsNativeNGERayQuery())
            {
                const auto &generation = native->getGeneration();
                ANGLE_CHECK(context, generation, "Missing acceleration structure generation", GL_INVALID_OPERATION);
                [encoder.metalArgBufferEncoder setAccelerationStructure:generation->get() atIndex:binding];
                native->useForRead(render, compute, stage);
            }
            else
            {
                const auto &candidate = native->getStagedSoftwareTop();
                ANGLE_CHECK(context, candidate, "Missing software acceleration structure candidate", GL_INVALID_OPERATION);
                ANGLE_TRY(candidate->encodeArgumentBuffer(context, stage, render, compute,
                                                          encoder.metalArgBufferEncoder.get(), binding));
            }
        }
    }
    arguments.buffer()->unmapAndFlushSubset(context, arguments.offset(), bytes);
    if (compute)
        compute->setBuffer(arguments.buffer(), arguments.offset(),
                           angle::metal::kRayQueryArgumentBufferBinding);
    else
        render->setBuffer(stage, arguments.buffer(), arguments.offset(),
                          angle::metal::kRayQueryArgumentBufferBinding);
    return angle::Result::Continue;
}

angle::Result ProgramExecutableMtl::updateXfbBuffers(ContextMtl *context,
                                                     mtl::RenderCommandEncoder *cmdEncoder,
                                                     const mtl::RenderPipelineDesc &pipelineDesc)
{
    const gl::State &glState                 = context->getState();
    gl::TransformFeedback *transformFeedback = glState.getCurrentTransformFeedback();

    const bool writesXfb = !pipelineDesc.rasterizationEnabled() ||
        pipelineDesc.getRasterizationType() ==
            mtl::RenderPipelineRasterization::EnabledWithTransformFeedback;
    if (!writesXfb || !glState.isTransformFeedbackActiveUnpaused() ||
        ANGLE_UNLIKELY(!transformFeedback))
    {
        return angle::Result::Continue;
    }

    size_t xfbBufferCount = glState.getProgramExecutable()->getTransformFeedbackBufferCount();

    ASSERT(xfbBufferCount > 0);
    ASSERT(mExecutable->getTransformFeedbackBufferMode() != GL_INTERLEAVED_ATTRIBS ||
           xfbBufferCount == 1);

    for (size_t bufferIndex = 0; bufferIndex < xfbBufferCount; ++bufferIndex)
    {
        uint32_t actualBufferIdx = mMslXfbOnlyVertexShaderInfo.actualXFBBindings[bufferIndex];

        if (actualBufferIdx >= mtl::kMaxShaderBuffers)
        {
            continue;
        }

        const gl::OffsetBindingPointer<gl::Buffer> &bufferBinding =
            transformFeedback->getIndexedBuffer(bufferIndex);
        gl::Buffer *buffer = bufferBinding.get();
        ASSERT((bufferBinding.getOffset() % 4) == 0);
        ASSERT(buffer != nullptr);

        BufferMtl *bufferMtl = mtl::GetImpl(buffer);

        // Use offset=0, actual offset will be set in Driver Uniform inside ContextMtl.
        cmdEncoder->setBufferForWrite(gl::ShaderType::Vertex, bufferMtl->getCurrentBuffer(), 0,
                                      actualBufferIdx);
    }

    return angle::Result::Continue;
}

template <typename T>
void ProgramExecutableMtl::setUniformImpl(GLint location,
                                          GLsizei count,
                                          const T *v,
                                          GLenum entryPointType)
{
    const std::vector<gl::VariableLocation> &uniformLocations = mExecutable->getUniformLocations();
    const gl::VariableLocation &locationInfo                  = uniformLocations[location];

    const std::vector<gl::LinkedUniform> &linkedUniforms = mExecutable->getUniforms();
    const gl::LinkedUniform &linkedUniform               = linkedUniforms[locationInfo.index];

    if (linkedUniform.isSampler())
    {
        // Sampler binding has changed.
        mSamplerBindingsDirty.set();
        return;
    }

    if (linkedUniform.getType() == entryPointType)
    {
        for (gl::ShaderType shaderType : mExecutable->getLinkedShaderStages())
        {
            DefaultUniformBlockMtl &uniformBlock  = mDefaultUniformBlocks[shaderType];
            const sh::BlockMemberInfo &layoutInfo = uniformBlock.uniformLayout[location];

            // Assume an offset of -1 means the block is unused.
            if (layoutInfo.offset == -1)
            {
                continue;
            }

            const GLint componentCount    = (GLint)linkedUniform.getElementComponents();
            const GLint baseComponentSize = (GLint)mtl::GetMetalSizeForGLType(
                gl::VariableComponentType(linkedUniform.getType()));
            UpdateDefaultUniformBlockWithElementSize(count, locationInfo.arrayIndex, componentCount,
                                                     v, baseComponentSize, layoutInfo,
                                                     &uniformBlock.uniformData);
            mDefaultUniformBlocksDirty.set(shaderType);
        }
    }
    else
    {
        for (gl::ShaderType shaderType : mExecutable->getLinkedShaderStages())
        {
            DefaultUniformBlockMtl &uniformBlock  = mDefaultUniformBlocks[shaderType];
            const sh::BlockMemberInfo &layoutInfo = uniformBlock.uniformLayout[location];

            // Assume an offset of -1 means the block is unused.
            if (layoutInfo.offset == -1)
            {
                continue;
            }

            const GLint componentCount = linkedUniform.getElementComponents();

            ASSERT(linkedUniform.getType() == gl::VariableBoolVectorType(entryPointType));

            GLint initialArrayOffset =
                locationInfo.arrayIndex * layoutInfo.arrayStride + layoutInfo.offset;
            for (GLint i = 0; i < count; i++)
            {
                GLint elementOffset = i * layoutInfo.arrayStride + initialArrayOffset;
                bool *dest          = ANGLE_UNSAFE_TODO(
                    reinterpret_cast<bool *>(uniformBlock.uniformData.data() + elementOffset));
                const T *source = ANGLE_UNSAFE_TODO(v + i * componentCount);

                for (int c = 0; c < componentCount; c++)
                {
                    ANGLE_UNSAFE_TODO(dest[c] =
                                          (source[c] == static_cast<T>(0)) ? GL_FALSE : GL_TRUE);
                }
            }

            mDefaultUniformBlocksDirty.set(shaderType);
        }
    }
}

template <typename T>
void ProgramExecutableMtl::getUniformImpl(GLint location, T *v, GLenum entryPointType) const
{
    const gl::VariableLocation &locationInfo = mExecutable->getUniformLocations()[location];
    const gl::LinkedUniform &linkedUniform   = mExecutable->getUniforms()[locationInfo.index];

    ASSERT(!linkedUniform.isSampler());

    const gl::ShaderType shaderType = linkedUniform.getFirstActiveShaderType();
    ASSERT(shaderType != gl::ShaderType::InvalidEnum);

    const DefaultUniformBlockMtl &uniformBlock = mDefaultUniformBlocks[shaderType];
    const sh::BlockMemberInfo &layoutInfo      = uniformBlock.uniformLayout[location];

    ASSERT(linkedUniform.getUniformTypeInfo().componentType == entryPointType ||
           linkedUniform.getUniformTypeInfo().componentType ==
               gl::VariableBoolVectorType(entryPointType));
    const GLint baseComponentSize =
        (GLint)mtl::GetMetalSizeForGLType(gl::VariableComponentType(linkedUniform.getType()));

    if (gl::IsMatrixType(linkedUniform.getType()))
    {
        const uint8_t *ptrToElement =
            ANGLE_UNSAFE_TODO(uniformBlock.uniformData.data() + layoutInfo.offset +
                              (locationInfo.arrayIndex * layoutInfo.arrayStride));
        mtl::GetMatrixUniformMetal(linkedUniform.getType(), v,
                                   reinterpret_cast<const T *>(ptrToElement), false);
    }
    // Decompress bool from one byte to four bytes because bool values in GLSL
    // are uint-sized: ES 3.0 Section 2.12.6.3 "Uniform Buffer Object Storage".
    else if (gl::VariableComponentType(linkedUniform.getType()) == GL_BOOL)
    {
        std::array<bool, 4> bVals = {0};
        ReadFromDefaultUniformBlockWithElementSize(
            linkedUniform.getElementComponents(), locationInfo.arrayIndex, bVals.data(),
            baseComponentSize, layoutInfo, &uniformBlock.uniformData);
        for (int bCol = 0; bCol < linkedUniform.getElementComponents(); ++bCol)
        {
            unsigned int data              = bVals[bCol];
            ANGLE_UNSAFE_TODO(*(v + bCol)) = static_cast<T>(data);
        }
    }
    else
    {

        assert(baseComponentSize == sizeof(T));
        ReadFromDefaultUniformBlockWithElementSize(linkedUniform.getElementComponents(),
                                                   locationInfo.arrayIndex, v, baseComponentSize,
                                                   layoutInfo, &uniformBlock.uniformData);
    }
}

void ProgramExecutableMtl::setUniform1fv(GLint location, GLsizei count, const GLfloat *v)
{
    setUniformImpl(location, count, v, GL_FLOAT);
}

void ProgramExecutableMtl::setUniform2fv(GLint location, GLsizei count, const GLfloat *v)
{
    setUniformImpl(location, count, v, GL_FLOAT_VEC2);
}

void ProgramExecutableMtl::setUniform3fv(GLint location, GLsizei count, const GLfloat *v)
{
    setUniformImpl(location, count, v, GL_FLOAT_VEC3);
}

void ProgramExecutableMtl::setUniform4fv(GLint location, GLsizei count, const GLfloat *v)
{
    setUniformImpl(location, count, v, GL_FLOAT_VEC4);
}

void ProgramExecutableMtl::setUniform1iv(GLint startLocation, GLsizei count, const GLint *v)
{
    setUniformImpl(startLocation, count, v, GL_INT);
}

void ProgramExecutableMtl::setUniform2iv(GLint location, GLsizei count, const GLint *v)
{
    setUniformImpl(location, count, v, GL_INT_VEC2);
}

void ProgramExecutableMtl::setUniform3iv(GLint location, GLsizei count, const GLint *v)
{
    setUniformImpl(location, count, v, GL_INT_VEC3);
}

void ProgramExecutableMtl::setUniform4iv(GLint location, GLsizei count, const GLint *v)
{
    setUniformImpl(location, count, v, GL_INT_VEC4);
}

void ProgramExecutableMtl::setUniform1uiv(GLint location, GLsizei count, const GLuint *v)
{
    setUniformImpl(location, count, v, GL_UNSIGNED_INT);
}

void ProgramExecutableMtl::setUniform2uiv(GLint location, GLsizei count, const GLuint *v)
{
    setUniformImpl(location, count, v, GL_UNSIGNED_INT_VEC2);
}

void ProgramExecutableMtl::setUniform3uiv(GLint location, GLsizei count, const GLuint *v)
{
    setUniformImpl(location, count, v, GL_UNSIGNED_INT_VEC3);
}

void ProgramExecutableMtl::setUniform4uiv(GLint location, GLsizei count, const GLuint *v)
{
    setUniformImpl(location, count, v, GL_UNSIGNED_INT_VEC4);
}

template <int cols, int rows>
void ProgramExecutableMtl::setUniformMatrixfv(GLint location,
                                              GLsizei count,
                                              GLboolean transpose,
                                              const GLfloat *value)
{
    const gl::VariableLocation &locationInfo = mExecutable->getUniformLocations()[location];
    const gl::LinkedUniform &linkedUniform   = mExecutable->getUniforms()[locationInfo.index];

    for (gl::ShaderType shaderType : mExecutable->getLinkedShaderStages())
    {
        DefaultUniformBlockMtl &uniformBlock  = mDefaultUniformBlocks[shaderType];
        const sh::BlockMemberInfo &layoutInfo = uniformBlock.uniformLayout[location];

        // Assume an offset of -1 means the block is unused.
        if (layoutInfo.offset == -1)
        {
            continue;
        }

        ANGLE_UNSAFE_TODO(mtl::SetFloatUniformMatrixMetal<cols, rows>::Run(
            locationInfo.arrayIndex, linkedUniform.getBasicTypeElementCount(), count, transpose,
            value, uniformBlock.uniformData.data() + layoutInfo.offset));

        mDefaultUniformBlocksDirty.set(shaderType);
    }
}

void ProgramExecutableMtl::setUniformMatrix2fv(GLint location,
                                               GLsizei count,
                                               GLboolean transpose,
                                               const GLfloat *value)
{
    setUniformMatrixfv<2, 2>(location, count, transpose, value);
}

void ProgramExecutableMtl::setUniformMatrix3fv(GLint location,
                                               GLsizei count,
                                               GLboolean transpose,
                                               const GLfloat *value)
{
    setUniformMatrixfv<3, 3>(location, count, transpose, value);
}

void ProgramExecutableMtl::setUniformMatrix4fv(GLint location,
                                               GLsizei count,
                                               GLboolean transpose,
                                               const GLfloat *value)
{
    setUniformMatrixfv<4, 4>(location, count, transpose, value);
}

void ProgramExecutableMtl::setUniformMatrix2x3fv(GLint location,
                                                 GLsizei count,
                                                 GLboolean transpose,
                                                 const GLfloat *value)
{
    setUniformMatrixfv<2, 3>(location, count, transpose, value);
}

void ProgramExecutableMtl::setUniformMatrix3x2fv(GLint location,
                                                 GLsizei count,
                                                 GLboolean transpose,
                                                 const GLfloat *value)
{
    setUniformMatrixfv<3, 2>(location, count, transpose, value);
}

void ProgramExecutableMtl::setUniformMatrix2x4fv(GLint location,
                                                 GLsizei count,
                                                 GLboolean transpose,
                                                 const GLfloat *value)
{
    setUniformMatrixfv<2, 4>(location, count, transpose, value);
}

void ProgramExecutableMtl::setUniformMatrix4x2fv(GLint location,
                                                 GLsizei count,
                                                 GLboolean transpose,
                                                 const GLfloat *value)
{
    setUniformMatrixfv<4, 2>(location, count, transpose, value);
}

void ProgramExecutableMtl::setUniformMatrix3x4fv(GLint location,
                                                 GLsizei count,
                                                 GLboolean transpose,
                                                 const GLfloat *value)
{
    setUniformMatrixfv<3, 4>(location, count, transpose, value);
}

void ProgramExecutableMtl::setUniformMatrix4x3fv(GLint location,
                                                 GLsizei count,
                                                 GLboolean transpose,
                                                 const GLfloat *value)
{
    setUniformMatrixfv<4, 3>(location, count, transpose, value);
}

void ProgramExecutableMtl::getUniformfv(const gl::Context *context,
                                        GLint location,
                                        GLfloat *params) const
{
    getUniformImpl(location, params, GL_FLOAT);
}

void ProgramExecutableMtl::getUniformiv(const gl::Context *context,
                                        GLint location,
                                        GLint *params) const
{
    getUniformImpl(location, params, GL_INT);
}

void ProgramExecutableMtl::getUniformuiv(const gl::Context *context,
                                         GLint location,
                                         GLuint *params) const
{
    getUniformImpl(location, params, GL_UNSIGNED_INT);
}
}  // namespace rx
