//
// Copyright 2019 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// ContextMtl.mm:
//    Implements the class methods for ContextMtl.
//

#include "libANGLE/renderer/metal/ContextMtl.h"
#include "libANGLE/renderer/metal/mtl_draw_command_conversion.h"

#include <TargetConditionals.h>
#include <cstdint>

#include "GLSLANG/ShaderLang.h"
#include "common/debug.h"
#include "common/unsafe_buffers.h"
#include "image_util/loadimage.h"
#include "libANGLE/Display.h"
#include "libANGLE/Query.h"
#include "libANGLE/TransformFeedback.h"
#include "libANGLE/renderer/ProgramPipelineImpl.h"
#include "libANGLE/renderer/metal/AccelerationStructureMtl.h"
#include "libANGLE/renderer/metal/BufferMtl.h"
#include "libANGLE/renderer/metal/CompilerMtl.h"
#include "libANGLE/renderer/metal/DisplayMtl.h"
#include "libANGLE/renderer/metal/FrameBufferMtl.h"
#include "libANGLE/renderer/metal/ProgramExecutableMtl.h"
#include "libANGLE/renderer/metal/ProgramMtl.h"
#include "libANGLE/renderer/metal/QueryMtl.h"
#include "libANGLE/renderer/metal/RenderBufferMtl.h"
#include "libANGLE/renderer/metal/RenderTargetMtl.h"
#include "libANGLE/renderer/metal/SamplerMtl.h"
#include "libANGLE/renderer/metal/ShaderMtl.h"
#include "libANGLE/renderer/metal/SyncMtl.h"
#include "libANGLE/renderer/metal/TextureMtl.h"
#include "libANGLE/renderer/metal/TransformFeedbackMtl.h"
#include "libANGLE/renderer/metal/VertexArrayMtl.h"
#include "libANGLE/renderer/metal/mtl_command_buffer.h"
#include "libANGLE/renderer/metal/mtl_common.h"
#include "libANGLE/renderer/metal/mtl_context_device.h"
#include "libANGLE/renderer/metal/mtl_format_utils.h"
#include "libANGLE/renderer/metal/mtl_utils.h"
#include "libANGLE/trace.h"

namespace rx
{

namespace
{

#if TARGET_OS_OSX
// Unlimited triangle fan buffers
constexpr uint32_t kMaxTriFanLineLoopBuffersPerFrame = 0;
#else
// Allow up to 10 buffers for trifan/line loop generation without stalling the GPU.
constexpr uint32_t kMaxTriFanLineLoopBuffersPerFrame = 10;
#endif

#define ANGLE_MTL_XFB_DRAW(DRAW_PROC)                                                       \
    if (!mState.isTransformFeedbackActiveUnpaused())                                        \
    {                                                                                       \
        /* Normal draw call */                                                              \
        DRAW_PROC(false);                                                                   \
    }                                                                                       \
    else if (getDisplay()->supportsMetalGLES31() && !mState.isRasterizerDiscardEnabled())   \
    {                                                                                       \
        /* Modern Apple GPUs can capture and rasterize in one vertex invocation. */         \
        invalidateRenderPipeline();                                                         \
        DRAW_PROC(false);                                                                   \
    }                                                                                       \
    else                                                                                    \
    {                                                                                       \
        /* First pass: write to XFB buffers in vertex shader, fragment shader inactive */   \
        bool rasterizationEnabled = !mState.isRasterizerDiscardEnabled();                  \
        if (rasterizationEnabled)                                                           \
        {                                                                                   \
            invalidateRenderPipeline();                                                     \
        }                                                                                   \
        DRAW_PROC(true);                                                                    \
        if (rasterizationEnabled)                                                           \
        {                                                                                   \
            /* Second pass: full rasterization: vertex shader + fragment shader are active. \
               Vertex shader writes to stage output but won't write to XFB buffers */       \
            invalidateRenderPipeline();                                                     \
            DRAW_PROC(false);                                                               \
        }                                                                                   \
    }

angle::Result AllocateTriangleFanBufferFromPool(ContextMtl *context,
                                                GLsizei vertexCount,
                                                mtl::BufferPool *pool,
                                                mtl::BufferSlice *outBuffer,
                                                uint32_t *numElemsOut)
{
    uint32_t numIndices;
    ANGLE_TRY(mtl::GetTriangleFanIndicesCount(context, vertexCount, &numIndices));

    pool->releaseInFlightBuffers(context);
    ANGLE_TRY(pool->allocate(context, numIndices * sizeof(uint32_t), outBuffer));
    *numElemsOut = numIndices;

    return angle::Result::Continue;
}

angle::Result AllocateBufferFromPool(ContextMtl *context,
                                     GLsizei indicesToReserve,
                                     mtl::BufferPool *pool,
                                     mtl::BufferSlice *outBuffer)
{
    pool->releaseInFlightBuffers(context);
    ANGLE_TRY(pool->allocate(context, indicesToReserve * sizeof(uint32_t), outBuffer));

    return angle::Result::Continue;
}

bool NeedToInvertDepthRange(float near, float far)
{
    return near > far;
}

bool IsTransformFeedbackOnly(const gl::State &glState)
{
    return glState.isTransformFeedbackActiveUnpaused() && glState.isRasterizerDiscardEnabled();
}

// This class constructs line loop's last segment buffer inside begin() method
// and perform the draw of the line loop's last segment inside destructor
class LineLoopLastSegmentHelper
{
  public:
    LineLoopLastSegmentHelper() {}

    ~LineLoopLastSegmentHelper()
    {
        if (mLineLoopIndexBuffer.empty())
        {
            return;
        }

        // Draw last segment of line loop here
        mtl::RenderCommandEncoder *encoder = mContextMtl->getRenderCommandEncoder();
        ASSERT(encoder);
        encoder->drawIndexed(MTLPrimitiveTypeLine, 2, MTLIndexTypeUInt32,
                             mLineLoopIndexBuffer.buffer(), mLineLoopIndexBuffer.offset());
    }

    angle::Result begin(const gl::Context *context,
                        mtl::BufferPool *indexBufferPool,
                        GLint firstVertex,
                        GLsizei vertexOrIndexCount,
                        gl::DrawElementsType indexTypeOrNone,
                        const void *indices)
    {
        mContextMtl = mtl::GetImpl(context);

        indexBufferPool->releaseInFlightBuffers(mContextMtl);

        ANGLE_TRY(
            indexBufferPool->allocate(mContextMtl, 2 * sizeof(uint32_t), &mLineLoopIndexBuffer));

        if (indexTypeOrNone == gl::DrawElementsType::InvalidEnum)
        {
            ANGLE_TRY(mContextMtl->getDisplay()->getUtils().generateLineLoopLastSegment(
                mContextMtl, firstVertex, firstVertex + vertexOrIndexCount - 1,
                mLineLoopIndexBuffer.buffer(),
                static_cast<uint32_t>(mLineLoopIndexBuffer.offset())));
        }
        else
        {
            ASSERT(firstVertex == 0);
            ANGLE_TRY(
                mContextMtl->getDisplay()->getUtils().generateLineLoopLastSegmentFromElementsArray(
                    mContextMtl,
                    {indexTypeOrNone, vertexOrIndexCount, indices, mLineLoopIndexBuffer.buffer(),
                     static_cast<uint32_t>(mLineLoopIndexBuffer.offset())}));
        }

        ANGLE_TRY(indexBufferPool->commit(mContextMtl));

        return angle::Result::Continue;
    }

  private:
    ContextMtl *mContextMtl = nullptr;
    mtl::BufferSlice mLineLoopIndexBuffer;
};

GLint GetOwnershipIdentity(const egl::AttributeMap &attribs)
{
    return attribs.getAsInt(EGL_CONTEXT_METAL_OWNERSHIP_IDENTITY_ANGLE, 0);
}

// The frontend retains installed component executables. Compute dispatch and
// graphics stage setup consume each component's original resource state.
class ProgramPipelineMtl final : public ProgramPipelineImpl
{
  public:
    explicit ProgramPipelineMtl(const gl::ProgramPipelineState &state) : ProgramPipelineImpl(state)
    {}

    angle::Result link(const gl::Context *context,
                       const gl::ProgramMergedVaryings &,
                       const gl::ProgramVaryingPacking &) override
    {
        // Interface matching and retained component ownership are handled by
        // ProgramPipeline. Native stage functions are selected at draw setup.
        for (gl::ShaderType type : mState.getExecutable().getLinkedShaderStages())
        {
            ANGLE_CHECK(mtl::GetImpl(context),
                        type == gl::ShaderType::Vertex || type == gl::ShaderType::Fragment ||
                            type == gl::ShaderType::Compute,
                        "Unsupported Metal program-pipeline stage", GL_INVALID_OPERATION);
        }
        return angle::Result::Continue;
    }
};

const gl::ProgramExecutable *GetComputeProgramExecutable(const gl::State &state)
{
    if (!state.getProgram() && state.getProgramPipeline())
    {
        const auto &component =
            state.getProgramPipeline()->getShaderProgramExecutable(gl::ShaderType::Compute);
        if (component)
        {
            return component.get();
        }
    }
    return state.getProgramExecutable();
}

}  // namespace

ContextMtl::ContextMtl(const gl::State &state,
                       gl::ErrorSet *errorSet,
                       const egl::AttributeMap &attribs,
                       DisplayMtl *display)
    : ContextImpl(state, errorSet),
      mtl::Context(display),
      mCmdBuffer(&display->cmdQueue()),
      mRenderEncoder(&mCmdBuffer,
                     mOcclusionQueryPool,
                     display->getFeatures().emulateDontCareLoadWithRandomClear.enabled),
      mBlitEncoder(&mCmdBuffer),
      mComputeEncoder(&mCmdBuffer),
      mDriverUniforms{},
      mProvokingVertexHelper(this),
      mContextDevice(GetOwnershipIdentity(attribs))
{}

ContextMtl::~ContextMtl()
{
    while (!mBufferPools.empty())
    {
        (*mBufferPools.begin())->destroy(this);
    }
}

void ContextMtl::registerBufferPool(mtl::BufferPool *pool)
{
    mBufferPools.insert(pool);
}

void ContextMtl::unregisterBufferPool(mtl::BufferPool *pool)
{
    mBufferPools.erase(pool);
}

angle::Result ContextMtl::initialize(const angle::ImageLoadContext &imageLoadContext)
{
    for (mtl::BlendDesc &blendDesc : mBlendDescArray)
    {
        blendDesc = {};
    }

    mWriteMaskArray.fill(MTLColorWriteMaskAll);

    mDepthStencilDesc = {};

    mTriFanIndexBuffer.initialize(this, 0, mtl::kIndexBufferOffsetAlignment,
                                  kMaxTriFanLineLoopBuffersPerFrame,
                                  mtl::TrackBufferInContext::Yes);
    mLineLoopIndexBuffer.initialize(this, 0, mtl::kIndexBufferOffsetAlignment,
                                    kMaxTriFanLineLoopBuffersPerFrame,
                                    mtl::TrackBufferInContext::Yes);
    mLineLoopLastSegmentIndexBuffer.initialize(this, 64 * 1024, mtl::kIndexBufferOffsetAlignment,
                                               kMaxTriFanLineLoopBuffersPerFrame,
                                               mtl::TrackBufferInContext::Yes);

    mContextDevice.set(mDisplay->getMetalDevice());

    mImageLoadContext = imageLoadContext;

    return angle::Result::Continue;
}

void ContextMtl::onDestroy(const gl::Context *context)
{
    mTriFanIndexBuffer.destroy(this);
    mLineLoopIndexBuffer.destroy(this);
    mLineLoopLastSegmentIndexBuffer.destroy(this);
    mOcclusionQueryPool.destroy(this);

    mIncompleteTextures.onDestroy(context);
    mProvokingVertexHelper.onDestroy(this);
    ASSERT(mBufferPools.empty());
    mDummyXFBRenderTexture = nullptr;
    mIndirectIndexConversionBuffer.reset();

    mContextDevice.reset();
}

// Flush and finish.
angle::Result ContextMtl::flush(const gl::Context *context)
{
    // MTLSharedEvent is available on these platforms, and callers
    // are expected to use the EGL_ANGLE_metal_shared_event_sync
    // extension to synchronize with ANGLE's Metal backend, if
    // needed. This is typically required if two MTLDevices are
    // operating on the same IOSurface.
    flushCommandBuffer(mtl::NoWait);
    return checkCommandBufferError();
}
angle::Result ContextMtl::finish(const gl::Context *context)
{
    ANGLE_TRY(finishCommandBuffer());
    return checkCommandBufferError();
}

void ContextMtl::trimMemory(const gl::Context *context, gl::MemoryTrimLevel trimLevel)
{
    ANGLE_TRACE_EVENT("gpu.angle", __PRETTY_FUNCTION__);
    // In-flight commands retain their references; future draws can allocate a smaller scratch
    // buffer.
    mIndirectIndexConversionBuffer.reset();
    for (mtl::BufferPool *pool : mBufferPools)
    {
        pool->trim(this);
    }
}

ANGLE_INLINE angle::Result ContextMtl::resyncDrawFramebufferIfNeeded(const gl::Context *context)
{
    // Resync the draw framebuffer if
    // - it has incompatible attachments; OR
    // - it had incompatible attachments during the previous operation.
    if (ANGLE_UNLIKELY(mIncompatibleAttachments.any() || mForceResyncDrawFramebuffer))
    {
        if (mIncompatibleAttachments.any())
        {
            ANGLE_PERF_WARNING(context->getState().getDebug(), GL_DEBUG_SEVERITY_LOW,
                               "Resyncing the draw framebuffer because it has active attachments "
                               "incompatible with the current program outputs.");
        }

        // Ensure sync on the next operation if the current state has incompatible attachments.
        mForceResyncDrawFramebuffer = mIncompatibleAttachments.any();

        FramebufferMtl *fbo = mtl::GetImpl(getState().getDrawFramebuffer());
        ASSERT(fbo != nullptr);
        return fbo->syncState(context, GL_DRAW_FRAMEBUFFER, gl::Framebuffer::DirtyBits(),
                              gl::Command::Draw);
    }
    return angle::Result::Continue;
}

// Drawing methods.
angle::Result ContextMtl::drawTriFanArraysWithBaseVertex(const gl::Context *context,
                                                         GLint first,
                                                         GLsizei count,
                                                         GLsizei instances,
                                                         GLuint baseInstance)
{
    ASSERT((getDisplay()->getFeatures().hasBaseVertexInstancedDraw.enabled));

    uint32_t genIndicesCount;
    ANGLE_TRY(mtl::GetTriangleFanIndicesCount(this, count, &genIndicesCount));

    size_t indexBufferSize = genIndicesCount * sizeof(uint32_t);
    // We can reuse the previously generated index buffer if it has more than enough indices
    // data already.
    if (mTriFanArraysIndexBuffer == nullptr || mTriFanArraysIndexBuffer->size() < indexBufferSize)
    {
        // Re-generate a new index buffer, which the first index will be zero.
        ANGLE_TRY(mtl::Buffer::MakeBuffer(this, indexBufferSize, &mTriFanArraysIndexBuffer));
        ANGLE_TRY(getDisplay()->getUtils().generateTriFanBufferFromArrays(
            this, {0, static_cast<uint32_t>(count), mTriFanArraysIndexBuffer, 0}));
    }

    ASSERT(!getState().isTransformFeedbackActiveUnpaused());
    bool isNoOp = false;
    ANGLE_TRY(setupDraw(context, first, count, instances, gl::DrawElementsType::InvalidEnum,
                        reinterpret_cast<const void *>(0), false, &isNoOp));
    if (!isNoOp)
    {
        // Draw with the zero starting index buffer, shift the vertex index using baseVertex
        // instanced draw:
        mRenderEncoder.drawIndexedInstancedBaseVertexBaseInstance(
            MTLPrimitiveTypeTriangle, genIndicesCount, MTLIndexTypeUInt32, mTriFanArraysIndexBuffer,
            0, instances, first, baseInstance);
    }

    return angle::Result::Continue;
}
angle::Result ContextMtl::drawTriFanArraysLegacy(const gl::Context *context,
                                                 GLint first,
                                                 GLsizei count,
                                                 GLsizei instances)
{
    // Legacy method is only used for GPU lacking instanced base vertex draw capabilities.
    mtl::BufferSlice genIdxBuffer;
    uint32_t genIndicesCount;
    ANGLE_TRY(AllocateTriangleFanBufferFromPool(this, count, &mTriFanIndexBuffer, &genIdxBuffer,
                                                &genIndicesCount));
    ANGLE_TRY(getDisplay()->getUtils().generateTriFanBufferFromArrays(
        this, {static_cast<uint32_t>(first), static_cast<uint32_t>(count), genIdxBuffer.buffer(),
               static_cast<uint32_t>(genIdxBuffer.offset())}));

    ANGLE_TRY(mTriFanIndexBuffer.commit(this));

    ASSERT(!getState().isTransformFeedbackActiveUnpaused());
    bool isNoOp = false;
    ANGLE_TRY(setupDraw(context, first, count, instances, gl::DrawElementsType::InvalidEnum,
                        reinterpret_cast<const void *>(0), false, &isNoOp));
    if (!isNoOp)
    {
        mRenderEncoder.drawIndexedInstanced(MTLPrimitiveTypeTriangle, genIndicesCount,
                                            MTLIndexTypeUInt32, genIdxBuffer.buffer(),
                                            genIdxBuffer.offset(), instances);
    }
    return angle::Result::Continue;
}
angle::Result ContextMtl::drawTriFanArrays(const gl::Context *context,
                                           GLint first,
                                           GLsizei count,
                                           GLsizei instances,
                                           GLuint baseInstance)
{
    if (count <= 3 && baseInstance == 0)
    {
        return drawArraysImpl(context, gl::PrimitiveMode::Triangles, first, count, instances, 0);
    }
    if (getDisplay()->getFeatures().hasBaseVertexInstancedDraw.enabled)
    {
        return drawTriFanArraysWithBaseVertex(context, first, count, instances, baseInstance);
    }
    return drawTriFanArraysLegacy(context, first, count, instances);
}

angle::Result ContextMtl::drawLineLoopArraysNonInstanced(const gl::Context *context,
                                                         GLint first,
                                                         GLsizei count)
{
    // Generate line loop's last segment. It will be rendered when this function exits.
    LineLoopLastSegmentHelper lineloopHelper;
    // Line loop helper needs to generate last segment indices before rendering command encoder
    // starts.
    ANGLE_TRY(lineloopHelper.begin(context, &mLineLoopLastSegmentIndexBuffer, first, count,
                                   gl::DrawElementsType::InvalidEnum, nullptr));

    return drawArraysImpl(context, gl::PrimitiveMode::LineStrip, first, count, 0, 0);
}

angle::Result ContextMtl::drawLineLoopArrays(const gl::Context *context,
                                             GLint first,
                                             GLsizei count,
                                             GLsizei instances,
                                             GLuint baseInstance)
{
    if (instances <= 1 && baseInstance == 0)
    {
        return drawLineLoopArraysNonInstanced(context, first, count);
    }

    mtl::BufferSlice genIdxBuffer;
    uint32_t genIndicesCount = count + 1;

    ANGLE_TRY(AllocateBufferFromPool(this, genIndicesCount, &mLineLoopIndexBuffer, &genIdxBuffer));
    ANGLE_TRY(getDisplay()->getUtils().generateLineLoopBufferFromArrays(
        this, {static_cast<uint32_t>(first), static_cast<uint32_t>(count), genIdxBuffer.buffer(),
               static_cast<uint32_t>(genIdxBuffer.offset())}));

    ANGLE_TRY(mLineLoopIndexBuffer.commit(this));

    ASSERT(!getState().isTransformFeedbackActiveUnpaused());
    bool isNoOp = false;
    ANGLE_TRY(setupDraw(context, first, count, instances, gl::DrawElementsType::InvalidEnum,
                        nullptr, false, &isNoOp));
    if (!isNoOp)
    {
        if (baseInstance == 0)
        {
            mRenderEncoder.drawIndexedInstanced(MTLPrimitiveTypeLineStrip, genIndicesCount,
                                                MTLIndexTypeUInt32, genIdxBuffer.buffer(),
                                                genIdxBuffer.offset(), instances);
        }
        else
        {
            mRenderEncoder.drawIndexedInstancedBaseVertexBaseInstance(
                MTLPrimitiveTypeLineStrip, genIndicesCount, MTLIndexTypeUInt32,
                genIdxBuffer.buffer(), genIdxBuffer.offset(), instances, 0, baseInstance);
        }
    }

    return angle::Result::Continue;
}

angle::Result ContextMtl::drawArraysImpl(const gl::Context *context,
                                         gl::PrimitiveMode mode,
                                         GLint first,
                                         GLsizei count,
                                         GLsizei instances,
                                         GLuint baseInstance)
{
    // Real instances count. Zero means this is not instanced draw.
    GLsizei instanceCount = instances ? instances : 1;

    if (mState.isTransformFeedbackActiveUnpaused())
    {
        // ES 3.0 requires XFB mode to be points, lines, or triangles.
        // For this workaround, we assume the draw mode is also one of these.
        CHECK(mode == gl::PrimitiveMode::Triangles || mode == gl::PrimitiveMode::Lines ||
              mode == gl::PrimitiveMode::Points);

        // Transform feedback only outputs complete primitives. For independent primitives
        // (triangles and lines), any leftover vertices do not form a primitive and should
        // not be processed for transform feedback. Since Metal only supports up to ES 3.0
        // (where VS cannot have side effects), it is safe to round down the count to avoid
        // processing them and hitting bugs with incomplete primitives in XFB.
        // The helper function also returns the correct value for Points mode (no changes).
        GLsizeiptr verticesNeeded = gl::GetVerticesNeededForDraw(mode, count, 1).ValueOrDie();
        count                     = static_cast<GLsizei>(verticesNeeded);
    }

    if (mCullAllPolygons && gl::IsPolygonMode(mode))
    {
        return angle::Result::Continue;
    }
    const GLsizei minimumCount = mode == gl::PrimitiveMode::Points ? 1
                                 : gl::IsPolygonMode(mode)         ? 3
                                                                   : 2;
    if (count < minimumCount)
    {
        return angle::Result::Continue;
    }
    if (nativeMeshGrid)
    {
        bool noOp = false;
        ANGLE_TRY(setupDraw(context, first, count, 0, gl::DrawElementsType::InvalidEnum, nullptr,
                            false, &noOp));
        if (!noOp)
        {
            const bool flip = mDrawFramebuffer->getFlipY() ==
                              (mState.getClipOrigin() == gl::ClipOrigin::UpperLeft);
            for (const auto *streams : {&mExecutable->meshStreams, &mExecutable->objectStreams})
            {
                for (const auto &stream : *streams)
                {
                    const auto &binding = mState.getIndexedShaderStorageBuffer(stream.first);
                    ANGLE_CHECK(this, binding.get(), "Missing mesh input buffer",
                                GL_INVALID_OPERATION);
                    mRenderEncoder.setMeshBuffer(mtl::GetImpl(binding.get())->getCurrentBuffer(),
                                                 static_cast<size_t>(binding.getOffset()),
                                                 stream.second,
                                                 streams == &mExecutable->objectStreams);
                }
            }
            auto uniforms = [&](GLuint id) -> const angle::MemoryBuffer * {
                if (!id)
                {
                    return nullptr;
                }
                const auto &stage =
                    context->getProgramNoResolveLink(gl::ShaderProgramID{id})->getExecutable();
                return &mtl::GetImpl(&stage)->meshStageUniforms();
            };
            mtl::BufferRef indirect;
            if (nativeMeshGrid->indirect)
            {
                indirect = mtl::GetImpl(mState.getTargetBuffer(gl::BufferBinding::DrawIndirect))
                               ->getCurrentBuffer();
            }
            mRenderEncoder.drawMesh(
                MTLSizeMake(nativeMeshGrid->x, nativeMeshGrid->y, nativeMeshGrid->z),
                mExecutable->meshThreads, mExecutable->objectThreads, flip, indirect,
                uniforms(mExecutable->meshUniformProgram),
                uniforms(mExecutable->objectUniformProgram));
#if defined(__MAC_15_0) || defined(__IPHONE_18_0)
            // Instrumented object/mesh draws can hang when batched on Apple M2.
            // Isolate them without waiting on the CPU or changing production batching.
            if (@available(macOS 15.0, iOS 18.0, *))
            {
                if (mExecutable->meshPipeline.get().shaderValidation == MTLShaderValidationEnabled)
                {
                    endEncoding(true);
                }
            }
#endif
        }
        return angle::Result::Continue;
    }
    if (!mState.isTransformFeedbackActiveUnpaused() &&
        (mode == gl::PrimitiveMode::TriangleFan || mode == gl::PrimitiveMode::LineLoop ||
         requiresIndexRewrite(context->getState(), mode)))
    {
        return drawConvertedDirect(context, mode, first, count, gl::DrawElementsType::InvalidEnum,
                                   nullptr, instances, 0, baseInstance);
    }
    if (requiresIndexRewrite(context->getState(), mode))
    {
        return drawArraysProvokingVertexImpl(context, mode, first, count, instances, baseInstance);
    }
    if (mode == gl::PrimitiveMode::TriangleFan)
    {
        return drawTriFanArrays(context, first, count, instanceCount, baseInstance);
    }
    else if (mode == gl::PrimitiveMode::LineLoop)
    {
        return drawLineLoopArrays(context, first, count, instanceCount, baseInstance);
    }

    MTLPrimitiveType mtlType = mtl::GetPrimitiveType(mode);

#define DRAW_GENERIC_ARRAY(xfbPass)                                                                \
    {                                                                                              \
        bool isNoOp = false;                                                                       \
        ANGLE_TRY(setupDraw(context, first, count, instances, gl::DrawElementsType::InvalidEnum,   \
                            nullptr, xfbPass, &isNoOp));                                           \
        if (!isNoOp)                                                                               \
        {                                                                                          \
                                                                                                   \
            if (instances == 0)                                                                    \
            {                                                                                      \
                /* This method is called from normal drawArrays() */                               \
                mRenderEncoder.draw(mtlType, first, count);                                        \
            }                                                                                      \
            else                                                                                   \
            {                                                                                      \
                if (baseInstance == 0)                                                             \
                {                                                                                  \
                    mRenderEncoder.drawInstanced(mtlType, first, count, instanceCount);            \
                }                                                                                  \
                else                                                                               \
                {                                                                                  \
                    mRenderEncoder.drawInstancedBaseInstance(mtlType, first, count, instanceCount, \
                                                             baseInstance);                        \
                }                                                                                  \
            }                                                                                      \
        }                                                                                          \
    }

    ANGLE_MTL_XFB_DRAW(DRAW_GENERIC_ARRAY)

    return angle::Result::Continue;
}

bool ContextMtl::canUseNativeMesh(const gl::NativeMeshSource &source) const
{
    return !getDisplay()->getFeatures().useComputeMeshShader.enabled && source.vertices <= 256 &&
           source.primitives <= 256 && (!source.cull || source.degree == 3);
}

bool ContextMtl::prepareNativeMesh(const gl::Context *context,
                                   const gl::NativeMeshSource &source,
                                   const gl::MeshProgramNGE &p)
{
    if (@available(macOS 13.0, iOS 16.0, *))
    {
        auto &compute =
            context->getProgramNoResolveLink(gl::ShaderProgramID{p.mesh})->getExecutable();
        auto &raster     = context->getProgramNoResolveLink(gl::ShaderProgramID{p.nativeGraphics})
                               ->getExecutable();
        const auto &size = compute.getComputeShaderLocalSize();
        const auto &msl  = mtl::GetImpl(&compute)->getComputeShaderInfo().metalShaderSource;
        const unsigned int lanes = size[0] * size[1] * size[2];
        size_t outputBytes       = 16 * source.vertices + source.degree * source.primitives;
        for (const auto &field : source.fields)
        {
            outputBytes += 16 * (field.primitive ? source.primitives : source.vertices);
        }
        if (!msl || lanes > 128 || outputBytes > 16384)
        {
            return false;
        }

        // Reuse the translated ESSL functions and workgroup storage. Replace the compute
        // entry point (workspace export) with a Metal mesh entry point (direct export).
        const std::string &text = *msl;
        const auto call         = text.find("  _ungeMeshMain(");
        const auto endCall      = text.find(';', call);
        const auto start        = text.find("kernel void main0(");
        const auto params       = text.find("metal::uint3 gl_WorkGroupID [[", start);
        const auto init         = text.find("  ANGLE_InvocationComputeGlobals ", params);
        const auto buffers      = text.find("  {", init);
        const auto end          = text.find("\n}\n", buffers);
        if (start == std::string::npos || params == std::string::npos ||
            init == std::string::npos || buffers == std::string::npos || end == std::string::npos ||
            call >= start || endCall >= start || text.find("_ungeMeshCounts;") == std::string::npos)
        {
            return false;
        }
        auto *exec = mtl::GetImpl(&raster);
        // Reuse the translated entry point's argument layout and ANGLE's CPU
        // uniform shadow. setMeshBytes/setObjectBytes copy into the command stream.
        auto addUniforms = [&](const std::string &mslText, const gl::ProgramExecutable &stage,
                               GLuint id, GLuint &owner, std::string &args) {
            const auto arg = "constant ANGLE_UserUniforms & ANGLE_userUniforms [[buffer(" +
                             std::to_string(mtl::kDefaultUniformsBindingIndex) + ")]]";
            if (mslText.find(arg) == std::string::npos)
            {
                return mtl::GetImpl(&stage)->meshStageUniforms().size() == 0;
            }
            if (mtl::GetImpl(&stage)->meshStageUniforms().size() > 4096)
            {
                return false;
            }
            owner = id;
            args += arg + ", ";
            return true;
        };
        auto payloadType = [&](const std::string &mslText) {
            const size_t field = mslText.find(" _u" + source.payload + ";");
            if (field == std::string::npos)
            {
                return std::string();
            }
            const auto first = mslText.find_last_of(" \n", field - 1) + 1;
            return mslText.substr(first, field - first);
        };
        // A sampler is reflected under a stage-specific alias by the raster
        // program. Keep the actual Metal slots assigned by the compute translator.
        auto addTextures = [&](const std::string &mslText, const gl::ProgramExecutable &stage,
                               const char *prefix, std::string &args, std::string &initializers) {
            const auto &samplers = stage.getSamplerBindings();
            if (samplers.empty())
            {
                return true;
            }
            const auto &bindings =
                mtl::GetImpl(&stage)->getComputeShaderInfo().actualSamplerBindings;
            const auto entry  = mslText.find("kernel void main0(");
            const auto first  = mslText.find("metal::texture2d<float>", entry);
            const auto last   = std::min(mslText.find("device uchar * ", first),
                                         mslText.find("const device uchar * ", first));
            const auto env    = mslText.find("ANGLE_TextureEnvs ANGLE_textureEnvs;", last);
            const auto endEnv = mslText.find("  {", env);
            if (first == std::string::npos || last == std::string::npos ||
                endEnv == std::string::npos)
            {
                return false;
            }
            args += mslText.substr(first, last - first);
            initializers += mslText.substr(env, endEnv - env);
            for (uint32_t slot = 0; slot < samplers.size(); ++slot)
            {
                const auto index = stage.getUniformIndexFromSamplerIndex(slot);
                const auto &name = stage.getUniformNameByIndex(index);
                exec->meshSamplers.emplace(prefix + name, bindings[slot]);
            }
            return true;
        };
        auto addStreams = [&](const std::string &text, const gl::ProgramExecutable &stage,
                              const std::string &glsl, auto &streams, std::string &arguments,
                              std::string &storage) {
            const auto &info   = mtl::GetImpl(&stage)->getComputeShaderInfo();
            const auto start   = text.find("kernel void main0(");
            const auto params  = text.find("metal::uint3 gl_WorkGroupID [[", start);
            const auto buffers = text.find("  {", params);
            const auto end     = text.find("\n}\n", buffers);
            for (size_t block = 0; block < stage.getShaderStorageBlocks().size(); ++block)
            {
                const auto &name = stage.getShaderStorageBlocks()[block].name;
                if (glsl.find("readonly buffer " + name + " {") == std::string::npos)
                {
                    continue;
                }
                if (block >= info.actualSSBOBindings.size())
                {
                    return false;
                }
                const uint32_t slot = info.actualSSBOBindings[block];
                if (slot >= mtl::kMaxComputeStorageBuffers)
                {
                    return false;
                }
                const auto attr = text.find(" [[buffer(" + std::to_string(slot) + ")]]", start);
                const auto decl = text.rfind("const device uchar * ", attr);
                if (attr >= params || decl <= start || decl >= attr)
                {
                    return false;
                }
                const auto id     = text.substr(decl + 21, attr - decl - 21);
                const auto assign = text.find(" = " + id + ";", buffers);
                const auto member = text.rfind("ANGLE_storageBuffers.", assign);
                if (assign >= end || member <= buffers || member >= assign)
                {
                    return false;
                }
                arguments += text.substr(decl, text.find(',', attr) - decl) + ", ";
                storage += text.substr(member, text.find(';', assign) - member + 1) + "\n";
                streams.emplace_back(stage.getShaderStorageBlockBinding(block), slot);
            }
            return true;
        };
        std::string loadPayload;
        std::string arguments, storage;
        if (!addUniforms(text, compute, p.mesh, exec->meshUniformProgram, arguments) ||
            !addTextures(text, compute, "ngeMeshM_", arguments, storage) ||
            !addStreams(text, compute, source.mesh, exec->meshStreams, arguments, storage))
        {
            return false;
        }
        if (p.task)
        {
            auto &stage =
                context->getProgramNoResolveLink(gl::ShaderProgramID{p.task})->getExecutable();
            const auto &taskInfo = mtl::GetImpl(&stage)->getComputeShaderInfo();
            const auto &shape    = stage.getComputeShaderLocalSize();
            if (!taskInfo.metalShaderSource || shape[0] * shape[1] * shape[2] > 128 ||
                p.payloadBytes > 16384 || p.maxChildren > 1024)
            {
                return false;
            }
            const auto &object   = *taskInfo.metalShaderSource;
            const size_t kernel  = object.find("kernel void main0(");
            const size_t args    = object.find("metal::uint3 gl_WorkGroupID [[", kernel);
            const size_t globals = object.find("  ANGLE_InvocationComputeGlobals ", args);
            const size_t block   = object.find("  {", globals);
            const size_t finish  = object.find("\n}\n", block);
            const size_t invoke  = object.find("  _ungeMeshMain(");
            const size_t semi    = object.find(';', invoke);
            std::string objectArgs, storePayload, objectStorage;
            if (args == std::string::npos || finish == std::string::npos || semi >= kernel ||
                !addUniforms(object, stage, p.task, exec->objectUniformProgram, objectArgs) ||
                !addTextures(object, stage, "ngeMeshT_", objectArgs, objectStorage) ||
                !addStreams(object, stage, source.task, exec->objectStreams, objectArgs,
                            objectStorage))
            {
                return false;
            }
            if (!source.payload.empty())
            {
                const auto type     = payloadType(object);
                const auto meshType = payloadType(text);
                if (type.empty() || meshType.empty())
                {
                    return false;
                }
                objectArgs += "object_data " + type + " &data [[payload]], ";
                arguments += "const object_data " + meshType + " &data [[payload]], ";
                storePayload = "data=ANGLE_sharedGlobals._u" + source.payload + ";\n";
                loadPayload  = "if(gl_LocalInvocationIndex==0u) ANGLE_sharedGlobals._u" +
                               source.payload + "=data;\n";
            }
            std::ostringstream o;
            o << object.substr(0, kernel)
              << "\n[[object]] void ngeNativeObject(metal::mesh_grid_properties next, "
              << objectArgs << "metal::uint3 grid [[threadgroups_per_grid]], "
              << object.substr(args, block - args) << "ANGLE_StorageBuffers ANGLE_storageBuffers;\n"
              << objectStorage << R"(
    threadgroup ANGLE_SharedGlobals ANGLE_sharedGlobals;
    ANGLE_NonConstGlobals ANGLE_nonConstGlobals;
    ANGLE_initGlobals(ANGLE_nonConstGlobals);
    ANGLE_nonConstGlobals._ungeMeshID=gl_WorkGroupID;
    ANGLE_nonConstGlobals._ungeMeshGrid=grid;
    if(gl_LocalInvocationIndex==0u) ANGLE_sharedGlobals._ungeMeshChildren=metal::uint3(0u);
    metal::threadgroup_barrier(metal::mem_flags::mem_threadgroup);
)" << object.substr(invoke, semi - invoke + 1)
              << R"(
    metal::threadgroup_barrier(metal::mem_flags::mem_threadgroup);
    if(gl_LocalInvocationIndex==0u) {
        metal::uint3 c=ANGLE_sharedGlobals._ungeMeshChildren;
        const uint limit=)"
              << p.maxChildren << R"(u;
        if(metal::all(c>0u) && c.x<=limit && c.y<=limit/c.x && c.z<=limit/(c.x*c.y)) {
)" << storePayload
              << R"(
            next.set_threadgroups_per_grid(c);
        } else {
            next.set_threadgroups_per_grid(metal::uint3(0u));
        }
    }
)" << object.substr(finish);
            NSError *objectError       = nil;
            auto opts                  = angle::adoptObjCPtr([[MTLCompileOptions alloc] init]);
            opts.get().languageVersion = MTLLanguageVersion3_0;
            auto library               = angle::adoptObjCPtr([getDisplay()->getMetalDevice()
                newLibraryWithSource:[NSString stringWithUTF8String:o.str().c_str()]
                             options:opts.get()
                               error:&objectError]);
            if (!library)
            {
                WARN() << objectError.localizedDescription.UTF8String;
                return false;
            }
            exec->objectFunction =
                angle::adoptObjCPtr([library.get() newFunctionWithName:@"ngeNativeObject"]);
            if (!exec->objectFunction)
            {
                return false;
            }
            exec->objectThreads = MTLSizeMake(shape[0], shape[1], shape[2]);
        }
        std::ostringstream s;
        s << text.substr(0, start) << "\nstruct NgeVertex { metal::float4 position [[position]];\n";
        if (source.degree == 1)
        {
            s << "float size [[point_size]];\n";
        }
        std::ostringstream primitive;
        for (const auto &f : source.fields)
        {
            std::string t = f.type;
            if (t.find("vec") == 0)
            {
                t.replace(0, 3, "float");
            }
            else if (t.find("ivec") == 0)
            {
                t.replace(0, 4, "int");
            }
            else if (t.find("uvec") == 0)
            {
                t.replace(0, 4, "uint");
            }
            auto &fields = f.primitive ? primitive : s;
            fields << (t == "float" || t == "int" || t == "uint" ? "" : "metal::") << t << " _u"
                   << f.name;
            if (source.vertex.find("layout(location=" + std::to_string(f.location) + ")") !=
                std::string::npos)
            {
                fields << " [[user(ANGLE_loc_" << f.location << ")]]";
            }
            fields << ";\n";
        }
        const bool hasPrimitive = !primitive.str().empty();
        const char *topology    = source.degree == 1   ? "point"
                                  : source.degree == 2 ? "line"
                                                       : "triangle";
        s << "};\n";
        if (hasPrimitive)
        {
            s << "struct NgePrimitive {" << primitive.str() << "};\n";
        }
        s << "[[mesh]] void ngeNativeMesh(metal::mesh<NgeVertex,"
          << (hasPrimitive ? "NgePrimitive" : "void") << "," << source.vertices << ","
          << source.primitives << ",metal::topology::" << topology << "> output, " << arguments
          << "constant float &flip [[buffer(30)]], metal::uint3 grid [[threadgroups_per_grid]], "
          << text.substr(params, buffers - params) << R"(
    ANGLE_StorageBuffers ANGLE_storageBuffers;
)" << storage
          << R"(
    threadgroup ANGLE_SharedGlobals ANGLE_sharedGlobals;
    ANGLE_NonConstGlobals ANGLE_nonConstGlobals;
    ANGLE_initGlobals(ANGLE_nonConstGlobals);
    ANGLE_nonConstGlobals._ungeMeshID=gl_WorkGroupID;
    ANGLE_nonConstGlobals._ungeMeshGrid=grid;
    if(gl_LocalInvocationIndex==0u) ANGLE_sharedGlobals._ungeMeshCounts=metal::uint2(0u);
)";
        if (source.cull)
        {
            s << "for(uint i=gl_LocalInvocationIndex;i<" << source.primitives << "u;i+=" << lanes
              << "u) "
                 "ANGLE_sharedGlobals._ungeMeshPrimitivesEXT[i]._ungeMeshCullPrimitiveEXT=false;\n";
        }
        s << loadPayload << "metal::threadgroup_barrier(metal::mem_flags::mem_threadgroup);\n"
          << text.substr(call, endCall - call + 1) << R"(
    metal::threadgroup_barrier(metal::mem_flags::mem_threadgroup);
    metal::uint2 n=ANGLE_sharedGlobals._ungeMeshCounts;
    if(n.x==0u || n.x>)"
          << source.vertices << "u || n.y>" << source.primitives << R"(u)
        n=metal::uint2(0u);
    if(gl_LocalInvocationIndex==0u) output.set_primitive_count(n.y);
    for(uint i=gl_LocalInvocationIndex;i<n.x;i+=)"
          << lanes << R"(u) {
        NgeVertex v;
        v.position=ANGLE_sharedGlobals._ungeMeshVerticesEXT[i]._ungeMeshPosition;
        v.position.z=(v.position.z+v.position.w)*0.5f;
        v.position.y*=flip;
)";
        if (source.degree == 1)
        {
            s << (source.pointSize
                      ? "v.size=ANGLE_sharedGlobals._ungeMeshVerticesEXT[i]._ungeMeshPointSize;\n"
                      : "v.size=1.0f;\n");
        }
        for (const auto &f : source.fields)
        {
            if (!f.primitive)
            {
                s << "v._u" << f.name << "=ANGLE_sharedGlobals._ungeMeshOut_" << f.name << "[i];\n";
            }
        }
        s << "output.set_vertex(i,v); }\nfor(uint i=gl_LocalInvocationIndex;i<n.y;i+=" << lanes
          << "u){\n";
        if (hasPrimitive)
        {
            s << "NgePrimitive prim;\n";
            for (const auto &f : source.fields)
            {
                if (f.primitive)
                {
                    s << "prim._u" << f.name << "=ANGLE_sharedGlobals._ungeMeshOut_" << f.name
                      << "[i];\n";
                }
            }
            s << "output.set_primitive(i,prim);\n";
        }
        if (source.degree == 1)
        {
            s << "output.set_index(i,metal::min(ANGLE_sharedGlobals._"
                 "ungeMeshPrimitivePointIndicesEXT[i],n.x-1u));\n";
        }
        else
        {
            s << "auto ids=ANGLE_sharedGlobals._ungeMeshPrimitive"
              << (source.degree == 2 ? "Line" : "Triangle") << "IndicesEXT[i];\n";
            if (source.cull)
            {
                s << "if(ANGLE_sharedGlobals._ungeMeshPrimitivesEXT[i]._ungeMeshCullPrimitiveEXT) "
                     "ids=metal::uint3(0u);\n";
            }
            s << "for(uint k=0;k<" << source.degree << "u;k++) output.set_index(i*" << source.degree
              << "u+k,metal::min(ids[k],n.x-1u));\n";
        }
        s << "}\n" << text.substr(end);

        NSError *error                = nil;
        auto options                  = angle::adoptObjCPtr([[MTLCompileOptions alloc] init]);
        options.get().languageVersion = MTLLanguageVersion3_0;
        id<MTLDevice> device          = getDisplay()->getMetalDevice();
        auto lib                      = angle::adoptObjCPtr([device
            newLibraryWithSource:[NSString stringWithUTF8String:s.str().c_str()]
                         options:options.get()
                           error:&error]);
        if (!lib)
        {
            WARN() << error.localizedDescription.UTF8String;
            return false;
        }
        exec->meshFunction = angle::adoptObjCPtr([lib.get() newFunctionWithName:@"ngeNativeMesh"]);
        exec->meshThreads  = MTLSizeMake(size[0], size[1], size[2]);
        return exec->meshFunction.get() != nil;
    }
    return false;
}

bool ContextMtl::acceptsMeshGrid(const gl::MeshProgramNGE &, gl::NativeMeshGrid grid) const
{
    return grid.x <= 65535 && grid.y <= 65535 && grid.z <= 65535 &&
           !mState.isRasterizerDiscardEnabled() &&
           mState.getClipDepthMode() == gl::ClipDepthMode::NegativeOneToOne;
}

angle::Result ContextMtl::drawArrays(const gl::Context *context,
                                     gl::PrimitiveMode mode,
                                     GLint first,
                                     GLsizei count)
{
    ANGLE_TRY(resyncDrawFramebufferIfNeeded(context));
    return drawArraysImpl(context, mode, first, count, 0, 0);
}

angle::Result ContextMtl::drawArraysInstanced(const gl::Context *context,
                                              gl::PrimitiveMode mode,
                                              GLint first,
                                              GLsizei count,
                                              GLsizei instances)
{
    // Instanced draw calls with zero instances are skipped in the frontend.
    // The drawArraysImpl function would treat them as non-instanced.
    ASSERT(instances > 0);
    ANGLE_TRY(resyncDrawFramebufferIfNeeded(context));
    return drawArraysImpl(context, mode, first, count, instances, 0);
}

angle::Result ContextMtl::drawArraysInstancedBaseInstance(const gl::Context *context,
                                                          gl::PrimitiveMode mode,
                                                          GLint first,
                                                          GLsizei count,
                                                          GLsizei instanceCount,
                                                          GLuint baseInstance)
{
    // Instanced draw calls with zero instances are skipped in the frontend.
    // The drawArraysImpl function would treat them as non-instanced.
    ASSERT(instanceCount > 0);
    ANGLE_TRY(resyncDrawFramebufferIfNeeded(context));
    return drawArraysImpl(context, mode, first, count, instanceCount, baseInstance);
}

angle::Result ContextMtl::drawTriFanElements(const gl::Context *context,
                                             GLsizei count,
                                             gl::DrawElementsType type,
                                             const void *indices,
                                             GLsizei instances,
                                             GLint baseVertex,
                                             GLuint baseInstance)
{
    if (count > 3)
    {
        mtl::BufferSlice genIdxBuffer;
        uint32_t genIndicesCount;
        bool primitiveRestart = getState().isPrimitiveRestartEnabled();
        ANGLE_TRY(AllocateTriangleFanBufferFromPool(this, count, &mTriFanIndexBuffer, &genIdxBuffer,
                                                    &genIndicesCount));

        ANGLE_TRY(getDisplay()->getUtils().generateTriFanBufferFromElementsArray(
            this,
            {type, count, indices, genIdxBuffer.buffer(),
             static_cast<uint32_t>(genIdxBuffer.offset()), primitiveRestart},
            &genIndicesCount));

        ANGLE_TRY(mTriFanIndexBuffer.commit(this));
        bool isNoOp = false;
        ANGLE_TRY(setupDraw(context, 0, count, instances, type, indices, false, &isNoOp));
        if (!isNoOp && genIndicesCount > 0)
        {
            if (baseVertex == 0 && baseInstance == 0)
            {
                mRenderEncoder.drawIndexedInstanced(MTLPrimitiveTypeTriangle, genIndicesCount,
                                                    MTLIndexTypeUInt32, genIdxBuffer.buffer(),
                                                    genIdxBuffer.offset(), instances);
            }
            else
            {
                mRenderEncoder.drawIndexedInstancedBaseVertexBaseInstance(
                    MTLPrimitiveTypeTriangle, genIndicesCount, MTLIndexTypeUInt32,
                    genIdxBuffer.buffer(), genIdxBuffer.offset(), instances, baseVertex,
                    baseInstance);
            }
        }

        return angle::Result::Continue;
    }  // if (count > 3)
    return drawElementsImpl(context, gl::PrimitiveMode::Triangles, count, type, indices, instances,
                            baseVertex, baseInstance);
}

angle::Result ContextMtl::drawLineLoopElementsNonInstancedNoPrimitiveRestart(
    const gl::Context *context,
    GLsizei count,
    gl::DrawElementsType type,
    const void *indices)
{
    // Generate line loop's last segment. It will be rendered when this function exits.
    LineLoopLastSegmentHelper lineloopHelper;
    // Line loop helper needs to generate index before rendering command encoder starts.
    ANGLE_TRY(
        lineloopHelper.begin(context, &mLineLoopLastSegmentIndexBuffer, 0, count, type, indices));

    return drawElementsImpl(context, gl::PrimitiveMode::LineStrip, count, type, indices, 0, 0, 0);
}

angle::Result ContextMtl::drawLineLoopElements(const gl::Context *context,
                                               GLsizei count,
                                               gl::DrawElementsType type,
                                               const void *indices,
                                               GLsizei instances,
                                               GLint baseVertex,
                                               GLuint baseInstance)
{
    if (count >= 2)
    {
        bool primitiveRestart = getState().isPrimitiveRestartEnabled();
        if (instances <= 1 && !primitiveRestart && baseVertex == 0 && baseInstance == 0)
        {
            // Non instanced draw and no primitive restart, just use faster version.
            return drawLineLoopElementsNonInstancedNoPrimitiveRestart(context, count, type,
                                                                      indices);
        }

        mtl::BufferSlice genIdxBuffer;
        uint32_t reservedIndices = count * 2;
        uint32_t genIndicesCount;
        ANGLE_TRY(
            AllocateBufferFromPool(this, reservedIndices, &mLineLoopIndexBuffer, &genIdxBuffer));

        ANGLE_TRY(getDisplay()->getUtils().generateLineLoopBufferFromElementsArray(
            this,
            {type, count, indices, genIdxBuffer.buffer(),
             static_cast<uint32_t>(genIdxBuffer.offset()), primitiveRestart},
            &genIndicesCount));

        ANGLE_TRY(mLineLoopIndexBuffer.commit(this));
        bool isNoOp = false;
        ANGLE_TRY(setupDraw(context, 0, count, instances, type, indices, false, &isNoOp));
        if (!isNoOp && genIndicesCount > 0)
        {
            if (baseVertex == 0 && baseInstance == 0)
            {
                mRenderEncoder.drawIndexedInstanced(MTLPrimitiveTypeLineStrip, genIndicesCount,
                                                    MTLIndexTypeUInt32, genIdxBuffer.buffer(),
                                                    genIdxBuffer.offset(), instances);
            }
            else
            {
                mRenderEncoder.drawIndexedInstancedBaseVertexBaseInstance(
                    MTLPrimitiveTypeLineStrip, genIndicesCount, MTLIndexTypeUInt32,
                    genIdxBuffer.buffer(), genIdxBuffer.offset(), instances, baseVertex,
                    baseInstance);
            }
        }

        return angle::Result::Continue;
    }  // if (count >= 2)
    return drawElementsImpl(context, gl::PrimitiveMode::Lines, count, type, indices, instances,
                            baseVertex, baseInstance);
}

angle::Result ContextMtl::drawArraysProvokingVertexImpl(const gl::Context *context,
                                                        gl::PrimitiveMode mode,
                                                        GLsizei first,
                                                        GLsizei count,
                                                        GLsizei instances,
                                                        GLuint baseInstance)
{

    uint32_t outIndexCount             = 0;
    size_t outIndexOffset              = 0;
    gl::DrawElementsType convertedType = gl::DrawElementsType::UnsignedInt;
    gl::PrimitiveMode outIndexMode     = gl::PrimitiveMode::InvalidEnum;

    mtl::BufferRef drawIdxBuffer;
    ANGLE_TRY(mProvokingVertexHelper.generateIndexBuffer(
        mtl::GetImpl(context), first, count, mode, convertedType, outIndexCount, outIndexOffset,
        outIndexMode, drawIdxBuffer));

    // Note: we don't need to pass the generated index buffer to ContextMtl::setupDraw.
    // Because setupDraw only needs to operate on the original vertex buffers & PrimitiveMode.
    // setupDraw might convert vertex attributes if the offset & alignment are not natively
    // supported by Metal. However, the converted attributes have the same order as the original
    // vertices. Hence the conversion doesn't need to know about the newly generated index buffer.
#define DRAW_PROVOKING_VERTEX_ARRAY(xfbPass)                                                       \
    if (xfbPass)                                                                                   \
    {                                                                                              \
        bool isNoOp = false;                                                                       \
        ANGLE_TRY(setupDraw(context, first, count, instances, gl::DrawElementsType::InvalidEnum,   \
                            nullptr, xfbPass, &isNoOp));                                           \
        if (!isNoOp)                                                                               \
        {                                                                                          \
            MTLPrimitiveType mtlType = mtl::GetPrimitiveType(mode);                                \
            if (instances == 0)                                                                    \
            {                                                                                      \
                /* This method is called from normal drawArrays() */                               \
                mRenderEncoder.draw(mtlType, first, count);                                        \
            }                                                                                      \
            else                                                                                   \
            {                                                                                      \
                if (baseInstance == 0)                                                             \
                {                                                                                  \
                    mRenderEncoder.drawInstanced(mtlType, first, count, instances);                \
                }                                                                                  \
                else                                                                               \
                {                                                                                  \
                    mRenderEncoder.drawInstancedBaseInstance(mtlType, first, count, instances,     \
                                                             baseInstance);                        \
                }                                                                                  \
            }                                                                                      \
        }                                                                                          \
    }                                                                                              \
    else                                                                                           \
    {                                                                                              \
        bool isNoOp = false;                                                                       \
        ANGLE_TRY(setupDraw(context, first, count, instances, gl::DrawElementsType::InvalidEnum,   \
                            nullptr, xfbPass, &isNoOp));                                           \
                                                                                                   \
        if (!isNoOp)                                                                               \
        {                                                                                          \
            MTLPrimitiveType mtlType = mtl::GetPrimitiveType(outIndexMode);                        \
            MTLIndexType mtlIdxType  = mtl::GetIndexType(convertedType);                           \
            if (instances == 0)                                                                    \
            {                                                                                      \
                mRenderEncoder.drawIndexed(mtlType, outIndexCount, mtlIdxType, drawIdxBuffer,      \
                                           outIndexOffset);                                        \
            }                                                                                      \
            else                                                                                   \
            {                                                                                      \
                if (baseInstance == 0)                                                             \
                {                                                                                  \
                    mRenderEncoder.drawIndexedInstanced(mtlType, outIndexCount, mtlIdxType,        \
                                                        drawIdxBuffer, outIndexOffset, instances); \
                }                                                                                  \
                else                                                                               \
                {                                                                                  \
                    mRenderEncoder.drawIndexedInstancedBaseVertexBaseInstance(                     \
                        mtlType, outIndexCount, mtlIdxType, drawIdxBuffer, outIndexOffset,         \
                        instances, 0, baseInstance);                                               \
                }                                                                                  \
            }                                                                                      \
        }                                                                                          \
    }

    ANGLE_MTL_XFB_DRAW(DRAW_PROVOKING_VERTEX_ARRAY)
    return angle::Result::Continue;
}

angle::Result ContextMtl::drawElementsImpl(const gl::Context *context,
                                           gl::PrimitiveMode mode,
                                           GLsizei count,
                                           gl::DrawElementsType type,
                                           const void *indices,
                                           GLsizei instances,
                                           GLint baseVertex,
                                           GLuint baseInstance)
{
    // Real instances count. Zero means this is not instanced draw.
    GLsizei instanceCount = instances ? instances : 1;

    if (mCullAllPolygons && gl::IsPolygonMode(mode))
    {
        return angle::Result::Continue;
    }

    const GLsizei minimumCount = mode == gl::PrimitiveMode::Points ? 1
                                 : gl::IsPolygonMode(mode)         ? 3
                                                                   : 2;
    if (count < minimumCount)
    {
        return angle::Result::Continue;
    }
    const bool strip =
        mode == gl::PrimitiveMode::LineStrip || mode == gl::PrimitiveMode::TriangleStrip;
    if (mode == gl::PrimitiveMode::TriangleFan || mode == gl::PrimitiveMode::LineLoop ||
        getState().isPrimitiveRestartEnabled() || requiresIndexRewrite(getState(), mode) ||
        (type == gl::DrawElementsType::UnsignedShort && strip))
    {
        return drawConvertedDirect(context, mode, 0, count, type, indices, instances, baseVertex,
                                   baseInstance);
    }
    if (mode == gl::PrimitiveMode::TriangleFan)
    {
        return drawTriFanElements(context, count, type, indices, instanceCount, baseVertex,
                                  baseInstance);
    }
    else if (mode == gl::PrimitiveMode::LineLoop)
    {
        return drawLineLoopElements(context, count, type, indices, instanceCount, baseVertex,
                                    baseInstance);
    }

    mtl::BufferSlice idxBuffer;
    gl::PrimitiveMode newMode          = mode;
    gl::DrawElementsType idxBufferType = type;
    std::vector<DrawCommandRange> drawCommands;

    ANGLE_TRY(mVertexArray->resolveDrawElementsDraw(
        context, mode, type, count, indices, requiresIndexRewrite(context->getState(), mode),
        mState.isPrimitiveRestartEnabled(), &newMode, &drawCommands, &idxBuffer, &idxBufferType));

    bool isNoOp = false;
    ANGLE_TRY(setupDraw(context, 0, count, instances, type, indices, false, &isNoOp));
    if (!isNoOp)
    {
        MTLPrimitiveType mtlType = mtl::GetPrimitiveType(newMode);

        MTLIndexType mtlIdxType = mtl::GetIndexType(idxBufferType);

        if (instances == 0 && baseVertex == 0 && baseInstance == 0)
        {
            // Normal draw
            for (auto &command : drawCommands)
            {
                mRenderEncoder.drawIndexed(mtlType, command.count, mtlIdxType, idxBuffer.buffer(),
                                           command.offset + idxBuffer.offset());
            }
        }
        else
        {
            // Instanced draw
            if (baseVertex == 0 && baseInstance == 0)
            {
                for (auto &command : drawCommands)
                {
                    mRenderEncoder.drawIndexedInstanced(
                        mtlType, command.count, mtlIdxType, idxBuffer.buffer(),
                        command.offset + idxBuffer.offset(), instanceCount);
                }
            }
            else
            {
                for (auto &command : drawCommands)
                {
                    mRenderEncoder.drawIndexedInstancedBaseVertexBaseInstance(
                        mtlType, command.count, mtlIdxType, idxBuffer.buffer(),
                        command.offset + idxBuffer.offset(), instanceCount, baseVertex,
                        baseInstance);
                }
            }
        }
    }
    return angle::Result::Continue;
}

angle::Result ContextMtl::drawElements(const gl::Context *context,
                                       gl::PrimitiveMode mode,
                                       GLsizei count,
                                       gl::DrawElementsType type,
                                       const void *indices)
{
    ANGLE_TRY(resyncDrawFramebufferIfNeeded(context));
    return drawElementsImpl(context, mode, count, type, indices, 0, 0, 0);
}

angle::Result ContextMtl::drawElementsBaseVertex(const gl::Context *context,
                                                 gl::PrimitiveMode mode,
                                                 GLsizei count,
                                                 gl::DrawElementsType type,
                                                 const void *indices,
                                                 GLint baseVertex)
{
    ANGLE_TRY(resyncDrawFramebufferIfNeeded(context));
    return drawElementsImpl(context, mode, count, type, indices, 0, baseVertex, 0);
}

angle::Result ContextMtl::drawElementsInstanced(const gl::Context *context,
                                                gl::PrimitiveMode mode,
                                                GLsizei count,
                                                gl::DrawElementsType type,
                                                const void *indices,
                                                GLsizei instanceCount)
{
    ANGLE_TRY(resyncDrawFramebufferIfNeeded(context));
    // Instanced draw calls with zero instances are skipped in the frontend.
    // The drawElementsImpl function would treat them as non-instanced.
    ASSERT(instanceCount > 0);
    return drawElementsImpl(context, mode, count, type, indices, instanceCount, 0, 0);
}

angle::Result ContextMtl::drawElementsInstancedBaseVertex(const gl::Context *context,
                                                          gl::PrimitiveMode mode,
                                                          GLsizei count,
                                                          gl::DrawElementsType type,
                                                          const void *indices,
                                                          GLsizei instanceCount,
                                                          GLint baseVertex)
{
    ANGLE_TRY(resyncDrawFramebufferIfNeeded(context));
    // Instanced draw calls with zero instances are skipped in the frontend.
    // The drawElementsImpl function would treat them as non-instanced.
    ASSERT(instanceCount > 0);
    return drawElementsImpl(context, mode, count, type, indices, instanceCount, baseVertex, 0);
}

angle::Result ContextMtl::drawElementsInstancedBaseVertexBaseInstance(const gl::Context *context,
                                                                      gl::PrimitiveMode mode,
                                                                      GLsizei count,
                                                                      gl::DrawElementsType type,
                                                                      const void *indices,
                                                                      GLsizei instances,
                                                                      GLint baseVertex,
                                                                      GLuint baseInstance)
{
    ANGLE_TRY(resyncDrawFramebufferIfNeeded(context));
    // Instanced draw calls with zero instances are skipped in the frontend.
    // The drawElementsImpl function would treat them as non-instanced.
    ASSERT(instances > 0);
    return drawElementsImpl(context, mode, count, type, indices, instances, baseVertex,
                            baseInstance);
}

angle::Result ContextMtl::drawRangeElements(const gl::Context *context,
                                            gl::PrimitiveMode mode,
                                            GLuint start,
                                            GLuint end,
                                            GLsizei count,
                                            gl::DrawElementsType type,
                                            const void *indices)
{
    ANGLE_TRY(resyncDrawFramebufferIfNeeded(context));
    return drawElementsImpl(context, mode, count, type, indices, 0, 0, 0);
}

angle::Result ContextMtl::drawRangeElementsBaseVertex(const gl::Context *context,
                                                      gl::PrimitiveMode mode,
                                                      GLuint start,
                                                      GLuint end,
                                                      GLsizei count,
                                                      gl::DrawElementsType type,
                                                      const void *indices,
                                                      GLint baseVertex)
{
    ANGLE_TRY(resyncDrawFramebufferIfNeeded(context));
    return drawElementsImpl(context, mode, count, type, indices, 0, baseVertex, 0);
}

angle::Result ContextMtl::drawConvertedDirect(const gl::Context *context,
                                              gl::PrimitiveMode mode,
                                              GLint first,
                                              GLsizei count,
                                              gl::DrawElementsType type,
                                              const void *indices,
                                              GLsizei instances,
                                              GLint baseVertex,
                                              GLuint baseInstance)
{
    ASSERT(!getState().isTransformFeedbackActiveUnpaused());
    const bool arrays = type == gl::DrawElementsType::InvalidEnum;
    const auto *elementBuffer =
        arrays ? nullptr : getState().getVertexArray()->getElementArrayBuffer();
    const size_t indexBytes        = arrays ? 0 : size_t(count) * gl::GetDrawElementsTypeSize(type);
    const size_t clientBytes       = !arrays && !elementBuffer ? indexBytes : 0;
    constexpr size_t kCommandBytes = 5 * sizeof(uint32_t);
    mtl::BufferSlice packet;
    mLineLoopLastSegmentIndexBuffer.releaseInFlightBuffers(this);
    ANGLE_TRY(mLineLoopLastSegmentIndexBuffer.allocate(this, kCommandBytes + clientBytes, &packet));
    auto upload = packet.buffer()->mapWithOpt(this, false, true, packet.offset(),
                                              kCommandBytes + clientBytes);
    const std::array<uint32_t, 5> command = {
        static_cast<uint32_t>(count), static_cast<uint32_t>(instances ? instances : 1), 0,
        static_cast<uint32_t>(arrays ? first : baseVertex), baseInstance};
    std::memcpy(upload.data(), command.data(), kCommandBytes);
    if (clientBytes)
    {
        std::memcpy(upload.data() + kCommandBytes, indices, clientBytes);
    }
    packet.buffer()->unmap(this);
    ANGLE_TRY(mLineLoopLastSegmentIndexBuffer.commit(this));

    mtl::BufferRef source = packet.buffer();
    size_t offset         = packet.offset() + kCommandBytes;
    size_t available      = arrays ? size_t(count) : clientBytes;
    if (elementBuffer)
    {
        const auto *buffer = mtl::GetImpl(elementBuffer);
        source             = buffer->getCurrentBuffer();
        offset             = reinterpret_cast<uintptr_t>(indices);
        available = offset <= buffer->size() ? std::min(indexBytes, buffer->size() - offset) : 0;
    }
    mtl::BufferSlice converted;
    ANGLE_TRY(prepareIndexedIndirectConversion(mode, type, packet.buffer(), packet.offset(), source,
                                               available, &converted, offset));
    bool noOp = false;
    // Attribute streaming/conversion must see the original API range, not the
    // generated list. Transform feedback retains its existing dedicated path.
    ANGLE_TRY(setupDraw(context, first, count, instances, type, indices, false, &noOp));
    if (!noOp)
    {
        const MTLPrimitiveType primitive = mode == gl::PrimitiveMode::Points ? MTLPrimitiveTypePoint
                                           : gl::IsPolygonMode(mode) ? MTLPrimitiveTypeTriangle
                                                                     : MTLPrimitiveTypeLine;
        mRenderEncoder.drawIndexedIndirect(primitive, MTLIndexTypeUInt32, converted.buffer(),
                                           converted.offset() + 8 * sizeof(uint32_t),
                                           converted.buffer(), converted.offset());
    }
    return angle::Result::Continue;
}

angle::Result ContextMtl::prepareIndexedIndirectConversion(gl::PrimitiveMode mode,
                                                           gl::DrawElementsType type,
                                                           const mtl::BufferRef &arguments,
                                                           size_t argumentOffset,
                                                           const mtl::BufferRef &indices,
                                                           size_t indexBytes,
                                                           mtl::BufferSlice *converted,
                                                           size_t sourceByteOffset,
                                                           bool arrayCommand)
{
    const size_t indexSize =
        type == gl::DrawElementsType::InvalidEnum ? 0 : gl::GetDrawElementsTypeSize(type);
    const size_t capacity  = indexSize ? indexBytes / indexSize : indexBytes;
    const size_t expansion =
        mode == gl::PrimitiveMode::TriangleFan || mode == gl::PrimitiveMode::TriangleStrip ? 3
        : mode == gl::PrimitiveMode::LineLoop || mode == gl::PrimitiveMode::LineStrip      ? 2
                                                                                           : 1;
    ANGLE_CHECK(this, capacity <= (UINT32_MAX - 8u) / expansion,
                "Indirect primitive conversion exceeds the GPU index range", GL_OUT_OF_MEMORY);
    if (!mIndirectIndexConversionFunction)
    {
        mtl::TranslatedShaderInfo shader;
        shader.metalShaderSource =
            std::make_shared<const std::string>(mtl::kParallelIndexConversionShader);
        gl::InfoLog log;
        ANGLE_TRY(CreateMslShaderLib(this, log, &shader, {}));
        mIndirectIndexConversionFunction =
            angle::adoptObjCPtr([shader.metalLibrary.get() newFunctionWithName:@"main0"]);
        ANGLE_CHECK(this, mIndirectIndexConversionFunction, "Missing indirect primitive kernel",
                    GL_INVALID_OPERATION);
    }
    angle::ObjCPtr<id<MTLComputePipelineState>> pipeline;
    ANGLE_TRY(getPipelineCache().getComputePipeline(this, mIndirectIndexConversionFunction.get(),
                                                    &pipeline));
    // Eight header words, the converted indices, then the aligned uint4 scan tree.
    // Upper bounds come from the buffer size even when a GPU producer owns the count.
    constexpr size_t kWidth = 128;
    const auto groups       = [](size_t n) { return (n + kWidth - 1) / kWidth; };
    const bool restart      = indexSize != 0 && getState().isPrimitiveRestartEnabled();
    const size_t blocks     = std::max<size_t>(1, groups(capacity));
    const size_t treeStart  = 2 + (std::max<size_t>(1, capacity * expansion) + 3) / 4;
    size_t outputBytes      = treeStart * 16;
    if (restart)
    {
        for (size_t nodes = blocks; nodes > 1; nodes = groups(nodes))
        {
            outputBytes += nodes * 16;
        }
    }
    if (!mIndirectIndexConversionBuffer || mIndirectIndexConversionBuffer->size() < outputBytes)
    {
        ANGLE_TRY(mtl::Buffer::MakeBufferWithStorageMode(this, MTLStorageModePrivate, outputBytes,
                                                         &mIndirectIndexConversionBuffer));
    }
    *converted     = mtl::BufferSlice(mIndirectIndexConversionBuffer);
    uint32_t flags = 0;
    flags |= arrayCommand ? 8u : 0u;
    if (mExecutable->needsProvokingVertex(getState()))
    {
        flags |=
            getState().getProvokingVertex() == gl::ProvokingVertexConvention::LastVertexConvention
                ? 2u
                : 4u;
    }
    std::array<uint32_t, 11> params = {static_cast<uint32_t>(capacity),
                                       static_cast<uint32_t>(indexSize),
                                       gl::ToGLenum(mode),
                                       flags,
                                       static_cast<uint32_t>(sourceByteOffset),
                                       static_cast<uint32_t>(sourceByteOffset >> 32),
                                       static_cast<uint32_t>(treeStart),
                                       0,
                                       0,
                                       0,
                                       0};
    // End the previous render encoder before overwriting this scratch buffer.
    // Draws and conversions are ordered on the same queue, so MDI needs one
    // scratch allocation per context rather than one allocation per command.
    auto *encoder = getComputeCommandEncoder();
    encoder->setComputePipelineState(pipeline.get());
    encoder->setBuffer(arguments, argumentOffset, 0);
    encoder->setBufferForWrite(converted->buffer(), converted->offset(), 1);
    // A zero-sized source allocation still needs a non-null Metal argument.
    encoder->setBuffer(capacity ? indices : arguments, 0, 2);
    const auto dispatch = [&](size_t count) {
        encoder->setData(params, 3);
        encoder->dispatch(MTLSizeMake(count, 1, 1), MTLSizeMake(kWidth, 1, 1));
    };
    if (!restart)
    {
        // A grid-stride loop bounds launch cost for small indirect draws in large buffers.
        const size_t perPrimitive = mode == gl::PrimitiveMode::Triangles ? 3
                                    : mode == gl::PrimitiveMode::Lines   ? 2
                                                                         : 1;
        dispatch(std::clamp<size_t>(groups(capacity / perPrimitive), 1, 512));
    }
    else
    {
        // Serial Metal encoders order dispatches. Each pass reads the previous level
        // without ending the encoder or waiting for the GPU on the CPU.
        if (blocks > 1)
        {
            params[7] = 1;  // Summarize each block of original indices.
            dispatch(blocks);
            params[7] = 2;  // Scan the summaries within each successive level.
            for (size_t nodes = blocks; nodes > 1; nodes = groups(nodes))
            {
                params[9] = static_cast<uint32_t>(nodes);
                params[10] += 7;  // log2(kWidth)
                dispatch(groups(nodes));
                params[8] += static_cast<uint32_t>(nodes);
            }
        }
        params[7] = 3;  // Scatter each primitive to its ordered destination.
        dispatch(blocks);
    }
    return angle::Result::Continue;
}

angle::Result ContextMtl::prepareProceduralArrayDraw(gl::PrimitiveMode mode,
                                                     const mtl::BufferRef &arguments,
                                                     size_t argumentOffset,
                                                     mtl::BufferSlice *packet)
{
    if (!mProceduralArrayDrawFunction)
    {
        mtl::TranslatedShaderInfo shader;
        shader.metalShaderSource =
            std::make_shared<const std::string>(mtl::kProceduralArrayDrawShader);
        gl::InfoLog log;
        ANGLE_TRY(CreateMslShaderLib(this, log, &shader, {}));
        mProceduralArrayDrawFunction =
            angle::adoptObjCPtr([shader.metalLibrary.get() newFunctionWithName:@"main0"]);
        ANGLE_CHECK(this, mProceduralArrayDrawFunction, "Missing procedural array kernel",
                    GL_INVALID_OPERATION);
    }
    angle::ObjCPtr<id<MTLComputePipelineState>> pipeline;
    ANGLE_TRY(
        getPipelineCache().getComputePipeline(this, mProceduralArrayDrawFunction.get(), &pipeline));
    constexpr size_t bytes = 64;
    if (!mIndirectIndexConversionBuffer || mIndirectIndexConversionBuffer->size() < bytes)
    {
        ANGLE_TRY(mtl::Buffer::MakeBufferWithStorageMode(this, MTLStorageModePrivate, bytes,
                                                         &mIndirectIndexConversionBuffer));
    }
    *packet        = mtl::BufferSlice(mIndirectIndexConversionBuffer);
    uint32_t flags = 0;
    if (mExecutable->needsProvokingVertex(getState()))
    {
        flags =
            getState().getProvokingVertex() == gl::ProvokingVertexConvention::LastVertexConvention
                ? 2u
                : 4u;
    }
    const std::array<uint32_t, 2> params = {gl::ToGLenum(mode), flags};
    auto *encoder                        = getComputeCommandEncoder();
    encoder->setComputePipelineState(pipeline.get());
    encoder->setBuffer(arguments, argumentOffset, 0);
    encoder->setBufferForWrite(packet->buffer(), packet->offset(), 1);
    encoder->setData(params, 2);
    encoder->dispatch(MTLSizeMake(1, 1, 1), MTLSizeMake(1, 1, 1));
    return angle::Result::Continue;
}

angle::Result ContextMtl::drawArraysIndirect(const gl::Context *context,
                                             gl::PrimitiveMode mode,
                                             const void *indirect)
{
    if (nativeMeshGrid)
    {
        ASSERT(!indirect && nativeMeshGrid->indirect);
        return drawArrays(context, mode, 0, 3);
    }
    ANGLE_CHECK(
        this,
        !getState().isTransformFeedbackActiveUnpaused() && !context->hasAnyActiveClientAttrib(),
        "Array indirect draw requires buffer-backed attributes and inactive feedback",
        GL_INVALID_OPERATION);
    auto arguments = mtl::GetImpl(getState().getTargetBuffer(gl::BufferBinding::DrawIndirect))
                         ->getCurrentBuffer();
    size_t offset  = reinterpret_cast<uintptr_t>(indirect);
    const bool convert = mode == gl::PrimitiveMode::TriangleFan ||
                         mode == gl::PrimitiveMode::LineLoop ||
                         requiresIndexRewrite(getState(), mode);
    bool procedural = false;
    mtl::BufferSlice converted;
    if (convert)
    {
        // This is metadata only. Never inspect an indirect count or vertex value on the CPU.
        GLint64 limit   = std::numeric_limits<GLint64>::max();
        const auto *vao = getState().getVertexArray();
        for (size_t location : context->getActiveBufferedAttribsMask())
        {
            const auto &attribute = vao->getVertexAttributes()[location];
            const auto &binding   = vao->getVertexBindings()[attribute.bindingIndex];
            if (binding.getDivisor())
            {
                continue;
            }
            gl::VertexAttribute range(attribute.bindingIndex);
            range.format         = attribute.format;
            range.relativeOffset = attribute.relativeOffset;
            range.updateCachedElementLimit(
                binding, vao->getVertexArrayBuffer(attribute.bindingIndex)->getSize());
            limit = std::min(limit, std::max<GLint64>(0, range.getCachedElementLimit()));
        }
        procedural = limit == std::numeric_limits<GLint64>::max();
        if (procedural)
        {
            ANGLE_TRY(prepareProceduralArrayDraw(mode, arguments, offset, &converted));
        }
        else
        {
            ANGLE_TRY(prepareIndexedIndirectConversion(
                mode, gl::DrawElementsType::InvalidEnum, arguments, offset, arguments,
                static_cast<size_t>(limit), &converted, 0, true));
        }
        arguments = converted.buffer();
        offset    = converted.offset();
    }
    ANGLE_TRY(resyncDrawFramebufferIfNeeded(context));
    if (mCullAllPolygons && gl::IsPolygonMode(mode))
    {
        return angle::Result::Continue;
    }
    bool noOp = false;
    ANGLE_TRY(setupDraw(context, 0, 0, 1, gl::DrawElementsType::InvalidEnum, nullptr, false, &noOp,
                        procedural));
    if (!noOp)
    {
        const MTLPrimitiveType primitive =
            gl::IsPolygonMode(mode) ? MTLPrimitiveTypeTriangle : MTLPrimitiveTypeLine;
        if (procedural)
        {
            mRenderEncoder.setBuffer(gl::ShaderType::Vertex, arguments, offset + 32,
                                     mtl::kArrayDrawCommandBufferBindingIndex);
            mRenderEncoder.drawIndirect(primitive, arguments, offset);
        }
        else if (convert)
        {
            mRenderEncoder.drawIndexedIndirect(primitive, MTLIndexTypeUInt32, arguments,
                                               offset + 32, arguments, offset);
        }
        else
        {
            mRenderEncoder.drawIndirect(mtl::GetPrimitiveType(mode), arguments, offset);
        }
    }
    return checkCommandBufferError();
}

angle::Result ContextMtl::drawElementsIndirect(const gl::Context *context,
                                               gl::PrimitiveMode mode,
                                               gl::DrawElementsType type,
                                               const void *indirect)
{
    ANGLE_CHECK(
        this,
        !getState().isTransformFeedbackActiveUnpaused() && !context->hasAnyActiveClientAttrib(),
        "Indexed indirect draw requires buffer-backed attributes and inactive feedback",
        GL_INVALID_OPERATION);
    mtl::BufferRef arguments =
        mtl::GetImpl(getState().getTargetBuffer(gl::BufferBinding::DrawIndirect))
            ->getCurrentBuffer();
    size_t offset = reinterpret_cast<uintptr_t>(indirect);
    // Metal strip restart is always enabled. Promote valid UInt16 0xffff
    // indices to a list of UInt32 indices when GL restart is disabled too.
    const bool nativeStrip = mode == gl::PrimitiveMode::LineStrip ||
                             mode == gl::PrimitiveMode::TriangleStrip ||
                             mode == gl::PrimitiveMode::LineLoop;
    const bool convert =
        mode == gl::PrimitiveMode::TriangleFan || mode == gl::PrimitiveMode::LineLoop ||
        getState().isPrimitiveRestartEnabled() || requiresIndexRewrite(getState(), mode) ||
        (type == gl::DrawElementsType::UnsignedShort && nativeStrip);
    mtl::BufferSlice indexBuffer;
    gl::DrawElementsType nativeType;
    gl::PrimitiveMode nativeMode = mode;
    if (convert)
    {
        // Read the original byte/short/int representation so primitive restart
        // retains its GL sentinel before any index promotion.
        auto *source = mtl::GetImpl(getState().getVertexArray()->getElementArrayBuffer());
        mtl::BufferSlice converted;
        ANGLE_TRY(prepareIndexedIndirectConversion(
            mode, type, arguments, offset, source->getCurrentBuffer(), source->size(), &converted));
        arguments   = converted.buffer();
        offset      = converted.offset();
        indexBuffer = converted.subslice(8 * sizeof(uint32_t));
        nativeType  = gl::DrawElementsType::UnsignedInt;
        nativeMode  = mode == gl::PrimitiveMode::Points ? gl::PrimitiveMode::Points
                      : gl::IsPolygonMode(mode)         ? gl::PrimitiveMode::Triangles
                                                        : gl::PrimitiveMode::Lines;
    }
    else
    {
        ANGLE_TRY(mtl::GetImpl(getState().getVertexArray())
                      ->getIndexBufferForIndirect(context, type, &indexBuffer, &nativeType));
    }
    ANGLE_TRY(resyncDrawFramebufferIfNeeded(context));
    if (mCullAllPolygons && gl::IsPolygonMode(mode))
    {
        return angle::Result::Continue;
    }
    bool noOp = false;
    ANGLE_TRY(setupDraw(context, 0, 0, 1, type, nullptr, false, &noOp));
    if (!noOp)
    {
        mRenderEncoder.drawIndexedIndirect(mtl::GetPrimitiveType(nativeMode),
                                           mtl::GetIndexType(nativeType), indexBuffer.buffer(),
                                           indexBuffer.offset(), arguments, offset);
    }
    return checkCommandBufferError();
}

angle::Result ContextMtl::multiDrawArrays(const gl::Context *context,
                                          gl::PrimitiveMode mode,
                                          const GLint *firsts,
                                          const GLsizei *counts,
                                          GLsizei drawcount)
{
    return rx::MultiDrawArraysGeneral(this, context, mode, firsts, counts, drawcount);
}

angle::Result ContextMtl::multiDrawArraysInstanced(const gl::Context *context,
                                                   gl::PrimitiveMode mode,
                                                   const GLint *firsts,
                                                   const GLsizei *counts,
                                                   const GLsizei *instanceCounts,
                                                   GLsizei drawcount)
{
    return rx::MultiDrawArraysInstancedGeneral(this, context, mode, firsts, counts, instanceCounts,
                                               drawcount);
}

angle::Result ContextMtl::multiDrawArraysIndirect(const gl::Context *context,
                                                  gl::PrimitiveMode mode,
                                                  const void *indirect,
                                                  GLsizei drawcount,
                                                  GLsizei stride)
{
    return rx::MultiDrawArraysIndirectGeneral(this, context, mode, indirect, drawcount, stride);
}

angle::Result ContextMtl::multiDrawElements(const gl::Context *context,
                                            gl::PrimitiveMode mode,
                                            const GLsizei *counts,
                                            gl::DrawElementsType type,
                                            const GLvoid *const *indices,
                                            GLsizei drawcount)
{
    return rx::MultiDrawElementsGeneral(this, context, mode, counts, type, indices, drawcount);
}

angle::Result ContextMtl::multiDrawElementsInstanced(const gl::Context *context,
                                                     gl::PrimitiveMode mode,
                                                     const GLsizei *counts,
                                                     gl::DrawElementsType type,
                                                     const GLvoid *const *indices,
                                                     const GLsizei *instanceCounts,
                                                     GLsizei drawcount)
{
    return rx::MultiDrawElementsInstancedGeneral(this, context, mode, counts, type, indices,
                                                 instanceCounts, drawcount);
}

angle::Result ContextMtl::multiDrawElementsIndirect(const gl::Context *context,
                                                    gl::PrimitiveMode mode,
                                                    gl::DrawElementsType type,
                                                    const void *indirect,
                                                    GLsizei drawcount,
                                                    GLsizei stride)
{
    return rx::MultiDrawElementsIndirectGeneral(this, context, mode, type, indirect, drawcount,
                                                stride);
}

angle::Result ContextMtl::multiDrawArraysInstancedBaseInstance(const gl::Context *context,
                                                               gl::PrimitiveMode mode,
                                                               const GLint *firsts,
                                                               const GLsizei *counts,
                                                               const GLsizei *instanceCounts,
                                                               const GLuint *baseInstances,
                                                               GLsizei drawcount)
{
    return rx::MultiDrawArraysInstancedBaseInstanceGeneral(
        this, context, mode, firsts, counts, instanceCounts, baseInstances, drawcount);
}

angle::Result ContextMtl::multiDrawElementsInstancedBaseVertexBaseInstance(
    const gl::Context *context,
    gl::PrimitiveMode mode,
    const GLsizei *counts,
    gl::DrawElementsType type,
    const GLvoid *const *indices,
    const GLsizei *instanceCounts,
    const GLint *baseVertices,
    const GLuint *baseInstances,
    GLsizei drawcount)
{
    return rx::MultiDrawElementsInstancedBaseVertexBaseInstanceGeneral(
        this, context, mode, counts, type, indices, instanceCounts, baseVertices, baseInstances,
        drawcount);
}

// Device loss
gl::GraphicsResetStatus ContextMtl::getResetStatus()
{
    if (mContextLost)
    {
        return gl::GraphicsResetStatus::UnknownContextReset;
    }
    return gl::GraphicsResetStatus::NoError;
}

// EXT_debug_marker
angle::Result ContextMtl::insertEventMarker(GLsizei length, const char *marker)
{
    mCmdBuffer.insertDebugSignpost(std::string(marker, length));
    return checkCommandBufferError();
}

angle::Result ContextMtl::pushGroupMarker(GLsizei length, const char *marker)
{
    mCmdBuffer.pushDebugGroup(std::string(marker, length));
    return checkCommandBufferError();
}

angle::Result ContextMtl::popGroupMarker()
{
    mCmdBuffer.popDebugGroup();
    return checkCommandBufferError();
}

// KHR_debug
angle::Result ContextMtl::pushDebugGroup(const gl::Context *context,
                                         GLenum source,
                                         GLuint id,
                                         const std::string &message)
{
    return checkCommandBufferError();
}

angle::Result ContextMtl::popDebugGroup(const gl::Context *context)
{
    return checkCommandBufferError();
}

void ContextMtl::updateIncompatibleAttachments(const gl::State &glState)
{
    const gl::ProgramExecutable *programExecutable = glState.getProgramExecutable();
    gl::Framebuffer *drawFramebuffer               = glState.getDrawFramebuffer();
    if (programExecutable == nullptr || drawFramebuffer == nullptr)
    {
        mIncompatibleAttachments.reset();
        return;
    }

    // Cache a mask of incompatible attachments ignoring unused outputs and disabled draw buffers.
    mIncompatibleAttachments =
        gl::GetComponentTypeMaskDiff(drawFramebuffer->getDrawBufferTypeMask(),
                                     programExecutable->getFragmentOutputsTypeMask()) &
        drawFramebuffer->getDrawBufferMask() & programExecutable->getActiveOutputVariablesMask();
}

// State sync with dirty bits.
angle::Result ContextMtl::syncState(const gl::Context *context,
                                    const gl::state::DirtyBits dirtyBits,
                                    const gl::state::DirtyBits bitMask,
                                    const gl::state::ExtendedDirtyBits extendedDirtyBits,
                                    const gl::state::ExtendedDirtyBits extendedBitMask,
                                    gl::Command command)
{
    const gl::State &glState = context->getState();

    // Metal's blend state is set at once, while ANGLE tracks separate dirty
    // bits: ENABLED, FUNCS, and EQUATIONS. Merge all three of them to the first one.
    // PS: these can not be statically initialized on some architectures as there is
    // no constuctor for DirtyBits that takes an int (which becomes BitSetArray<64>).
    gl::state::DirtyBits checkBlendBitsMask;
    checkBlendBitsMask.set(gl::state::DIRTY_BIT_BLEND_ENABLED);
    checkBlendBitsMask.set(gl::state::DIRTY_BIT_BLEND_FUNCS);
    checkBlendBitsMask.set(gl::state::DIRTY_BIT_BLEND_EQUATIONS);
    gl::state::DirtyBits resetBlendBitsMask;
    resetBlendBitsMask.set(gl::state::DIRTY_BIT_BLEND_FUNCS);
    resetBlendBitsMask.set(gl::state::DIRTY_BIT_BLEND_EQUATIONS);

    gl::state::DirtyBits mergedDirtyBits = gl::state::DirtyBits(dirtyBits) & ~resetBlendBitsMask;
    mergedDirtyBits.set(gl::state::DIRTY_BIT_BLEND_ENABLED, (dirtyBits & checkBlendBitsMask).any());

    for (auto iter = mergedDirtyBits.begin(), endIter = mergedDirtyBits.end(); iter != endIter;
         ++iter)
    {
        size_t dirtyBit = *iter;
        switch (dirtyBit)
        {
            case gl::state::DIRTY_BIT_SCISSOR_TEST_ENABLED:
            case gl::state::DIRTY_BIT_SCISSOR:
                updateScissor(glState);
                break;
            case gl::state::DIRTY_BIT_VIEWPORT:
            {
                FramebufferMtl *framebufferMtl = mtl::GetImpl(glState.getDrawFramebuffer());
                updateViewport(framebufferMtl, glState.getViewport(), glState.getNearPlane(),
                               glState.getFarPlane());
                // Update the scissor, which will be constrained to the viewport
                updateScissor(glState);
                break;
            }
            case gl::state::DIRTY_BIT_DEPTH_RANGE:
                updateDepthRange(glState.getNearPlane(), glState.getFarPlane());
                break;
            case gl::state::DIRTY_BIT_BLEND_COLOR:
                mDirtyBits.set(DIRTY_BIT_BLEND_COLOR);
                break;
            case gl::state::DIRTY_BIT_BLEND_ENABLED:
                updateBlendDescArray(glState.getBlendStateExt());
                break;
            case gl::state::DIRTY_BIT_COLOR_MASK:
            {
                const gl::BlendStateExt &blendStateExt = glState.getBlendStateExt();
                size_t i                               = 0;
                for (; i < blendStateExt.getDrawBufferCount(); i++)
                {
                    mBlendDescArray[i].updateWriteMask(blendStateExt.getColorMaskIndexed(i));
                    mWriteMaskArray[i] = static_cast<uint8_t>(mBlendDescArray[i].getWriteMask());
                }
                for (; i < mBlendDescArray.size(); i++)
                {
                    mBlendDescArray[i].updateWriteMask(0);
                    mWriteMaskArray[i] = static_cast<uint8_t>(mBlendDescArray[i].getWriteMask());
                }
                invalidateRenderPipeline();
                break;
            }
            case gl::state::DIRTY_BIT_SAMPLE_ALPHA_TO_COVERAGE_ENABLED:
                if (getDisplay()->getFeatures().emulateAlphaToCoverage.enabled)
                {
                    invalidateDriverUniforms();
                }
                else
                {
                    invalidateRenderPipeline();
                }
                break;
            case gl::state::DIRTY_BIT_SAMPLE_COVERAGE_ENABLED:
            case gl::state::DIRTY_BIT_SAMPLE_COVERAGE:
            case gl::state::DIRTY_BIT_SAMPLE_MASK_ENABLED:
            case gl::state::DIRTY_BIT_SAMPLE_MASK:
                invalidateDriverUniforms();
                break;
            case gl::state::DIRTY_BIT_DEPTH_TEST_ENABLED:
                mDepthStencilDesc.updateDepthTestEnabled(glState.getDepthStencilState());
                mDirtyBits.set(DIRTY_BIT_DEPTH_STENCIL_DESC);
                break;
            case gl::state::DIRTY_BIT_DEPTH_FUNC:
                mDepthStencilDesc.updateDepthCompareFunc(glState.getDepthStencilState());
                mDirtyBits.set(DIRTY_BIT_DEPTH_STENCIL_DESC);
                break;
            case gl::state::DIRTY_BIT_DEPTH_MASK:
                mDepthStencilDesc.updateDepthWriteEnabled(glState.getDepthStencilState());
                mDirtyBits.set(DIRTY_BIT_DEPTH_STENCIL_DESC);
                break;
            case gl::state::DIRTY_BIT_STENCIL_TEST_ENABLED:
                mDepthStencilDesc.updateStencilTestEnabled(glState.getDepthStencilState());
                mDirtyBits.set(DIRTY_BIT_DEPTH_STENCIL_DESC);
                break;
            case gl::state::DIRTY_BIT_STENCIL_FUNCS_FRONT:
                mDepthStencilDesc.updateStencilFrontFuncs(glState.getDepthStencilState());
                mStencilRefFront = glState.getStencilRef();  // clamped on the frontend
                mDirtyBits.set(DIRTY_BIT_DEPTH_STENCIL_DESC);
                mDirtyBits.set(DIRTY_BIT_STENCIL_REF);
                break;
            case gl::state::DIRTY_BIT_STENCIL_FUNCS_BACK:
                mDepthStencilDesc.updateStencilBackFuncs(glState.getDepthStencilState());
                mStencilRefBack = glState.getStencilBackRef();  // clamped on the frontend
                mDirtyBits.set(DIRTY_BIT_DEPTH_STENCIL_DESC);
                mDirtyBits.set(DIRTY_BIT_STENCIL_REF);
                break;
            case gl::state::DIRTY_BIT_STENCIL_OPS_FRONT:
                mDepthStencilDesc.updateStencilFrontOps(glState.getDepthStencilState());
                mDirtyBits.set(DIRTY_BIT_DEPTH_STENCIL_DESC);
                break;
            case gl::state::DIRTY_BIT_STENCIL_OPS_BACK:
                mDepthStencilDesc.updateStencilBackOps(glState.getDepthStencilState());
                mDirtyBits.set(DIRTY_BIT_DEPTH_STENCIL_DESC);
                break;
            case gl::state::DIRTY_BIT_STENCIL_WRITEMASK_FRONT:
                mDepthStencilDesc.updateStencilFrontWriteMask(glState.getDepthStencilState());
                mDirtyBits.set(DIRTY_BIT_DEPTH_STENCIL_DESC);
                break;
            case gl::state::DIRTY_BIT_STENCIL_WRITEMASK_BACK:
                mDepthStencilDesc.updateStencilBackWriteMask(glState.getDepthStencilState());
                mDirtyBits.set(DIRTY_BIT_DEPTH_STENCIL_DESC);
                break;
            case gl::state::DIRTY_BIT_CULL_FACE_ENABLED:
            case gl::state::DIRTY_BIT_CULL_FACE:
                updateCullMode(glState);
                break;
            case gl::state::DIRTY_BIT_FRONT_FACE:
                updateFrontFace(glState);
                break;
            case gl::state::DIRTY_BIT_POLYGON_OFFSET_FILL_ENABLED:
            case gl::state::DIRTY_BIT_POLYGON_OFFSET:
                mDirtyBits.set(DIRTY_BIT_DEPTH_BIAS);
                break;
            case gl::state::DIRTY_BIT_RASTERIZER_DISCARD_ENABLED:
                mDirtyBits.set(DIRTY_BIT_RASTERIZER_DISCARD);
                break;
            case gl::state::DIRTY_BIT_LINE_WIDTH:
                // Do nothing
                break;
            case gl::state::DIRTY_BIT_PRIMITIVE_RESTART_ENABLED:
                // NOTE(hqle): ES 3.0 feature.
                break;
            case gl::state::DIRTY_BIT_CLEAR_COLOR:
                mClearColor = mtl::ClearColorValue(
                    glState.getColorClearValue().red, glState.getColorClearValue().green,
                    glState.getColorClearValue().blue, glState.getColorClearValue().alpha);
                break;
            case gl::state::DIRTY_BIT_CLEAR_DEPTH:
                break;
            case gl::state::DIRTY_BIT_CLEAR_STENCIL:
                mClearStencil = glState.getStencilClearValue() & mtl::kStencilMaskAll;
                break;
            case gl::state::DIRTY_BIT_UNPACK_STATE:
                // This is a no-op, its only important to use the right unpack state when we do
                // setImage or setSubImage in TextureMtl, which is plumbed through the frontend call
                break;
            case gl::state::DIRTY_BIT_UNPACK_BUFFER_BINDING:
                break;
            case gl::state::DIRTY_BIT_PACK_STATE:
                // This is a no-op, its only important to use the right pack state when we do
                // call readPixels later on.
                break;
            case gl::state::DIRTY_BIT_PACK_BUFFER_BINDING:
                break;
            case gl::state::DIRTY_BIT_DITHER_ENABLED:
                break;
            case gl::state::DIRTY_BIT_READ_FRAMEBUFFER_BINDING:
                break;
            case gl::state::DIRTY_BIT_DRAW_FRAMEBUFFER_BINDING:
                updateIncompatibleAttachments(glState);
                updateDrawFrameBufferBinding(context);
                break;
            case gl::state::DIRTY_BIT_RENDERBUFFER_BINDING:
                break;
            case gl::state::DIRTY_BIT_VERTEX_ARRAY_BINDING:
                updateVertexArray(context);
                break;
            case gl::state::DIRTY_BIT_DRAW_INDIRECT_BUFFER_BINDING:
                break;
            case gl::state::DIRTY_BIT_DISPATCH_INDIRECT_BUFFER_BINDING:
                break;
            case gl::state::DIRTY_BIT_PROGRAM_BINDING:
                static_assert(
                    gl::state::DIRTY_BIT_PROGRAM_EXECUTABLE > gl::state::DIRTY_BIT_PROGRAM_BINDING,
                    "Dirty bit order");
                iter.setLaterBit(gl::state::DIRTY_BIT_PROGRAM_EXECUTABLE);
                break;
            case gl::state::DIRTY_BIT_PROGRAM_EXECUTABLE:
            {
                updateIncompatibleAttachments(glState);
                const gl::ProgramExecutable *executable = mState.getProgramExecutable();
                ASSERT(executable);
                mExecutable = mtl::GetImpl(executable);
                updateProgramExecutable(context);
                break;
            }
            case gl::state::DIRTY_BIT_TEXTURE_BINDINGS:
                invalidateCurrentTextures();
                break;
            case gl::state::DIRTY_BIT_SAMPLER_BINDINGS:
                invalidateCurrentTextures();
                break;
            case gl::state::DIRTY_BIT_TRANSFORM_FEEDBACK_BINDING:
                // Nothing to do.
                break;
            case gl::state::DIRTY_BIT_SHADER_STORAGE_BUFFER_BINDING:
                // NOTE(hqle): ES 3.0 feature.
                break;
            case gl::state::DIRTY_BIT_UNIFORM_BUFFER_BINDINGS:
                mDirtyBits.set(DIRTY_BIT_UNIFORM_BUFFERS_BINDING);
                break;
            case gl::state::DIRTY_BIT_ATOMIC_COUNTER_BUFFER_BINDING:
                break;
            case gl::state::DIRTY_BIT_IMAGE_BINDINGS:
                // NOTE(hqle): properly handle GLSL images.
                invalidateCurrentTextures();
                break;
            case gl::state::DIRTY_BIT_MULTISAMPLING:
                // NOTE(hqle): MSAA on/off.
                break;
            case gl::state::DIRTY_BIT_SAMPLE_ALPHA_TO_ONE:
                // NOTE(hqle): this is part of EXT_multisample_compatibility.
                // NOTE(hqle): MSAA feature.
                break;
            case gl::state::DIRTY_BIT_FRAMEBUFFER_SRGB_WRITE_CONTROL_MODE:
                break;
            case gl::state::DIRTY_BIT_CURRENT_VALUES:
            {
                invalidateDefaultAttributes(glState.getAndResetDirtyCurrentValues());
                break;
            }
            case gl::state::DIRTY_BIT_PROVOKING_VERTEX:
                break;
            case gl::state::DIRTY_BIT_CLIP_CONTROL:
                updateFrontFace(glState);
                invalidateDriverUniforms();
                break;
            case gl::state::DIRTY_BIT_EXTENDED:
                updateExtendedState(glState, extendedDirtyBits);
                break;
            case gl::state::DIRTY_BIT_SAMPLE_SHADING:
                // Nothing to do until OES_sample_shading is implemented.
                break;
            case gl::state::DIRTY_BIT_PATCH_VERTICES:
                // Nothing to do until EXT_tessellation_shader is implemented.
                break;
            default:
                UNREACHABLE();
                break;
        }
    }

    return angle::Result::Continue;
}

void ContextMtl::updateExtendedState(const gl::State &glState,
                                     const gl::state::ExtendedDirtyBits extendedDirtyBits)
{
    for (size_t extendedDirtyBit : extendedDirtyBits)
    {
        switch (extendedDirtyBit)
        {
            case gl::state::EXTENDED_DIRTY_BIT_CLIP_DISTANCES:
                invalidateDriverUniforms();
                break;
            case gl::state::EXTENDED_DIRTY_BIT_DEPTH_CLAMP_ENABLED:
                mDirtyBits.set(DIRTY_BIT_DEPTH_CLIP_MODE);
                break;
            case gl::state::EXTENDED_DIRTY_BIT_POLYGON_MODE:
                mDirtyBits.set(DIRTY_BIT_FILL_MODE);
                mDirtyBits.set(DIRTY_BIT_DEPTH_BIAS);
                break;
            case gl::state::EXTENDED_DIRTY_BIT_POLYGON_OFFSET_LINE_ENABLED:
                mDirtyBits.set(DIRTY_BIT_DEPTH_BIAS);
                break;
            default:
                break;
        }
    }
}

// Disjoint timer queries
GLint ContextMtl::getGPUDisjoint()
{
    // Implementation currently is not affected by this.
    return 0;
}

GLint64 ContextMtl::getTimestamp()
{
    // Timestamps are currently unsupported. An implementation
    // strategy is written up in anglebug.com/42266300 if they're needed
    // in the future.
    return 0;
}

// Context switching
angle::Result ContextMtl::onMakeCurrent(const gl::Context *context)
{
    invalidateState(context);
    gl::Query *query = mState.getActiveQuery(gl::QueryType::TimeElapsed);
    if (query)
    {
        GetImplAs<QueryMtl>(query)->onContextMakeCurrent(context);
    }
    mBufferManager.incrementNumContextSwitches();
    return checkCommandBufferError();
}
angle::Result ContextMtl::onUnMakeCurrent(const gl::Context *context)
{
    flushCommandBuffer(mtl::WaitUntilScheduled);
    // Note: this 2nd flush is needed because if there is a query in progress
    // then during flush, new command buffers are allocated that also need
    // to be flushed. This is a temporary fix and we should probably refactor
    // this later. See TODO(anglebug.com/42265611)
    flushCommandBuffer(mtl::WaitUntilScheduled);
    gl::Query *query = mState.getActiveQuery(gl::QueryType::TimeElapsed);
    if (query)
    {
        GetImplAs<QueryMtl>(query)->onContextUnMakeCurrent(context);
    }
    return checkCommandBufferError();
}

// Native capabilities, unmodified by gl::Context.
gl::Caps ContextMtl::getNativeCaps() const
{
    return getDisplay()->getNativeCaps();
}
const gl::TextureCapsMap &ContextMtl::getNativeTextureCaps() const
{
    return getDisplay()->getNativeTextureCaps();
}
const gl::Extensions &ContextMtl::getNativeExtensions() const
{
    return getDisplay()->getNativeExtensions();
}
const gl::Limitations &ContextMtl::getNativeLimitations() const
{
    return getDisplay()->getNativeLimitations();
}
const ShPixelLocalStorageOptions &ContextMtl::getNativePixelLocalStorageOptions() const
{
    return getDisplay()->getNativePixelLocalStorageOptions();
}

// Shader creation
CompilerImpl *ContextMtl::createCompiler()
{
    return new CompilerMtl();
}
ShaderImpl *ContextMtl::createShader(const gl::ShaderState &state)
{
    return new ShaderMtl(state);
}
ProgramImpl *ContextMtl::createProgram(const gl::ProgramState &state)
{
    return new ProgramMtl(state);
}

ProgramExecutableImpl *ContextMtl::createProgramExecutable(const gl::ProgramExecutable *executable)
{
    return new ProgramExecutableMtl(executable);
}

// Framebuffer creation
FramebufferImpl *ContextMtl::createFramebuffer(const gl::FramebufferState &state)
{
    return new FramebufferMtl(state, this, /* flipY */ false);
}

// Texture creation
TextureImpl *ContextMtl::createTexture(const gl::TextureState &state)
{
    return new TextureMtl(state);
}

// Renderbuffer creation
RenderbufferImpl *ContextMtl::createRenderbuffer(const gl::RenderbufferState &state)
{
    return new RenderbufferMtl(state);
}

// Buffer creation
BufferImpl *ContextMtl::createBuffer(const gl::BufferState &state)
{
    return new BufferMtl(state);
}

// Vertex Array creation
VertexArrayImpl *ContextMtl::createVertexArray(const gl::VertexArrayState &state,
                                               const gl::VertexArrayBuffers &vertexArrayBuffers)
{
    return new VertexArrayMtl(state, vertexArrayBuffers, this);
}

// Query and Fence creation
QueryImpl *ContextMtl::createQuery(gl::QueryType type)
{
    return new QueryMtl(type);
}
FenceNVImpl *ContextMtl::createFenceNV()
{
    return new FenceNVMtl();
}
SyncImpl *ContextMtl::createSync()
{
    return new SyncMtl();
}

// Transform Feedback creation
TransformFeedbackImpl *ContextMtl::createTransformFeedback(const gl::TransformFeedbackState &state)
{
    // NOTE(hqle): ES 3.0
    return new TransformFeedbackMtl(state);
}

// Sampler object creation
SamplerImpl *ContextMtl::createSampler(const gl::SamplerState &state)
{
    return new SamplerMtl(state);
}

// Program Pipeline object creation
ProgramPipelineImpl *ContextMtl::createProgramPipeline(const gl::ProgramPipelineState &data)
{
    return new ProgramPipelineMtl(data);
}

AccelerationStructureImpl *ContextMtl::createAccelerationStructure()
{
    return new AccelerationStructureMtl();
}

mtl::CommandBuffer &ContextMtl::getNativeCommandBuffer()
{
    endEncoding(true);
    ensureCommandBufferReady();
    return mCmdBuffer;
}

// Memory object creation.
MemoryObjectImpl *ContextMtl::createMemoryObject()
{
    UNIMPLEMENTED();
    return nullptr;
}

// Semaphore creation.
SemaphoreImpl *ContextMtl::createSemaphore()
{
    UNIMPLEMENTED();
    return nullptr;
}

angle::Result ContextMtl::dispatchCompute(const gl::Context *context,
                                          GLuint numGroupsX,
                                          GLuint numGroupsY,
                                          GLuint numGroupsZ)
{
    const auto *computeProgram = GetComputeProgramExecutable(context->getState());
    auto *executable           = mtl::GetImpl(computeProgram);
    mtl::ComputeCommandEncoder *encoder;
    ANGLE_TRY(executable->setupDispatch(context, &encoder));
    const auto &size = computeProgram->getComputeShaderLocalSize();
    encoder->dispatch(MTLSizeMake(numGroupsX, numGroupsY, numGroupsZ),
                      MTLSizeMake(size[0], size[1], size[2]));
    return checkCommandBufferError();
}
angle::Result ContextMtl::dispatchComputeIndirect(const gl::Context *context, GLintptr indirect)
{
    const auto *computeProgram = GetComputeProgramExecutable(context->getState());
    auto *executable           = mtl::GetImpl(computeProgram);
    mtl::ComputeCommandEncoder *encoder;
    ANGLE_TRY(executable->setupDispatch(context, &encoder));
    const auto &size   = computeProgram->getComputeShaderLocalSize();
    gl::Buffer *buffer = context->getState().getTargetBuffer(gl::BufferBinding::DispatchIndirect);
    encoder->dispatchIndirect(mtl::GetImpl(buffer)->getCurrentBuffer(),
                              static_cast<size_t>(indirect),
                              MTLSizeMake(size[0], size[1], size[2]));
    return checkCommandBufferError();
}

angle::Result ContextMtl::memoryBarrier(const gl::Context *context, GLbitfield barriers)
{
    if (barriers == 0)
    {
        return checkCommandBufferError();
    }
    if (context->getClientVersion() >= gl::Version{3, 1})
    {
        // Ending encoders preserves render targets and orders tracked device
        // resources on the existing queue. No command-buffer wait or CPU readback.
        endEncoding(true);
        return checkCommandBufferError();
    }
    MTLBarrierScope scope;
    switch (barriers)
    {
        case GL_ALL_BARRIER_BITS:
            scope = MTLBarrierScopeTextures | MTLBarrierScopeBuffers;
#if TARGET_OS_OSX || TARGET_OS_MACCATALYST
            if (getDisplay()->hasFragmentMemoryBarriers())
            {
                scope |= MTLBarrierScopeRenderTargets;
            }
#endif
            break;
        case GL_SHADER_IMAGE_ACCESS_BARRIER_BIT:
            scope = MTLBarrierScopeTextures;
#if TARGET_OS_OSX || TARGET_OS_MACCATALYST
            if (getDisplay()->hasFragmentMemoryBarriers())
            {
                // SHADER_IMAGE_ACCESS_BARRIER_BIT (and SHADER_STORAGE_BARRIER_BIT) require that all
                // prior types of accesses are finished before writes to the resource. Since this is
                // the case, we also have to include render targets in our barrier to ensure any
                // rendering completes before an imageLoad().
                //
                // NOTE: Apple Silicon doesn't support MTLBarrierScopeRenderTargets. This seems to
                // work anyway though, and on that hardware we use programmable blending for pixel
                // local storage instead of read_write textures anyway.
                scope |= MTLBarrierScopeRenderTargets;
            }
#endif
            break;
        default:
            UNIMPLEMENTED();
            return angle::Result::Stop;
    }
    // The GL API doesn't provide a distinction between different shader stages.
    // ES 3.0 doesn't have compute.
    MTLRenderStages stages = MTLRenderStageVertex;
    if (getDisplay()->hasFragmentMemoryBarriers())
    {
        stages |= MTLRenderStageFragment;
    }
    mRenderEncoder.memoryBarrier(scope, stages, stages);
    return checkCommandBufferError();
}

angle::Result ContextMtl::memoryBarrierByRegion(const gl::Context *context, GLbitfield barriers)
{
    // A full barrier is a valid conservative implementation of the regional one.
    return memoryBarrier(context, barriers);
}

// override mtl::ErrorHandler
void ContextMtl::handleError(GLenum glErrorCode,
                             const char *message,
                             const char *file,
                             const char *function,
                             unsigned int line)
{
    mErrors->handleError(glErrorCode, message, file, function, line);
}

void ContextMtl::invalidateState(const gl::Context *context)
{
    mDirtyBits.set();

    invalidateDefaultAttributes(context->getActiveDefaultAttribsMask());
}

void ContextMtl::invalidateDefaultAttribute(size_t attribIndex)
{
    mDirtyDefaultAttribsMask.set(attribIndex);
    mDirtyBits.set(DIRTY_BIT_DEFAULT_ATTRIBS);
}

void ContextMtl::invalidateDefaultAttributes(const gl::AttributesMask &dirtyMask)
{
    if (dirtyMask.any())
    {
        mDirtyDefaultAttribsMask |= dirtyMask;
        mDirtyBits.set(DIRTY_BIT_DEFAULT_ATTRIBS);
    }

    // TODO(anglebug.com/40096755): determine how to merge this.
#if 0
    if (getDisplay()->getFeatures().hasExplicitMemBarrier.enabled)
    {
        const gl::ProgramExecutable *executable = mState.getProgramExecutable();
        ASSERT(executable);
        ASSERT(executable->hasTransformFeedbackOutput() || mState.isTransformFeedbackActive());
        TransformFeedbackMtl *transformFeedbackMtl = mtl::GetImpl(mState.getCurrentTransformFeedback());
        size_t bufferCount                         = executable->getTransformFeedbackBufferCount();
        const gl::TransformFeedbackBuffersArray<BufferMtl *> &bufferHandles =
            transformFeedbackMtl->getBufferHandles();
        for (size_t i = 0; i < bufferCount; i++)
        {
            const mtl::BufferRef & constBufferRef = bufferHandles[i]->getCurrentBuffer();
            mRenderEncoder.memoryBarrierWithResource(constBufferRef, mtl::kRenderStageVertex, mtl::kRenderStageVertex);
        }
    }
    else
    {
        //End the command encoder, so any Transform Feedback changes are available to subsequent draw calls.
        endEncoding(false);
    }
#endif
}

void ContextMtl::invalidateCurrentTextures()
{
    mDirtyBits.set(DIRTY_BIT_TEXTURES);
}

void ContextMtl::invalidateDriverUniforms()
{
    mDirtyBits.set(DIRTY_BIT_DRIVER_UNIFORMS);
}

void ContextMtl::invalidateRenderPipeline()
{
    mDirtyBits.set(DIRTY_BIT_RENDER_PIPELINE);
}

const mtl::ClearColorValue &ContextMtl::getClearColorValue() const
{
    return mClearColor;
}
const mtl::WriteMaskArray &ContextMtl::getWriteMaskArray() const
{
    return mWriteMaskArray;
}
float ContextMtl::getClearDepthValue() const
{
    return getState().getDepthClearValue();
}
uint32_t ContextMtl::getClearStencilValue() const
{
    return mClearStencil;
}
uint32_t ContextMtl::getStencilMask() const
{
    return getState().getDepthStencilState().stencilWritemask & mtl::kStencilMaskAll;
}

bool ContextMtl::getDepthMask() const
{
    return getState().getDepthStencilState().depthMask;
}

const mtl::Format &ContextMtl::getPixelFormat(angle::FormatID angleFormatId) const
{
    return getDisplay()->getPixelFormat(angleFormatId);
}

// See mtl::FormatTable::getVertexFormat()
const mtl::VertexFormat &ContextMtl::getVertexFormat(angle::FormatID angleFormatId,
                                                     bool tightlyPacked) const
{
    return getDisplay()->getVertexFormat(angleFormatId, tightlyPacked);
}

const mtl::FormatCaps &ContextMtl::getNativeFormatCaps(MTLPixelFormat mtlFormat) const
{
    return getDisplay()->getNativeFormatCaps(mtlFormat);
}

angle::Result ContextMtl::getIncompleteTexture(const gl::Context *context,
                                               gl::TextureType type,
                                               gl::SamplerFormat format,
                                               gl::Texture **textureOut)
{
    return mIncompleteTextures.getIncompleteTexture(context, type, format, nullptr, textureOut);
}

void ContextMtl::endBlitAndComputeEncoding()
{
    if (mBlitEncoder.valid())
    {
        mBlitEncoder.endEncoding();
    }

    if (mComputeEncoder.valid())
    {
        mComputeEncoder.endEncoding();
        mProvokingVertexHelper.releaseInFlightBuffers(this);
    }
}

void ContextMtl::endEncoding(bool forceSaveRenderPassContent)
{
    endBlitAndComputeEncoding();

    if (mRenderEncoder.valid())
    {
        if (forceSaveRenderPassContent)
        {
            // Save the work in progress.
            mRenderEncoder.setStoreAction(MTLStoreActionStore);
        }

        disableActiveOcclusionQueryInRenderPass();

        mOcclusionQueryPool.prepareRenderPassVisibilityPoolBuffer(this);

        mRenderEncoder.endEncoding();

        mOcclusionQueryPool.resolveVisibilityResults(this);

        // End blit encoder after render encoder, as occlusion query pool might create a
        // blit encoder to resolve the visibility results.
        if (mBlitEncoder.valid())
        {
            mBlitEncoder.endEncoding();
        }
    }
}

void ContextMtl::flushCommandBuffer(mtl::CommandBufferFinishOperation operation)
{
    mRenderPassesSinceFlush = 0;
    if (mCmdBuffer.ready())
    {
        endEncoding(true);
        mCmdBuffer.commit(operation);
        mBufferManager.incrementNumCommandBufferCommits();
    }
    else
    {
        mCmdBuffer.wait(operation);
    }
}

void ContextMtl::flushCommandBufferIfNeeded()
{
    if (mRenderPassesSinceFlush >= mtl::kMaxRenderPassesPerCommandBuffer ||
        mCmdBuffer.needsFlushForDrawCallLimits())
    {
        // Ensure that we don't accumulate too many unflushed render passes. Don't wait until they
        // are submitted, other components handle backpressure so don't create uneccessary CPU/GPU
        // synchronization.
        flushCommandBuffer(mtl::NoWait);
    }
}

void ContextMtl::present(const gl::Context *context, id<CAMetalDrawable> presentationDrawable)
{
    ensureCommandBufferReady();

    FramebufferMtl *currentframebuffer = mtl::GetImpl(getState().getDrawFramebuffer());
    if (currentframebuffer)
    {
        currentframebuffer->onFrameEnd(context);
    }

    endEncoding(false);
    mCmdBuffer.present(presentationDrawable);
    mCmdBuffer.commit(mtl::NoWait);
    mRenderPassesSinceFlush = 0;
}

angle::Result ContextMtl::finishCommandBuffer()
{
    flushCommandBuffer(mtl::WaitUntilFinished);
    return checkCommandBufferError();
}

void ContextMtl::addCommandBufferScheduledCallback(std::function<void()> callback)
{
    mCmdBuffer.cmdQueue().addCommandBufferScheduledCallback(mCmdBuffer.getQueueSerial(),
                                                            std::move(callback));
}

bool ContextMtl::hasStartedRenderPass(const mtl::RenderPassDesc &desc)
{
    return mRenderEncoder.valid() &&
           mRenderEncoder.renderPassDesc().equalIgnoreLoadStoreOptions(desc);
}

bool ContextMtl::isCurrentRenderEncoderSerial(uint64_t serial)
{
    if (!mRenderEncoder.valid())
    {
        return false;
    }

    return serial == mRenderEncoder.getSerial();
}

// Get current render encoder
mtl::RenderCommandEncoder *ContextMtl::getRenderCommandEncoder()
{
    if (!mRenderEncoder.valid())
    {
        return nullptr;
    }

    return &mRenderEncoder;
}

mtl::RenderCommandEncoder *ContextMtl::getRenderPassCommandEncoder(const mtl::RenderPassDesc &desc)
{
    if (hasStartedRenderPass(desc))
    {
        return &mRenderEncoder;
    }

    endEncoding(false);
    flushCommandBufferIfNeeded();
    ensureCommandBufferReady();
    ++mRenderPassesSinceFlush;

    // Need to re-apply everything on next draw call.
    mDirtyBits.set();

    const mtl::ContextDevice &metalDevice = getMetalDevice();
    if (mtl::DeviceHasMaximumRenderTargetSize(metalDevice))
    {
        NSUInteger maxSize = mtl::GetMaxRenderTargetSizeForDeviceInBytes(metalDevice);
        NSUInteger renderTargetSize =
            ComputeTotalSizeUsedForMTLRenderPassDescriptor(desc, this, metalDevice);
        if (renderTargetSize > maxSize)
        {
            std::stringstream errorStream;
            errorStream << "This set of render targets requires " << renderTargetSize
                        << " bytes of pixel storage. This device supports " << maxSize << " bytes.";
            handleError(GL_INVALID_OPERATION, errorStream.str().c_str(), __FILE__, ANGLE_FUNCTION,
                        __LINE__);
            return nullptr;
        }
    }
    return &mRenderEncoder.restart(desc, getNativeCaps().maxColorAttachments);
}

// Utilities to quickly create render command encoder to a specific texture:
// The previous content of texture will be loaded
mtl::RenderCommandEncoder *ContextMtl::getTextureRenderCommandEncoder(
    const mtl::TextureRef &textureTarget,
    const mtl::ImageNativeIndex &index)
{
    return getTextureRenderCommandEncoder(textureTarget, index.getNativeLevel(),
                                          index.hasLayer() ? index.getLayerIndex() : 0);
}

mtl::RenderCommandEncoder *ContextMtl::getTextureRenderCommandEncoder(
    const mtl::TextureRef &textureTarget,
    mtl::MipmapNativeLevel level,
    uint32_t layer)
{
    ASSERT(textureTarget && textureTarget->valid());

    mtl::RenderPassDesc rpDesc;

    rpDesc.colorAttachments[0].texture      = textureTarget;
    rpDesc.colorAttachments[0].level        = level;
    rpDesc.colorAttachments[0].sliceOrDepth = layer;
    rpDesc.numColorAttachments              = 1;
    rpDesc.rasterSampleCount                = textureTarget->samples();

    return getRenderPassCommandEncoder(rpDesc);
}

// The previous content of texture will be loaded if clearColor is not provided
mtl::RenderCommandEncoder *ContextMtl::getRenderTargetCommandEncoderWithClear(
    const RenderTargetMtl &renderTarget,
    const Optional<MTLClearColor> &clearColor)
{
    ASSERT(renderTarget.getTexture());

    mtl::RenderPassDesc rpDesc;
    renderTarget.toRenderPassAttachmentDesc(&rpDesc.colorAttachments[0]);
    rpDesc.numColorAttachments = 1;
    rpDesc.rasterSampleCount   = renderTarget.getRenderSamples();

    if (clearColor.valid())
    {
        rpDesc.colorAttachments[0].loadAction = MTLLoadActionClear;
        rpDesc.colorAttachments[0].clearColor = mtl::EmulatedAlphaClearColor(
            clearColor.value(), renderTarget.getTexture()->getColorWritableMask());

        endEncoding(true);
    }

    return getRenderPassCommandEncoder(rpDesc);
}
// The previous content of texture will be loaded
mtl::RenderCommandEncoder *ContextMtl::getRenderTargetCommandEncoder(
    const RenderTargetMtl &renderTarget)
{
    return getRenderTargetCommandEncoderWithClear(renderTarget, Optional<MTLClearColor>());
}

mtl::BlitCommandEncoder *ContextMtl::getBlitCommandEncoder()
{
    if (mRenderEncoder.valid() || mComputeEncoder.valid())
    {
        endEncoding(true);
    }

    if (mBlitEncoder.valid())
    {
        return &mBlitEncoder;
    }

    flushCommandBufferIfNeeded();
    ensureCommandBufferReady();

    return &mBlitEncoder.restart();
}

mtl::BlitCommandEncoder *ContextMtl::getBlitCommandEncoderWithoutEndingRenderEncoder()
{
    if (mBlitEncoder.valid())
    {
        return &mBlitEncoder;
    }

    endBlitAndComputeEncoding();
    ensureCommandBufferReady();

    return &mBlitEncoder.restart();
}

mtl::ComputeCommandEncoder *ContextMtl::getComputeCommandEncoder()
{
    if (mRenderEncoder.valid() || mBlitEncoder.valid())
    {
        endEncoding(true);
    }

    if (mComputeEncoder.valid())
    {
        return &mComputeEncoder;
    }

    flushCommandBufferIfNeeded();
    ensureCommandBufferReady();

    return &mComputeEncoder.restart();
}

mtl::ComputeCommandEncoder *ContextMtl::getComputeCommandEncoderWithoutEndingRenderEncoder()
{
    if (mComputeEncoder.valid())
    {
        return &mComputeEncoder;
    }

    endBlitAndComputeEncoding();
    ensureCommandBufferReady();

    return &mComputeEncoder.restart();
}

mtl::ComputeCommandEncoder *ContextMtl::getIndexPreprocessingCommandEncoder()
{
    return getComputeCommandEncoder();
}

void ContextMtl::ensureCommandBufferReady()
{
    if (!mCmdBuffer.ready())
    {
        mCmdBuffer.restart();
    }

    ASSERT(mCmdBuffer.ready());
}

void ContextMtl::updateViewport(FramebufferMtl *framebufferMtl,
                                const gl::Rectangle &viewport,
                                float nearPlane,
                                float farPlane)
{
    mViewport = mtl::GetViewport(viewport, framebufferMtl->getState().getDimensions().height,
                                 framebufferMtl->getFlipY(), nearPlane, farPlane);
    mDirtyBits.set(DIRTY_BIT_VIEWPORT);

    invalidateDriverUniforms();
}

void ContextMtl::updateDepthRange(float nearPlane, float farPlane)
{
    if (NeedToInvertDepthRange(nearPlane, farPlane))
    {
        // We also need to invert the depth in shader later by using scale value stored in driver
        // uniform depthRange.reserved
        std::swap(nearPlane, farPlane);
    }
    mViewport.znear = nearPlane;
    mViewport.zfar  = farPlane;
    mDirtyBits.set(DIRTY_BIT_VIEWPORT);

    invalidateDriverUniforms();
}

void ContextMtl::updateBlendDescArray(const gl::BlendStateExt &blendStateExt)
{
    for (size_t i = 0; i < mBlendDescArray.size(); i++)
    {
        mtl::BlendDesc &blendDesc = mBlendDescArray[i];
        if (blendStateExt.getEnabledMask().test(i))
        {
            blendDesc.setBlendingEnabled(mtl::GetBlendFactor(blendStateExt.getSrcColorIndexed(i)),
                                         mtl::GetBlendFactor(blendStateExt.getSrcAlphaIndexed(i)),
                                         mtl::GetBlendFactor(blendStateExt.getDstColorIndexed(i)),
                                         mtl::GetBlendFactor(blendStateExt.getDstAlphaIndexed(i)),
                                         mtl::GetBlendOp(blendStateExt.getEquationColorIndexed(i)),
                                         mtl::GetBlendOp(blendStateExt.getEquationAlphaIndexed(i)));
        }
        else
        {
            // Enforce default state when blending is disabled,
            blendDesc.reset(blendDesc.getWriteMask());
        }
    }
    invalidateRenderPipeline();
}

void ContextMtl::updateScissor(const gl::State &glState)
{
    FramebufferMtl *framebufferMtl = mtl::GetImpl(glState.getDrawFramebuffer());
    gl::Rectangle renderArea       = framebufferMtl->getCompleteRenderArea();

    ANGLE_MTL_LOG("renderArea = %d,%d,%d,%d", renderArea.x, renderArea.y, renderArea.width,
                  renderArea.height);

    // Clip the render area to the viewport.
    gl::Rectangle viewportClippedRenderArea;
    if (!gl::ClipRectangle(renderArea, glState.getViewport(), &viewportClippedRenderArea))
    {
        viewportClippedRenderArea = gl::Rectangle();
    }

    gl::Rectangle scissoredArea = ClipRectToScissor(getState(), viewportClippedRenderArea, false);
    if (framebufferMtl->getFlipY())
    {
        scissoredArea.y = renderArea.height - scissoredArea.y - scissoredArea.height;
    }

    ANGLE_MTL_LOG("scissoredArea = %d,%d,%d,%d", scissoredArea.x, scissoredArea.y,
                  scissoredArea.width, scissoredArea.height);

    mScissorRect = mtl::GetScissorRect(scissoredArea);
    mDirtyBits.set(DIRTY_BIT_SCISSOR);
}

void ContextMtl::updateCullMode(const gl::State &glState)
{
    const gl::RasterizerState &rasterState = glState.getRasterizerState();

    mCullAllPolygons = false;
    if (!rasterState.cullFace)
    {
        mCullMode = MTLCullModeNone;
    }
    else
    {
        switch (rasterState.cullMode)
        {
            case gl::CullFaceMode::Back:
                mCullMode = MTLCullModeBack;
                break;
            case gl::CullFaceMode::Front:
                mCullMode = MTLCullModeFront;
                break;
            case gl::CullFaceMode::FrontAndBack:
                mCullAllPolygons = true;
                break;
            default:
                UNREACHABLE();
                break;
        }
    }

    mDirtyBits.set(DIRTY_BIT_CULL_MODE);
}

void ContextMtl::updateFrontFace(const gl::State &glState)
{
    FramebufferMtl *framebufferMtl = mtl::GetImpl(glState.getDrawFramebuffer());
    const bool upperLeftOrigin     = mState.getClipOrigin() == gl::ClipOrigin::UpperLeft;
    mWinding = mtl::GetFrontfaceWinding(glState.getRasterizerState().frontFace,
                                        framebufferMtl->getFlipY() == upperLeftOrigin);
    mDirtyBits.set(DIRTY_BIT_WINDING);
}

// Flat outputs that are constant within a primitive do not depend on vertex order.
bool ContextMtl::requiresIndexRewrite(const gl::State &state, gl::PrimitiveMode mode)
{
    return mode != gl::PrimitiveMode::Points &&
           state.getProvokingVertex() == gl::ProvokingVertexConvention::LastVertexConvention &&
           mExecutable->needsProvokingVertex(state);
}

void ContextMtl::updateDrawFrameBufferBinding(const gl::Context *context)
{
    const gl::State &glState = getState();

    FramebufferMtl *newDrawFramebuffer = mtl::GetImpl(glState.getDrawFramebuffer());
    if (newDrawFramebuffer != mDrawFramebuffer)
    {
        // Reset this flag if the framebuffer has changed to not sync it twice
        mForceResyncDrawFramebuffer = false;
    }

    mDrawFramebuffer = newDrawFramebuffer;

    mDrawFramebuffer->onStartedDrawingToFrameBuffer(context);

    onDrawFrameBufferChangedState(context, mDrawFramebuffer, true);
}

void ContextMtl::onDrawFrameBufferChangedState(const gl::Context *context,
                                               FramebufferMtl *framebuffer,
                                               bool renderPassChanged)
{
    const gl::State &glState = getState();
    ASSERT(framebuffer == mtl::GetImpl(glState.getDrawFramebuffer()));

    updateViewport(framebuffer, glState.getViewport(), glState.getNearPlane(),
                   glState.getFarPlane());
    updateFrontFace(glState);
    updateScissor(glState);

    if (renderPassChanged)
    {
        // End any render encoding using the old render pass.
        endEncoding(false);
        // Need to re-apply state to RenderCommandEncoder
        invalidateState(context);
    }
    else
    {
        // Invalidate current pipeline only.
        invalidateRenderPipeline();
    }
}

void ContextMtl::onBackbufferResized(const gl::Context *context, WindowSurfaceMtl *backbuffer)
{
    const gl::State &glState    = getState();
    FramebufferMtl *framebuffer = mtl::GetImpl(glState.getDrawFramebuffer());
    if (framebuffer->getAttachedBackbuffer() != backbuffer)
    {
        return;
    }

    onDrawFrameBufferChangedState(context, framebuffer, true);
}

angle::Result ContextMtl::onOcclusionQueryBegin(QueryMtl &query)
{
    ASSERT(!mOcclusionQueryResultBuffer);  // Frontend guarantees none active at the time.
    const mtl::BufferRef &resultBuffer = query.getVisibilityResultBuffer();
    bool isEnabledInRenderPass;

    if (mRenderEncoder.valid() && !mOcclusionQueryPool.canAllocateQueryOffset(this))
    {
        endEncoding(true);
    }
    if (mRenderEncoder.valid())
    {
        size_t resultOffset;
        ANGLE_TRY(mOcclusionQueryPool.beginQuery(this, resultBuffer, &resultOffset));
        mRenderEncoder.setVisibilityResultMode(MTLVisibilityResultModeBoolean, resultOffset);
        // Result is available after flush.
        mCmdBuffer.setWriteDependency(resultBuffer, /*isRenderCommand=*/true);
        isEnabledInRenderPass = true;
    }
    else
    {
        // Reset the occlusion query result stored in buffer to zero.
        // Later draws will use continueQuery() to enable the visibility buffer writes.
        auto blitEncoder = getBlitCommandEncoder();
        blitEncoder->fillBuffer(resultBuffer, NSMakeRange(0, mtl::kOcclusionQueryResultSize), 0);
        resultBuffer->syncContent(this, blitEncoder);
        isEnabledInRenderPass = false;
    }
    mOcclusionQueryResultBuffer          = resultBuffer;
    mOcclusionQueryIsEnabledInRenderPass = isEnabledInRenderPass;
    return angle::Result::Continue;
}

void ContextMtl::onOcclusionQueryEnd()
{
    ASSERT(mOcclusionQueryResultBuffer);  // Frontend guarantees one active at the time.
    disableActiveOcclusionQueryInRenderPass();
    mOcclusionQueryResultBuffer = nullptr;
}

void ContextMtl::onOcclusionQueryDestroy(QueryMtl &query)
{
    // On normal operation frontend guaraantees that end is called before destroy.
    // On context destruction, active query is destroyed without end.
    // Discard is valid for both.
    mOcclusionQueryPool.discardQuery(query.getVisibilityResultBuffer());
}

void ContextMtl::disableActiveOcclusionQueryInRenderPass()
{
    if (mOcclusionQueryResultBuffer && mOcclusionQueryIsEnabledInRenderPass)
    {
        ASSERT(mRenderEncoder.valid());
        mRenderEncoder.setVisibilityResultMode(MTLVisibilityResultModeDisabled, 0);
        mOcclusionQueryIsEnabledInRenderPass = false;
    }
}

angle::Result ContextMtl::enableOcclusionQueryInRenderPass()
{
    ASSERT(mRenderEncoder.valid());
    size_t resultOffset;
    ANGLE_TRY(mOcclusionQueryPool.continueQuery(this, mOcclusionQueryResultBuffer, &resultOffset));
    mRenderEncoder.setVisibilityResultMode(MTLVisibilityResultModeBoolean, resultOffset);
    mCmdBuffer.setWriteDependency(mOcclusionQueryResultBuffer, /*isRenderCommand=*/true);
    mOcclusionQueryIsEnabledInRenderPass = true;
    return angle::Result::Continue;
}

void ContextMtl::onTransformFeedbackActive(const gl::Context *context, TransformFeedbackMtl *xfb)
{
    // NOTE(hqle): We have to end current render pass to enable synchronization before XFB
    // buffers could be used as vertex input. Consider a better approach.
    endEncoding(true);
}

void ContextMtl::onTransformFeedbackInactive(const gl::Context *context, TransformFeedbackMtl *xfb)
{
    // NOTE(hqle): We have to end current render pass to enable synchronization before XFB
    // buffers could be used as vertex input. Consider a better approach.
    endEncoding(true);
}

uint64_t ContextMtl::queueEventSignal(id<MTLEvent> event, uint64_t value)
{
    ensureCommandBufferReady();
    // Event is queued to be signaled after current render pass. If we have helper blit or
    // compute encoders, avoid queueing by stopping them immediately so we get to insert the event
    // right away.
    endBlitAndComputeEncoding();
    return mCmdBuffer.queueEventSignal(event, value);
}

void ContextMtl::serverWaitEvent(id<MTLEvent> event, uint64_t value)
{
    ensureCommandBufferReady();

    // Event waiting cannot be encoded if there is active encoder.
    endEncoding(true);

    mCmdBuffer.serverWaitEvent(event, value);
}

void ContextMtl::markResourceWrittenByCommandBuffer(const mtl::ResourceRef &resource)
{
    ensureCommandBufferReady();
    mCmdBuffer.setWriteDependency(resource, /*isRenderCommand=*/false);
}

void ContextMtl::updateProgramExecutable(const gl::Context *context)
{
    // Need to rebind textures
    invalidateCurrentTextures();
    // Need to re-upload default attributes
    invalidateDefaultAttributes(context->getActiveDefaultAttribsMask());
    // Render pipeline need to be re-applied
    invalidateRenderPipeline();
}

void ContextMtl::updateVertexArray(const gl::Context *context)
{
    const gl::State &glState = getState();
    mVertexArray             = mtl::GetImpl(glState.getVertexArray());
    invalidateDefaultAttributes(context->getActiveDefaultAttribsMask());
    invalidateRenderPipeline();
}

angle::Result ContextMtl::updateDefaultAttribute(size_t attribIndex)
{
    const gl::State &glState = mState;
    const gl::VertexAttribCurrentValueData &defaultValue =
        glState.getVertexAttribCurrentValues()[attribIndex];

    constexpr size_t kDefaultGLAttributeValueSize =
        sizeof(gl::VertexAttribCurrentValueData::Values);

    static_assert(kDefaultGLAttributeValueSize == mtl::kDefaultAttributeSize,
                  "Unexpected default attribute size");
    ANGLE_UNSAFE_TODO(memcpy(mDefaultAttributes[attribIndex].values, &defaultValue.Values,
                             mtl::kDefaultAttributeSize));

    return angle::Result::Continue;
}

static bool isDrawNoOp(const mtl::RenderPipelineDesc &descriptor,
                       ContextMtl *context,
                       const mtl::ContextDevice &device)
{
    // Ensure there is at least one valid render target.
    bool hasValidRenderTarget = false;

    const NSUInteger maxColorRenderTargets = GetMaxNumberOfRenderTargetsForDevice(device);
    for (NSUInteger i = 0; i < maxColorRenderTargets; ++i)
    {
        const auto &colorAttachment = descriptor.outputDescriptor.colorAttachments[i];
        if (colorAttachment.getPixelFormat() != MTLPixelFormatInvalid)
        {
            hasValidRenderTarget = true;
            break;
        }
    }

    if (!hasValidRenderTarget &&
        descriptor.outputDescriptor.getDepthAttachmentPixelFormat() != MTLPixelFormatInvalid)
    {
        hasValidRenderTarget = true;
    }

    if (!hasValidRenderTarget &&
        descriptor.outputDescriptor.getStencilAttachmentPixelFormat() != MTLPixelFormatInvalid)
    {
        hasValidRenderTarget = true;
    }

    if (!hasValidRenderTarget)
    {
        FramebufferMtl *framebufferMtl = mtl::GetImpl(context->getState().getDrawFramebuffer());
        hasValidRenderTarget           = framebufferMtl->renderPassHasDefaultWidthOrHeight();
    }

    // Draw is no op if there is no valid render target, and we're not in a
    // rasterization-disabled draw.

    bool noRenderTarget        = !hasValidRenderTarget;
    bool rasterizationDisabled = !descriptor.rasterizationEnabled();
    return !rasterizationDisabled && noRenderTarget;
}

angle::Result ContextMtl::setupDraw(const gl::Context *context,
                                    GLint firstVertex,
                                    GLsizei vertexOrIndexCount,
                                    GLsizei instances,
                                    gl::DrawElementsType indexTypeOrNone,
                                    const void *indices,
                                    bool xfbPass,
                                    bool *isNoOp,
                                    bool arrayDrawEmulation)
{
    if (mRenderPipelineDesc.getArrayDrawEmulation() != arrayDrawEmulation)
    {
        mRenderPipelineDesc.setArrayDrawEmulation(arrayDrawEmulation);
        invalidateRenderPipeline();
    }
    ANGLE_TRY(setupDrawImpl(context, firstVertex, vertexOrIndexCount, instances, indexTypeOrNone,
                            indices, xfbPass, isNoOp));
    if (*isNoOp)
    {
        return angle::Result::Continue;
    }
    if (!mRenderEncoder.valid())
    {
        // Flush occurred during setup, due to running out of memory while setting up the render
        // pass state. This would happen for example when there is no more space in the uniform
        // buffers in the uniform buffer pool. The rendering would be flushed to free the uniform
        // buffer memory for new usage. In this case, re-run the setup.
        ANGLE_TRY(setupDrawImpl(context, firstVertex, vertexOrIndexCount, instances,
                                indexTypeOrNone, indices, xfbPass, isNoOp));

        if (*isNoOp)
        {
            return checkCommandBufferError();
        }
        // Setup with flushed state should either produce a working encoder or fail with an error
        // result.
        ASSERT(mRenderEncoder.valid());
    }
    return angle::Result::Continue;
}

angle::Result ContextMtl::setupDrawImpl(const gl::Context *context,
                                        GLint firstVertex,
                                        GLsizei vertexOrIndexCount,
                                        GLsizei instances,
                                        gl::DrawElementsType indexTypeOrNone,
                                        const void *indices,
                                        bool xfbPass,
                                        bool *isNoOp)
{
    ASSERT(mExecutable);
    *isNoOp = false;
    // instances=0 means no instanced draw.
    GLsizei instanceCount = instances ? instances : 1;

    if (context->hasAnyActiveClientAttrib())
    {
        ANGLE_TRY(mVertexArray->updateClientAttribs(context, firstVertex, vertexOrIndexCount,
                                                    instanceCount, indexTypeOrNone, indices));
    }

    // Layout conversion can dispatch compute and end the preceding render pass.
    // Prepare all graphics UBOs before acquiring or restoring the draw encoder.
    ANGLE_TRY(mExecutable->prepareUniformBuffers(this));

    // This must be called before render command encoder is started.
    bool textureChanged = false;
    if (mDirtyBits.test(DIRTY_BIT_TEXTURES) ||
        mState.getProgramExecutable()->getActiveImagesMask().any())
    {
        textureChanged = true;
        ANGLE_TRY(handleDirtyActiveTextures(context));
    }

    if (mDirtyBits.test(DIRTY_BIT_RASTERIZER_DISCARD))
    {
        if (getState().isTransformFeedbackActiveUnpaused())
        {
            // If XFB is active we need to reset render pass since we could use a dummy render
            // target if only XFB is needed.
            invalidateState(context);
        }
        else
        {
            invalidateRenderPipeline();
        }
    }

    if (!mRenderEncoder.valid())
    {
        // re-apply everything
        invalidateState(context);
    }

    if (mDirtyBits.test(DIRTY_BIT_DRAW_FRAMEBUFFER))
    {
        ANGLE_TRY(handleDirtyRenderPass(context));
    }

    if (mOcclusionQueryResultBuffer && !mOcclusionQueryIsEnabledInRenderPass)
    {
        // The occlusion query is still active, and a new render pass has started or we have paused
        // the querying process. We need to continue the querying process.
        if (!mOcclusionQueryPool.canAllocateQueryOffset(this))
        {
            // The render pass visibility query offset limit has been reached. End the current
            // encoding; the caller will retry with a new render encoder.
            endEncoding(true);
            return angle::Result::Continue;
        }
        ANGLE_TRY(enableOcclusionQueryInRenderPass());
    }

    bool isPipelineDescChanged;
    ANGLE_TRY(checkIfPipelineChanged(context, xfbPass, &isPipelineDescChanged));

    bool uniformBuffersDirty = false;

    if (IsTransformFeedbackOnly(getState()))
    {
        // Filter out unneeded dirty bits
        filterOutXFBOnlyDirtyBits(context);
    }

    for (size_t bit : mDirtyBits)
    {
        switch (bit)
        {
            case DIRTY_BIT_TEXTURES:
                // Already handled.
                break;
            case DIRTY_BIT_DEFAULT_ATTRIBS:
                ANGLE_TRY(handleDirtyDefaultAttribs(context));
                break;
            case DIRTY_BIT_DRIVER_UNIFORMS:
                ANGLE_TRY(handleDirtyDriverUniforms(context, firstVertex, vertexOrIndexCount));
                break;
            case DIRTY_BIT_DEPTH_STENCIL_DESC:
                ANGLE_TRY(handleDirtyDepthStencilState(context));
                break;
            case DIRTY_BIT_DEPTH_BIAS:
                ANGLE_TRY(handleDirtyDepthBias(context));
                break;
            case DIRTY_BIT_DEPTH_CLIP_MODE:
                mRenderEncoder.setDepthClipMode(
                    mState.isDepthClampEnabled() ? MTLDepthClipModeClamp : MTLDepthClipModeClip);
                break;
            case DIRTY_BIT_STENCIL_REF:
                mRenderEncoder.setStencilRefVals(mStencilRefFront, mStencilRefBack);
                break;
            case DIRTY_BIT_BLEND_COLOR:
                mRenderEncoder.setBlendColor(
                    mState.getBlendColor().red, mState.getBlendColor().green,
                    mState.getBlendColor().blue, mState.getBlendColor().alpha);
                break;
            case DIRTY_BIT_VIEWPORT:
                mRenderEncoder.setViewport(mViewport);
                break;
            case DIRTY_BIT_SCISSOR:
                mRenderEncoder.setScissorRect(mScissorRect);
                break;
            case DIRTY_BIT_DRAW_FRAMEBUFFER:
                // Already handled.
                break;
            case DIRTY_BIT_CULL_MODE:
                mRenderEncoder.setCullMode(mCullMode);
                break;
            case DIRTY_BIT_FILL_MODE:
                mRenderEncoder.setTriangleFillMode(mState.getPolygonMode() == gl::PolygonMode::Fill
                                                       ? MTLTriangleFillModeFill
                                                       : MTLTriangleFillModeLines);
                break;
            case DIRTY_BIT_WINDING:
                mRenderEncoder.setFrontFacingWinding(mWinding);
                break;
            case DIRTY_BIT_RENDER_PIPELINE:
                // Already handled. See checkIfPipelineChanged().
                break;
            case DIRTY_BIT_UNIFORM_BUFFERS_BINDING:
                uniformBuffersDirty = true;
                break;
            case DIRTY_BIT_RASTERIZER_DISCARD:
                // Already handled.
                break;
            default:
                UNREACHABLE();
                break;
        }
    }

    const bool captureWithRaster = getDisplay()->supportsMetalGLES31() &&
                                   mState.isTransformFeedbackActiveUnpaused() &&
                                   !mState.isRasterizerDiscardEnabled();
    if ((xfbPass || captureWithRaster) && !mDirtyBits.test(DIRTY_BIT_DRIVER_UNIFORMS))
    {
        // If handleDirtyDriverUniforms() was not called and this is XFB pass, we still need to
        // update XFB related uniforms
        ANGLE_TRY(
            fillDriverXFBUniforms(firstVertex, vertexOrIndexCount, /** skippedInstances */ 0));
        mRenderEncoder.setVertexData(mDriverUniforms, mtl::kDriverUniformsBindingIndex);
    }

    mDirtyBits.reset();
    // Check to see if our state would lead to a no-op draw.
    // If so, skip program setup until we end up with a state that requires a program.
    if (isDrawNoOp(mRenderPipelineDesc, this, mContextDevice))
    {
        *isNoOp = true;
    }
    else
    {
        ANGLE_TRY(mExecutable->setupDraw(context, &mRenderEncoder, mRenderPipelineDesc,
                                         isPipelineDescChanged, textureChanged,
                                         uniformBuffersDirty));
    }

    return checkCommandBufferError();
}

void ContextMtl::filterOutXFBOnlyDirtyBits(const gl::Context *context)
{
    ASSERT(IsTransformFeedbackOnly(getState()));

    ASSERT(mRenderEncoder.renderPassDesc().colorAttachments[0].texture == mDummyXFBRenderTexture);

    // In transform feedback only pass, only vertex shader's related states are needed.
    constexpr size_t kUnneededBits =
        angle::Bit<size_t>(DIRTY_BIT_DEPTH_STENCIL_DESC) |
        angle::Bit<size_t>(DIRTY_BIT_DEPTH_BIAS) | angle::Bit<size_t>(DIRTY_BIT_STENCIL_REF) |
        angle::Bit<size_t>(DIRTY_BIT_BLEND_COLOR) | angle::Bit<size_t>(DIRTY_BIT_VIEWPORT) |
        angle::Bit<size_t>(DIRTY_BIT_SCISSOR) | angle::Bit<size_t>(DIRTY_BIT_CULL_MODE) |
        angle::Bit<size_t>(DIRTY_BIT_FILL_MODE) | angle::Bit<size_t>(DIRTY_BIT_WINDING);

    mDirtyBits &= ~kUnneededBits;
}

angle::Result ContextMtl::handleDirtyRenderPass(const gl::Context *context)
{
    if (!IsTransformFeedbackOnly(mState))
    {
        // Start new render command encoder
        mtl::RenderCommandEncoder *encoder;
        ANGLE_TRY(mDrawFramebuffer->ensureRenderPassStarted(context, &encoder));
    }
    else
    {
        // XFB is active and rasterization is disabled. Use dummy render target.
        // We currently need to end the render pass when XFB is activated/deactivated so using
        // a small dummy render target would make the render pass ending very cheap.
        if (!mDummyXFBRenderTexture)
        {
            ANGLE_TRY(mtl::Texture::Make2DTexture(this,
                                                  getPixelFormat(angle::FormatID::R8G8B8A8_UNORM),
                                                  1, 1, 1, true, false, &mDummyXFBRenderTexture));
        }
        mtl::RenderCommandEncoder *encoder = getTextureRenderCommandEncoder(
            mDummyXFBRenderTexture,
            mtl::ImageNativeIndex::FromBaseZeroGLIndex(gl::ImageIndex::Make2D(0)));
        encoder->setColorLoadAction(MTLLoadActionDontCare, MTLClearColor(), 0);
        encoder->setColorStoreAction(MTLStoreActionDontCare);

#ifndef NDEBUG
        encoder->setLabel(@"TransformFeedbackOnlyPass");
#endif
    }

    // re-apply everything
    invalidateState(context);

    return angle::Result::Continue;
}

angle::Result ContextMtl::handleDirtyActiveTextures(const gl::Context *context)
{
    const gl::State &glState                = mState;
    const gl::ProgramExecutable *executable = glState.getProgramExecutable();

    constexpr auto ensureTextureStorageCreated = [](const gl::Context *context,
                                                    gl::Texture *texture) -> angle::Result {
        if (texture == nullptr)
        {
            return angle::Result::Continue;
        }

        TextureMtl *textureMtl = mtl::GetImpl(texture);

        // Make sure texture's image definitions will be transferred to GPU.
        ANGLE_TRY(textureMtl->ensureNativeStorageCreated(context, /*keepImages=*/true,
                                                         ImageMipLevels::EnabledLevels));

        // The binding of this texture will be done by ProgramMtl.
        return angle::Result::Continue;
    };

    const gl::ActiveTexturesCache &textures     = glState.getActiveTexturesCache();
    const gl::ActiveTextureMask &activeTextures = executable->getActiveSamplersMask();

    for (size_t textureUnit : activeTextures)
    {
        ANGLE_TRY(ensureTextureStorageCreated(context, textures[textureUnit]));
    }

    for (size_t imageUnit : executable->getActiveImagesMask())
    {
        ANGLE_TRY(
            ensureTextureStorageCreated(context, glState.getImageUnit(imageUnit).texture.get()));
    }

    return angle::Result::Continue;
}

angle::Result ContextMtl::handleDirtyDefaultAttribs(const gl::Context *context)
{
    for (size_t attribIndex : mDirtyDefaultAttribsMask)
    {
        ANGLE_TRY(updateDefaultAttribute(attribIndex));
    }

    ASSERT(mRenderEncoder.valid());
    mRenderEncoder.setVertexData(mDefaultAttributes, mtl::kDefaultAttribsBindingIndex);

    mDirtyDefaultAttribsMask.reset();
    return angle::Result::Continue;
}

void ContextMtl::setGraphicsStorageBufferSizes(
    gl::ShaderType stage,
    const std::array<mtl::StorageBufferSize, mtl::kGraphicsStorageSizeSlots> &sizes,
    mtl::RenderCommandEncoder *encoder)
{
    mDriverUniforms.storageBufferSizes = sizes;
    encoder->setData(stage, mDriverUniforms, mtl::kDriverUniformsBindingIndex);
}

void ContextMtl::setGraphicsImageLayers(gl::ShaderType stage,
                                        const std::array<uint32_t, 4> &layers,
                                        const std::array<uint32_t, 4> &aliases,
                                        mtl::RenderCommandEncoder *encoder)
{
    for (size_t index = 0; index < layers.size(); ++index)
    {
        mDriverUniforms.storageBufferSizes[index][0] = layers[index];
        mDriverUniforms.storageBufferSizes[index][1] = aliases[index];
    }
    encoder->setData(stage, mDriverUniforms, mtl::kDriverUniformsBindingIndex);
}

angle::Result ContextMtl::handleDirtyDriverUniforms(const gl::Context *context,
                                                    GLint drawCallFirstVertex,
                                                    uint32_t verticesPerInstance)
{
    mDriverUniforms.depthRange[0] = mState.getNearPlane();
    mDriverUniforms.depthRange[1] = mState.getFarPlane();

    mDriverUniforms.renderArea = mDrawFramebuffer->getState().getDimensions().height << 16 |
                                 mDrawFramebuffer->getState().getDimensions().width;

    const float flipX      = 1.0;
    const float flipY      = mDrawFramebuffer->getFlipY() ? -1.0f : 1.0f;
    mDriverUniforms.flipXY = gl::PackSnorm4x8(
        flipX, flipY, flipX, mState.getClipOrigin() == gl::ClipOrigin::LowerLeft ? -flipY : flipY);

    // gl_ClipDistance
    const uint32_t enabledClipDistances = mState.getEnabledClipDistances().bits();
    ASSERT((enabledClipDistances & ~sh::vk::kDriverUniformsMiscEnabledClipPlanesMask) == 0);

    // GL_CLIP_DEPTH_MODE_EXT
    const uint32_t transformDepth = !mState.isClipDepthModeZeroToOne();
    ASSERT((transformDepth & ~sh::vk::kDriverUniformsMiscTransformDepthMask) == 0);

    // GL_SAMPLE_ALPHA_TO_COVERAGE
    const uint32_t alphaToCoverage = mState.isSampleAlphaToCoverageEnabled();
    ASSERT((alphaToCoverage & ~sh::vk::kDriverUniformsMiscAlphaToCoverageMask) == 0);

    mDriverUniforms.misc =
        (enabledClipDistances << sh::vk::kDriverUniformsMiscEnabledClipPlanesOffset) |
        (transformDepth << sh::vk::kDriverUniformsMiscTransformDepthOffset) |
        (alphaToCoverage << sh::vk::kDriverUniformsMiscAlphaToCoverageOffset);

    // Sample coverage mask
    if (mState.isSampleCoverageEnabled())
    {
        const uint32_t sampleBitCount = mDrawFramebuffer->getSamples();
        ASSERT(sampleBitCount < 32);
        const uint32_t coverageSampleBitCount =
            static_cast<uint32_t>(std::round(mState.getSampleCoverageValue() * sampleBitCount));
        uint32_t coverageMask = (1u << coverageSampleBitCount) - 1;
        if (mState.getSampleCoverageInvert())
        {
            const uint32_t sampleMask = (1u << sampleBitCount) - 1;
            coverageMask              = sampleMask & (~coverageMask);
        }
        mDriverUniforms.coverageMask = coverageMask;
    }
    else
    {
        mDriverUniforms.coverageMask = 0xFFFFFFFFu;
    }

    // Sample mask
    if (mState.isSampleMaskEnabled())
    {
        mDriverUniforms.coverageMask &= mState.getSampleMaskWord(0);
    }

    ANGLE_TRY(
        fillDriverXFBUniforms(drawCallFirstVertex, verticesPerInstance, /** skippedInstances */ 0));

    ASSERT(mRenderEncoder.valid());
    mRenderEncoder.setFragmentData(mDriverUniforms, mtl::kDriverUniformsBindingIndex);
    mRenderEncoder.setVertexData(mDriverUniforms, mtl::kDriverUniformsBindingIndex);

    return angle::Result::Continue;
}

angle::Result ContextMtl::fillDriverXFBUniforms(GLint drawCallFirstVertex,
                                                uint32_t verticesPerInstance,
                                                uint32_t skippedInstances)
{
    gl::TransformFeedback *transformFeedback = getState().getCurrentTransformFeedback();

    bool xfbActiveUnpaused = getState().isTransformFeedbackActiveUnpaused();
    if (!transformFeedback || !xfbActiveUnpaused)
    {
        return angle::Result::Continue;
    }

    mDriverUniforms.xfbVerticesPerInstance = verticesPerInstance;

    TransformFeedbackMtl *transformFeedbackMtl = mtl::GetImpl(transformFeedback);

    return transformFeedbackMtl->getBufferOffsets(this, drawCallFirstVertex,
                                                  verticesPerInstance * skippedInstances,
                                                  mDriverUniforms.xfbBufferOffsets);
}

angle::Result ContextMtl::handleDirtyDepthStencilState(const gl::Context *context)
{
    ASSERT(mRenderEncoder.valid());

    // Need to handle the case when render pass doesn't have depth/stencil attachment.
    mtl::DepthStencilDesc dsDesc              = mDepthStencilDesc;
    const mtl::RenderPassDesc &renderPassDesc = mRenderEncoder.renderPassDesc();

    if (!renderPassDesc.depthAttachment.texture)
    {
        dsDesc.setDepthWriteDisabled();
    }

    if (!renderPassDesc.stencilAttachment.texture)
    {
        dsDesc.frontFaceStencil = {};
        dsDesc.backFaceStencil  = {};
    }

    // Apply depth stencil state
    mRenderEncoder.setDepthStencilState(
        getDisplay()->getStateCache().getDepthStencilState(getMetalDevice(), dsDesc));

    return angle::Result::Continue;
}

angle::Result ContextMtl::handleDirtyDepthBias(const gl::Context *context)
{
    const gl::RasterizerState &rasterState = mState.getRasterizerState();
    ASSERT(mRenderEncoder.valid());
    if (!mState.isPolygonOffsetEnabled())
    {
        mRenderEncoder.setDepthBias(0, 0, 0);
    }
    else
    {
        mRenderEncoder.setDepthBias(rasterState.polygonOffsetUnits, rasterState.polygonOffsetFactor,
                                    rasterState.polygonOffsetClamp);
    }

    return angle::Result::Continue;
}

angle::Result ContextMtl::checkIfPipelineChanged(const gl::Context *context,
                                                 bool xfbPass,
                                                 bool *isPipelineDescChanged)
{
    ASSERT(mRenderEncoder.valid());
    bool rppChange =
        mDirtyBits.test(DIRTY_BIT_RENDER_PIPELINE) ||
        MTLPrimitiveTopologyClassUnspecified != mRenderPipelineDesc.getInputPrimitiveTopology();

    // Obtain RenderPipelineDesc's vertex array descriptor.
    ANGLE_TRY(mVertexArray->setupDraw(context, &mRenderEncoder, &rppChange,
                                      &mRenderPipelineDesc.vertexDescriptor,
                                      mRenderPipelineDesc.getArrayDrawEmulation()));

    if (rppChange)
    {
        const mtl::RenderPassDesc &renderPassDesc = mRenderEncoder.renderPassDesc();
        // Obtain RenderPipelineDesc's output descriptor.
        renderPassDesc.populateRenderPipelineOutputDesc(mBlendDescArray,
                                                        &mRenderPipelineDesc.outputDescriptor);

        const bool captureWithRaster = getDisplay()->supportsMetalGLES31() &&
                                       mState.isTransformFeedbackActiveUnpaused() &&
                                       !mState.isRasterizerDiscardEnabled();
        if (xfbPass || captureWithRaster)
        {
            mRenderPipelineDesc.setRasterizationType(
                captureWithRaster
                    ? mtl::RenderPipelineRasterization::EnabledWithTransformFeedback
                    : mtl::RenderPipelineRasterization::Disabled);
        }
        else if (mState.isRasterizerDiscardEnabled())
        {
            // If XFB is not active and rasterizer discard is enabled, we need to emulate the
            // discard. Because in this case, vertex shader might write to stage output values and
            // Metal doesn't allow rasterization to be disabled.
            mRenderPipelineDesc.setRasterizationType(
                mtl::RenderPipelineRasterization::EmulatedDiscard);
        }
        else
        {
            mRenderPipelineDesc.setRasterizationType(mtl::RenderPipelineRasterization::Enabled);
        }
        mRenderPipelineDesc.setInputPrimitiveTopology(MTLPrimitiveTopologyClassUnspecified);
        mRenderPipelineDesc.setAlphaToCoverageEnabled(
            mState.isSampleAlphaToCoverageEnabled() &&
            mRenderPipelineDesc.outputDescriptor.getRasterSampleCount() > 1 &&
            !getDisplay()->getFeatures().emulateAlphaToCoverage.enabled);

        mRenderPipelineDesc.outputDescriptor.updateEnabledDrawBuffers(
            mDrawFramebuffer->getState().getEnabledDrawBuffers());
    }

    *isPipelineDescChanged = rppChange;

    return angle::Result::Continue;
}

angle::Result ContextMtl::checkCommandBufferError()
{
    switch (mCmdBuffer.cmdQueue().popCmdBufferError())
    {
        case MTLCommandBufferErrorNone:
            return angle::Result::Continue;
        case MTLCommandBufferErrorOutOfMemory:
            ANGLE_CHECK_GL_ALLOC(this, false);
            return angle::Result::Stop;
        default:
            mContextLost = true;
            ANGLE_CHECK(this, false, "Metal command buffer execution failed.",
                        GL_INVALID_OPERATION);
            return angle::Result::Stop;
    }
}

}  // namespace rx
