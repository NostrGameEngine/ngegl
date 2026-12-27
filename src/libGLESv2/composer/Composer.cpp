//
// Copyright 2026 Nostr Game Engine contributors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//

#include "libGLESv2/composer/Composer.h"
#if defined(ANGLE_ENABLE_NGE_OPENXR)
#    include "libANGLE/renderer/vulkan/OpenXrVk.h"
#    include "libANGLE/Texture.h"
#endif
#include "libGLESv2/mesh/MeshShader.h"
#include "libGLESv2/effects/ImageEffects.h"

#include <EGL/eglext.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "anglebase/no_destructor.h"
#include "libANGLE/Context.h"
#include "libANGLE/Display.h"
#include "libANGLE/Error.h"
#include "libANGLE/Thread.h"
#include "libGLESv2/composer/AdaptiveResolution.h"
#include "libGLESv2/composer/SGSR1.h"
#include "libGLESv2/composer/Shaders.h"
#include "libGLESv2/composer/Temporal.h"
#include "libGLESv2/entry_points_egl_autogen.h"
#include "libGLESv2/entry_points_gles_2_0_autogen.h"
#include "libGLESv2/entry_points_gles_3_0_autogen.h"
#include "libGLESv2/global_state.h"

namespace egl
{
namespace
{

#if defined(ANGLE_ENABLE_NGE_OPENXR)
#    if defined(ANGLE_ENABLE_NGE_FSR31)
struct XrFsr
{
    gl::Context *context;
    std::unique_ptr<composer::TemporalScaler> eyes[2];
};

void *EGLAPIENTRY CreateOpenXRFsr()
{
    auto *context = gl::GetValidGlobalContext();
    if (!composer::SupportsFsr31(context))
        return nullptr;
    auto state = std::make_unique<XrFsr>();
    state->context = context;
    for (auto &eye : state->eyes)
    {
        eye = composer::CreateFsr31Scaler(context);
        if (!eye)
            return nullptr;
    }
    return state.release();
}

void EGLAPIENTRY DestroyOpenXRFsr(void *handle)
{
    delete static_cast<XrFsr *>(handle);
}

EGLBoolean EGLAPIENTRY ScaleOpenXRFsr(void *handle, const EGLXrFsrFrameNGE *input)
{
    auto *state = static_cast<XrFsr *>(handle);
    auto *context = gl::GetValidGlobalContext();
    if (!state || !input || !context || state->context != context || input->eye >= 2)
        return EGL_FALSE;
    const auto &f = *input;
    if (f.renderWidth < 2 || f.renderHeight < 2 || f.renderWidth > f.displayWidth ||
        f.renderHeight > f.displayHeight || !(f.nearPlane > 0 && f.farPlane > f.nearPlane) ||
        !(f.verticalFov > 0 && f.verticalFov < 3.141593f) || !(f.milliseconds > 0) ||
        !std::isfinite(f.milliseconds) || !std::isfinite(f.jitterX) || !std::isfinite(f.jitterY) ||
        !(f.sharpness >= 0 && f.sharpness <= 1))
        return EGL_FALSE;
    for (auto name : {f.color, f.depth, f.motion, f.output})
    {
        const auto *texture = context->getTexture(gl::TextureID{name});
        if (!name || !texture || texture->getType() != gl::TextureType::_2D ||
            texture->getWidth(gl::TextureTarget::_2D, 0) !=
                (name == f.output ? f.displayWidth : f.renderWidth) ||
            texture->getHeight(gl::TextureTarget::_2D, 0) !=
                (name == f.output ? f.displayHeight : f.renderHeight))
            return EGL_FALSE;
    }
    if (f.output == f.color || f.output == f.depth || f.output == f.motion)
        return EGL_FALSE;

    // Match the desktop NGE convention: convert current-minus-previous NDC
    // displacement to previous-minus-current pixels in top-left coordinates.
    composer::TemporalImages images{f.color, f.depth, f.motion, f.output,
                                    f.displayWidth, f.displayHeight};
    EGLCompositorTemporalNGE frame{f.jitterX, -f.jitterY, -0.5f * f.renderWidth,
                                   0.5f * f.renderHeight, 1.0f, f.milliseconds, f.nearPlane,
                                   f.farPlane, f.verticalFov, EGL_COMPOSITOR_FORCE_FSR_BIT_NGE};
    return state->eyes[f.eye]->scale(context, images, frame, f.sharpness, f.reset != EGL_FALSE)
               ? EGL_TRUE : EGL_FALSE;
}
#    endif

EGLBoolean EGLAPIENTRY BindOpenXR(EGLXrBindingNGE *binding)
{
    return rx::vk::BindOpenXR(gl::GetValidGlobalContext(), binding) ? EGL_TRUE : EGL_FALSE;
}

EGLBoolean EGLAPIENTRY PresentOpenXR(const EGLXrProjectionNGE *projection)
{
    return projection && rx::vk::PresentOpenXR(gl::GetValidGlobalContext(), *projection)
               ? EGL_TRUE : EGL_FALSE;
}
#endif

constexpr EGLint kStorageFlags = EGL_COMPOSITOR_LAYER_FLOAT_COLOR_BIT_NGE |
                                 EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE |
                                 EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE;
constexpr EGLint kLayerFlags =
    EGL_COMPOSITOR_SOURCE_ANTIALIASED_BIT_NGE | EGL_COMPOSITOR_DEPTH_TEST_BIT_NGE |
    EGL_COMPOSITOR_DEPTH_WRITE_BIT_NGE | EGL_COMPOSITOR_GENERATE_FRAME_BIT_NGE;

enum class ImageState
{
    Available,
    Acquired,
    Released
};

struct LayerImage
{
    GLuint color        = 0;
    GLuint depth        = 0;
    GLuint motion       = 0;
    EGLint width        = 0;
    EGLint height       = 0;
    EGLint storageFlags = 0;
    EGLint minTemporalWidth = 0;
    EGLint minTemporalHeight = 0;
    EGLint requestedWidth = 0;
    EGLint requestedHeight = 0;
    ImageState state    = ImageState::Available;
};

struct TemporalLayer
{
    std::unique_ptr<composer::TemporalScaler> scaler;
    LayerImage output;
    EGLuint64KHR lastFrame = 0;
    EGLuint64KHR lastRequested = 0;
};

struct Composer
{
    EGLDisplay display          = EGL_NO_DISPLAY;
    EGLSurface surface          = EGL_NO_SURFACE;
    EGLContext owner            = EGL_NO_CONTEXT;
    EGLContext worker           = EGL_NO_CONTEXT;
    EGLint maxTextureSize       = 0;
    bool surfaceHasDepth        = false;
    bool hdrSurface             = false;
    EGLCompositorHdrOutputNGE hdrOutput = {};
    bool temporalSupported      = false;
    float maxTemporalUpscale    = 0;
    bool interpolationSupported = false;
    EGLint temporalLayersUsed   = 0;
    EGLint presentedFrames      = 0;
    bool temporalSharpnessSupported = false;
    float temporalSharpness = 0.25f;
    EGLint generatedFrames      = 0;
    EGLuint64KHR frameNumber    = 0;
    std::map<EGLuint64KHR, composer::AdaptiveResolution> adaptiveLayers;
    std::chrono::steady_clock::time_point lastPresent{};
    double presentationSeconds = 0;
    EGLint targetFps = 60;
    bool frameOpen              = false;
    bool destroyed              = false;
    std::mutex mutex;
    std::map<EGLuint64KHR, LayerImage> images;
    std::map<EGLuint64KHR, TemporalLayer> temporalLayers;

    // These are only touched with the worker context current.
    GLuint program            = 0;
    GLuint resolvedProgram    = 0;
    GLint resolvedBlend       = -1;
    GLint resolvedHdr         = -1;
    GLuint vertices           = 0;
    GLuint samplers[2]        = {};
    GLint filterLocation      = -1;
    GLint blendLocation       = -1;
    GLint depthLocation       = -1;
    GLint colorRangeLocation  = -1;
    GLint sourceLocation      = -1;
    GLint hdrOutputLocation   = -1;
    GLuint hdrFramebuffer     = 0;
    LayerImage hdrComposition;
    GLuint scratchFramebuffer = 0;
    LayerImage scratch;
    EGLuint64KHR lastScratchUse = 0;
    GLuint interpolationFramebuffer = 0;
    LayerImage current, previous, generated, interpolationInputs;
    GLuint interpolationBuffers[2] = {};
    EGLuint64KHR previousFrame = 0;
    EGLuint64KHR lastInterpolationUse = 0;
    EGLuint64KHR previousLayer = 0;
    EGLint previousInputWidth  = 0;
    EGLint previousInputHeight = 0;
    std::unique_ptr<composer::TemporalScaler> interpolator;
};

struct Registry
{
    std::mutex mutex;
    EGLCompositorNGE nextId = 1;
    std::map<EGLCompositorNGE, std::shared_ptr<Composer>> composers;
};

Registry &GetRegistry()
{
    static angle::base::NoDestructor<Registry> registry;
    return *registry;
}

EGLBoolean ReportError(EGLint code, const char *entryPoint, const char *message)
{
    GetCurrentThread()->setError(code, entryPoint, nullptr, message);
    return EGL_FALSE;
}

std::shared_ptr<Composer> FindComposer(EGLDisplay display, EGLCompositorNGE id)
{
    Registry &registry = GetRegistry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    auto item = registry.composers.find(id);
    return item != registry.composers.end() && item->second->display == display ? item->second
                                                                                : nullptr;
}

bool HasOwnerCurrent(const Composer &composer)
{
    return !composer.destroyed && EGL_GetCurrentDisplay() == composer.display &&
           EGL_GetCurrentContext() == composer.owner &&
           EGL_GetCurrentSurface(EGL_DRAW) == composer.surface &&
           EGL_GetCurrentSurface(EGL_READ) == composer.surface;
}

// The private GLES context has its own program, bindings and render state. Both contexts use
// the same ANGLE backend and share the layer textures and GPU synchronization objects.
template <typename Operation>
EGLint WithWorker(const Composer &composer, Operation &&operation)
{
    if (!EGL_MakeCurrent(composer.display, composer.surface, composer.surface, composer.worker))
    {
        EGLint error = EGL_GetError();
        EGL_MakeCurrent(composer.display, composer.surface, composer.surface, composer.owner);
        return error;
    }
    EGLint error = operation();
    if (!EGL_MakeCurrent(composer.display, composer.surface, composer.surface, composer.owner))
    {
        return EGL_GetError();
    }
    return error;
}

void DeleteImage(LayerImage &image)
{
    const GLuint textures[] = {image.color, image.depth, image.motion};
    GL_DeleteTextures(3, textures);
    image = {};
}

EGLint AllocateImage(LayerImage &image,
                     EGLint width,
                     EGLint height,
                     EGLint flags,
                     [[maybe_unused]] EGLDisplay temporalDisplay = EGL_NO_DISPLAY)
{
    LayerImage replacement;
    replacement.width        = width;
    replacement.height       = height;
    replacement.storageFlags = flags;
    const bool depth         = (flags & EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE) != 0;
    const bool motion        = (flags & EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE) != 0;
    GLuint textures[3]       = {};
    GL_GenTextures(1 + depth + motion, textures);
    replacement.color  = textures[0];
    replacement.depth  = textures[1];
    replacement.motion = textures[2];

    GL_ActiveTexture(GL_TEXTURE0);
    GL_BindTexture(GL_TEXTURE_2D, replacement.color);
    const bool hdr = (flags & EGL_COMPOSITOR_LAYER_FLOAT_COLOR_BIT_NGE) != 0;
    bool allocated = false;
#if defined(ANGLE_ENABLE_NGE_METALFX)
    if (temporalDisplay != EGL_NO_DISPLAY)
    {
        allocated = composer::BindMetalFxOutput(gl::GetValidGlobalContext(), temporalDisplay, width,
                                                height, hdr);
    }
#endif
    if (!allocated)
    {
        GL_TexStorage2D(GL_TEXTURE_2D, 1, hdr ? GL_RGBA16F : GL_RGBA8, width, height);
    }
    if (depth)
    {
        GL_BindTexture(GL_TEXTURE_2D, replacement.depth);
        GL_TexStorage2D(GL_TEXTURE_2D, 1, motion ? GL_DEPTH_COMPONENT32F : GL_DEPTH_COMPONENT24,
                        width, height);
    }
    if (motion)
    {
        GL_BindTexture(GL_TEXTURE_2D, replacement.motion);
        GL_TexStorage2D(GL_TEXTURE_2D, 1, GL_RG16F, width, height);
    }
    GLuint framebuffer = 0;
    GL_GenFramebuffers(1, &framebuffer);
    GL_BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    GL_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, replacement.color,
                            0);
    if (depth)
    {
        GL_FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                                replacement.depth, 0);
    }
    if (motion)
    {
        GL_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D,
                                replacement.motion, 0);
    }
    const GLenum completeness = GL_CheckFramebufferStatus(GL_FRAMEBUFFER);
    GL_BindFramebuffer(GL_FRAMEBUFFER, 0);
    GL_DeleteFramebuffers(1, &framebuffer);
    GL_BindTexture(GL_TEXTURE_2D, 0);

    const GLenum error = GL_GetError();
    if (error != GL_NO_ERROR || completeness != GL_FRAMEBUFFER_COMPLETE)
    {
        DeleteImage(replacement);
        return error == GL_OUT_OF_MEMORY ? EGL_BAD_ALLOC : EGL_BAD_MATCH;
    }
    DeleteImage(image);
    image = replacement;
    return EGL_SUCCESS;
}

// The presented color is already at display resolution. FSR cannot use a larger
// render extent for its motion field. Keep the two auxiliary samples co-sited:
// interpolating velocities across depth discontinuities creates false motion.
bool ResolveSupersampledInputs(Composer &composer,
                               const LayerImage &image,
                               EGLint width,
                               EGLint height,
                               EGLCompositorTemporalNGE &frame)
{
    LayerImage &target = composer.interpolationInputs;
    if (target.width != width || target.height != height)
    {
        DeleteImage(target);
        GLuint textures[2] = {};
        GL_GenTextures(2, textures);
        target.motion = textures[0];
        target.depth  = textures[1];
        GL_ActiveTexture(GL_TEXTURE0);
        GL_BindTexture(GL_TEXTURE_2D, target.motion);
        GL_TexStorage2D(GL_TEXTURE_2D, 1, GL_RG16F, width, height);
        GL_BindTexture(GL_TEXTURE_2D, target.depth);
        GL_TexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT32F, width, height);
        GL_BindTexture(GL_TEXTURE_2D, 0);
        target.width  = width;
        target.height = height;
    }

    GLuint *buffers = composer.interpolationBuffers;
    if (!buffers[0])
    {
        GL_GenFramebuffers(2, buffers);
    }
    auto attach = [](GLenum binding, GLuint buffer, const LayerImage &inputs) {
        GL_BindFramebuffer(binding, buffer);
        GL_FramebufferTexture2D(binding, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, inputs.motion, 0);
        GL_FramebufferTexture2D(binding, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, inputs.depth, 0);
    };
    attach(GL_READ_FRAMEBUFFER, buffers[0], image);
    attach(GL_DRAW_FRAMEBUFFER, buffers[1], target);
    GL_BlitFramebuffer(0, 0, image.width, image.height, 0, 0, width, height,
                       GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    attach(GL_READ_FRAMEBUFFER, buffers[0], LayerImage{});
    attach(GL_DRAW_FRAMEBUFFER, buffers[1], LayerImage{});
    GL_BindFramebuffer(GL_FRAMEBUFFER, 0);
    if (GL_GetError() != GL_NO_ERROR)
    {
        DeleteImage(target);
        return false;
    }

    const float sx = static_cast<float>(width) / image.width;
    const float sy = static_cast<float>(height) / image.height;
    frame.jitterX *= sx;
    frame.jitterY *= sy;
    frame.motionScaleX *= sx;
    frame.motionScaleY *= sy;
    return true;
}

GLuint CompileShader(GLenum type, GLsizei count, const char *const *source)
{
    GLuint shader = GL_CreateShader(type);
    if (shader == 0)
    {
        return 0;
    }
    GL_ShaderSource(shader, count, source, nullptr);
    GL_CompileShader(shader);

    GLint compiled = 0;
    GL_GetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled == 0)
    {
        GL_DeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint CreateProgram(GLsizei count, const char *const *fragmentSources)
{
    const char *vertexSource = egl::composer::kVertexShader;
    GLuint vertex            = CompileShader(GL_VERTEX_SHADER, 1, &vertexSource);
    GLuint fragment          = CompileShader(GL_FRAGMENT_SHADER, count, fragmentSources);
    GLuint program           = 0;
    GLint linked             = 0;
    if (vertex != 0 && fragment != 0)
    {
        program = GL_CreateProgram();
        if (program != 0)
        {
            GL_AttachShader(program, vertex);
            GL_AttachShader(program, fragment);
            GL_LinkProgram(program);
            GL_GetProgramiv(program, GL_LINK_STATUS, &linked);
        }
    }
    GL_DeleteShader(vertex);
    GL_DeleteShader(fragment);
    if (linked == 0)
    {
        GL_DeleteProgram(program);
        return 0;
    }

    return program;
}

EGLint InitializeRenderer(Composer &composer)
{
    if (composer.program != 0)
    {
        return EGL_SUCCESS;
    }
    const char *fragmentSources[] = {egl::composer::kFragmentPreamble, egl::composer::kSgsr1Kernel,
                                     egl::composer::kFragmentBody};
    const GLuint program = CreateProgram(3, fragmentSources);
    if (!program)
    {
        return EGL_BAD_ALLOC;
    }

    GL_GenVertexArrays(1, &composer.vertices);
    GL_GenSamplers(2, composer.samplers);
    GL_GenFramebuffers(1, &composer.scratchFramebuffer);
    for (GLuint sampler : composer.samplers)
    {
        GL_SamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        GL_SamplerParameteri(sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    GL_SamplerParameteri(composer.samplers[0], GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    GL_SamplerParameteri(composer.samplers[0], GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    GL_SamplerParameteri(composer.samplers[1], GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    GL_SamplerParameteri(composer.samplers[1], GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    GL_UseProgram(program);
    GL_Uniform1i(GL_GetUniformLocation(program, "colorTex"), 0);
    GL_Uniform1i(GL_GetUniformLocation(program, "depthTex"), 1);
    composer.filterLocation     = GL_GetUniformLocation(program, "filterMode");
    composer.blendLocation      = GL_GetUniformLocation(program, "blendMode");
    composer.depthLocation      = GL_GetUniformLocation(program, "useDepth");
    composer.colorRangeLocation = GL_GetUniformLocation(program, "colorRange");
    composer.sourceLocation     = GL_GetUniformLocation(program, "sourceRect");
    composer.hdrOutputLocation  = GL_GetUniformLocation(program, "hdrOutput");

    if (GL_GetError() != GL_NO_ERROR)
    {
        GL_DeleteFramebuffers(1, &composer.scratchFramebuffer);
        GL_DeleteSamplers(2, composer.samplers);
        GL_DeleteVertexArrays(1, &composer.vertices);
        GL_UseProgram(0);
        GL_DeleteProgram(program);
        return EGL_BAD_ALLOC;
    }
    composer.program = program;
    return EGL_SUCCESS;
}

std::unique_ptr<composer::TemporalScaler> CreateTemporalScaler(gl::Context *context)
{
#if defined(ANGLE_ENABLE_NGE_METALFX)
    if (auto scaler = composer::CreateMetalFxScaler(context))
    {
        return scaler;
    }
#endif
#if defined(ANGLE_ENABLE_NGE_FSR31)
    return composer::CreateFsr31Scaler(context);
#else
    return nullptr;
#endif
}

bool FullSource(const EGLCompositorLayerNGE &layer)
{
    return layer.sourceX == 0 && layer.sourceY == 0 &&
           ((layer.sourceWidth == 0 && layer.sourceHeight == 0) ||
            (layer.sourceWidth == 1 && layer.sourceHeight == 1));
}

// GLES texture row zero is the bottom row in display coordinates. The native effects
// address that same memory as row zero and take the displacement of rasterized geometry,
// opposite to the sampling offset. Motion already denotes a displacement, not a sample.
EGLCompositorTemporalNGE NativeTemporalInputs(EGLCompositorTemporalNGE frame)
{
    frame.jitterX = -frame.jitterX;
    frame.motionScaleY = -frame.motionScaleY;
    return frame;
}

GLuint ScaleTemporal(Composer &composer,
                     const EGLCompositorLayerNGE &layer,
                     LayerImage &image,
                     EGLint width,
                     EGLint height)
{
    image.minTemporalWidth = image.minTemporalHeight = 0;
    if (!composer.temporalSupported || !layer.temporal || !image.motion ||
        layer.filter != EGL_COMPOSITOR_FILTER_QUALITY_NGE || !FullSource(layer) ||
        layer.blend != EGL_COMPOSITOR_BLEND_OPAQUE_NGE || image.width > width ||
        image.height > height)
    {
        return 0;
    }
    if (composer.maxTemporalUpscale > 0)
    {
        // Use the destination rectangle of this layer, including non-fullscreen projections.
        image.minTemporalWidth = static_cast<int>(std::ceil(width / composer.maxTemporalUpscale));
        image.minTemporalHeight = static_cast<int>(std::ceil(height / composer.maxTemporalUpscale));
        if (image.width < image.minTemporalWidth || image.height < image.minTemporalHeight)
            return 0;
    }
    TemporalLayer &history = composer.temporalLayers[layer.layer];
    history.lastRequested  = composer.frameNumber;
    gl::Context *context   = gl::GetValidGlobalContext();
    if (!history.scaler)
    {
        history.scaler = CreateTemporalScaler(context);
        if (!history.scaler)
        {
            return 0;
        }
    }

    const EGLint colorFlags = image.storageFlags & EGL_COMPOSITOR_LAYER_FLOAT_COLOR_BIT_NGE;
    const bool newOutput    = history.output.width != width || history.output.height != height ||
                              history.output.storageFlags != colorFlags;
    if (newOutput &&
        AllocateImage(history.output, width, height, colorFlags, composer.display) != EGL_SUCCESS)
    {
        return 0;
    }
    const bool reset = newOutput || history.lastFrame == 0 ||
                       history.lastFrame + 1 != composer.frameNumber ||
                       (layer.temporal->flags & EGL_COMPOSITOR_RESET_HISTORY_BIT_NGE) != 0;
    if (!history.scaler->scale(context,
                               {image.color, image.depth, image.motion, history.output.color,
                                static_cast<GLuint>(std::min(image.requestedWidth, width)),
                                static_cast<GLuint>(std::min(image.requestedHeight, height)),
                                (layer.temporal->flags & EGL_COMPOSITOR_RAY_GUIDES_BIT_NGE)
                                    ? reinterpret_cast<const EGLCompositorRayGuidesNGE *>(layer.temporal)
                                    : nullptr},
                               NativeTemporalInputs(*layer.temporal), composer.temporalSharpness, reset))
    {
        history.lastFrame = 0;
        return 0;
    }
    history.lastFrame   = composer.frameNumber;
    ++composer.temporalLayersUsed;
    return history.output.color;
}

EGLint DrawLayers(Composer &composer,
                  const EGLCompositorLayerNGE *layers,
                  EGLint count,
                  EGLint outputWidth,
                  EGLint outputHeight,
                  GLuint framebuffer,
                  const std::vector<GLuint> &resolved)
{
    GL_BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    GL_Uniform2f(composer.hdrOutputLocation, 0, 0);
    GL_BindVertexArray(composer.vertices);
    GL_BindSampler(0, composer.samplers[0]);
    GL_BindSampler(1, composer.samplers[1]);
    GL_DepthMask(GL_TRUE);
    const GLfloat black[] = {0, 0, 0, 0};
    GL_ClearBufferfv(GL_COLOR, 0, black);
    if ((!framebuffer || framebuffer == composer.hdrFramebuffer) && composer.surfaceHasDepth)
    {
        const GLfloat farDepth = 1;
        GL_ClearBufferfv(GL_DEPTH, 0, &farDepth);
    }
    GL_BlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    for (EGLint i = 0; i < count; ++i)
    {
        const EGLCompositorLayerNGE &layer = layers[i];
        const LayerImage &image            = composer.images.at(layer.layer);
        const auto x0 = static_cast<EGLint>(std::lround(layer.x * outputWidth));
        const auto y0 = static_cast<EGLint>(std::lround(layer.y * outputHeight));
        const auto x1 = static_cast<EGLint>(std::lround((layer.x + layer.width) * outputWidth));
        const auto y1 = static_cast<EGLint>(std::lround((layer.y + layer.height) * outputHeight));
        const EGLint width  = x1 - x0;
        const EGLint height = y1 - y0;
        if (width <= 0 || height <= 0)
        {
            continue;
        }
        const GLuint temporalColor = resolved[i];
        const bool filtering =
            temporalColor == 0 && (layer.filter == EGL_COMPOSITOR_FILTER_FAST_NGE ||
                                   layer.filter == EGL_COMPOSITOR_FILTER_QUALITY_NGE);
        const float sourceWidth  = layer.sourceWidth == 0 ? 1 : layer.sourceWidth;
        const float sourceHeight = layer.sourceHeight == 0 ? 1 : layer.sourceHeight;
        const float inputWidth   = image.width * sourceWidth;
        const float inputHeight  = image.height * sourceHeight;
        const bool upscale       = filtering && inputWidth <= width && inputHeight <= height &&
                                   (inputWidth < width || inputHeight < height);
        const bool needsAA =
            filtering && (layer.flags & EGL_COMPOSITOR_SOURCE_ANTIALIASED_BIT_NGE) == 0;
        GLuint color = temporalColor ? temporalColor : image.color;
        if (upscale && needsAA)
        {
            composer.lastScratchUse = composer.frameNumber;
            const EGLint scratchFormat =
                image.storageFlags & EGL_COMPOSITOR_LAYER_FLOAT_COLOR_BIT_NGE;
            if (composer.scratch.width != image.width || composer.scratch.height != image.height ||
                composer.scratch.storageFlags != scratchFormat)
            {
                EGLint error =
                    AllocateImage(composer.scratch, image.width, image.height, scratchFormat);
                if (error != EGL_SUCCESS)
                {
                    return error;
                }
            }
            GL_BindFramebuffer(GL_FRAMEBUFFER, composer.scratchFramebuffer);
            GL_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                    composer.scratch.color, 0);
            GL_Disable(GL_BLEND);
            GL_Disable(GL_DEPTH_TEST);
            const auto sourceX = static_cast<GLint>(std::lround(layer.sourceX * image.width));
            const auto sourceY = static_cast<GLint>(std::lround(layer.sourceY * image.height));
            const auto sourceRight =
                static_cast<GLint>(std::lround((layer.sourceX + sourceWidth) * image.width));
            const auto sourceTop =
                static_cast<GLint>(std::lround((layer.sourceY + sourceHeight) * image.height));
            GL_Viewport(std::min(sourceX, image.width - 1), std::min(sourceY, image.height - 1),
                        std::max(1, sourceRight - sourceX), std::max(1, sourceTop - sourceY));
            GL_Uniform1i(composer.filterLocation, 2);
            GL_Uniform1i(composer.blendLocation, EGL_COMPOSITOR_BLEND_PREMULTIPLIED_NGE);
            GL_Uniform1i(composer.depthLocation, 0);
            GL_Uniform1f(composer.colorRangeLocation, layer.colorRange > 0 ? layer.colorRange : 1);
            GL_Uniform4f(composer.sourceLocation, layer.sourceX, layer.sourceY, sourceWidth,
                         sourceHeight);
            GL_ActiveTexture(GL_TEXTURE1);
            GL_BindTexture(GL_TEXTURE_2D, image.color);
            GL_ActiveTexture(GL_TEXTURE0);
            GL_BindTexture(GL_TEXTURE_2D, image.color);
            GL_DrawArrays(GL_TRIANGLES, 0, 3);
            GL_BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
            color = composer.scratch.color;
        }

        const bool depthTest  = (layer.flags & EGL_COMPOSITOR_DEPTH_TEST_BIT_NGE) != 0;
        const bool depthWrite = (layer.flags & EGL_COMPOSITOR_DEPTH_WRITE_BIT_NGE) != 0;
        const bool useDepth   = depthTest || depthWrite;
        if (useDepth)
        {
            GL_Enable(GL_DEPTH_TEST);
            GL_DepthFunc(depthTest ? GL_LEQUAL : GL_ALWAYS);
        }
        else
        {
            GL_Disable(GL_DEPTH_TEST);
        }
        GL_DepthMask(depthWrite ? GL_TRUE : GL_FALSE);
        if (layer.blend == EGL_COMPOSITOR_BLEND_OPAQUE_NGE)
        {
            GL_Disable(GL_BLEND);
        }
        else
        {
            GL_Enable(GL_BLEND);
        }

        GL_Viewport(x0, y0, width, height);
        const bool uiFilter = layer.filter >= EGL_COMPOSITOR_FILTER_UI_NORMAL_NGE &&
                              (inputWidth < width || inputHeight < height);
        GL_Uniform1i(composer.filterLocation, uiFilter ? layer.filter : upscale ? 1 : (needsAA ? 2 : 0));
        GL_Uniform1i(composer.blendLocation, layer.blend);
        const bool reversedDepth =
            layer.temporal && (layer.temporal->flags & EGL_COMPOSITOR_REVERSED_DEPTH_BIT_NGE);
        GL_Uniform1i(composer.depthLocation, useDepth ? (reversedDepth ? 2 : 1) : 0);
        GL_Uniform1f(composer.colorRangeLocation, layer.colorRange > 0 ? layer.colorRange : 1);
        GL_Uniform4f(composer.sourceLocation, layer.sourceX, layer.sourceY, sourceWidth,
                     sourceHeight);
        GL_ActiveTexture(GL_TEXTURE1);
        GL_BindTexture(GL_TEXTURE_2D, useDepth ? image.depth : color);
        GL_ActiveTexture(GL_TEXTURE0);
        GL_BindTexture(GL_TEXTURE_2D, color);
        GL_DrawArrays(GL_TRIANGLES, 0, 3);
    }
    GL_BindTexture(GL_TEXTURE_2D, 0);
    GL_ActiveTexture(GL_TEXTURE1);
    GL_BindTexture(GL_TEXTURE_2D, 0);
    if (GL_GetError() != GL_NO_ERROR)
    {
        return EGL_BAD_ALLOC;
    }
    return EGL_SUCCESS;
}

EGLint DrawResolvedHdr(Composer &composer,
                       const EGLCompositorLayerNGE *layers,
                       EGLint count,
                       EGLint width,
                       EGLint height,
                       GLuint scene)
{
    if (!composer.resolvedProgram)
    {
        const char *source = composer::kResolvedFragment;
        composer.resolvedProgram = CreateProgram(1, &source);
        if (!composer.resolvedProgram)
        {
            return EGL_BAD_ALLOC;
        }
        GL_UseProgram(composer.resolvedProgram);
        GL_Uniform1i(GL_GetUniformLocation(composer.resolvedProgram, "sceneTex"), 0);
        GL_Uniform1i(GL_GetUniformLocation(composer.resolvedProgram, "overlayTex"), 1);
        GL_Uniform1i(GL_GetUniformLocation(composer.resolvedProgram, "foregroundTex"), 2);
        composer.resolvedBlend = GL_GetUniformLocation(composer.resolvedProgram, "blendModes");
        composer.resolvedHdr   = GL_GetUniformLocation(composer.resolvedProgram, "hdrOutput");
    }
    else
    {
        GL_UseProgram(composer.resolvedProgram);
    }
    GL_BindFramebuffer(GL_FRAMEBUFFER, 0);
    GL_BindVertexArray(composer.vertices);
    GL_Disable(GL_BLEND);
    GL_Disable(GL_DEPTH_TEST);
    GL_DepthMask(GL_FALSE);
    GL_Viewport(0, 0, width, height);
    GL_Uniform2i(composer.resolvedBlend, count > 1 ? layers[1].blend : 0,
                 count > 2 ? layers[2].blend : 0);
    GL_Uniform2f(composer.resolvedHdr, composer.hdrOutput.headroom,
                 composer.hdrOutput.referenceWhite);
    // Bind complete textures even for disabled sampler branches.
    for (EGLint i = 0; i < 3; ++i)
    {
        const GLuint color = i > 0 && i < count ? composer.images.at(layers[i].layer).color : scene;
        GL_ActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(i));
        GL_BindSampler(static_cast<GLuint>(i), composer.samplers[1]);
        GL_BindTexture(GL_TEXTURE_2D, color);
    }
    GL_DrawArrays(GL_TRIANGLES, 0, 3);
    for (EGLint i = 2; i >= 0; --i)
    {
        GL_ActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(i));
        GL_BindTexture(GL_TEXTURE_2D, 0);
    }
    GL_UseProgram(composer.program);
    return GL_GetError() == GL_NO_ERROR ? EGL_SUCCESS : EGL_BAD_ALLOC;
}

EGLint PresentLayers(Composer &composer,
                     const EGLCompositorLayerNGE *layers,
                     EGLint count,
                     EGLint width,
                     EGLint height,
                     const std::vector<GLuint> &resolved)
{
    if (composer.hdrOutput.referenceWhite == 0)
    {
        return DrawLayers(composer, layers, count, width, height, 0, resolved);
    }

    // A native-sized resolved image and up to two 1:1 overlays need only one store.
    // Keep the general compositor for crops, depth, filtered and additional layers.
    const auto fullScreen = [](const EGLCompositorLayerNGE &layer) {
        return layer.x == 0 && layer.y == 0 && layer.width == 1 && layer.height == 1 &&
               FullSource(layer) && !(layer.flags & (EGL_COMPOSITOR_DEPTH_TEST_BIT_NGE |
                                                     EGL_COMPOSITOR_DEPTH_WRITE_BIT_NGE));
    };
    const auto nativeOverlay = [&](const EGLCompositorLayerNGE &layer) {
        const auto &image = composer.images.at(layer.layer);
        return fullScreen(layer) && image.width == width && image.height == height &&
               layer.blend != EGL_COMPOSITOR_BLEND_OPAQUE_NGE &&
               (layer.filter == EGL_COMPOSITOR_FILTER_LINEAR_NGE ||
                layer.filter >= EGL_COMPOSITOR_FILTER_UI_NORMAL_NGE);
    };
    if (count >= 1 && count <= 3 && resolved[0] && fullScreen(layers[0]) &&
        layers[0].blend == EGL_COMPOSITOR_BLEND_OPAQUE_NGE &&
        std::all_of(layers + 1, layers + count, nativeOverlay))
    {
        return DrawResolvedHdr(composer, layers, count, width, height, resolved[0]);
    }

    auto &image = composer.hdrComposition;
    if (image.width != width || image.height != height)
    {
        const EGLint storage = EGL_COMPOSITOR_LAYER_FLOAT_COLOR_BIT_NGE |
                               (composer.surfaceHasDepth ? EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE : 0);
        const EGLint error = AllocateImage(image, width, height, storage);
        if (error != EGL_SUCCESS)
        {
            return error;
        }
        if (!composer.hdrFramebuffer)
        {
            GL_GenFramebuffers(1, &composer.hdrFramebuffer);
        }
        GL_BindFramebuffer(GL_FRAMEBUFFER, composer.hdrFramebuffer);
        GL_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, image.color, 0);
        if (image.depth)
        {
            GL_FramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, image.depth,
                                    0);
        }
    }
    const EGLint error =
        DrawLayers(composer, layers, count, width, height, composer.hdrFramebuffer, resolved);
    if (error != EGL_SUCCESS)
    {
        return error;
    }

    // Apply the display range once, after compositing scene and UI in relative linear light.
    GL_BindFramebuffer(GL_FRAMEBUFFER, 0);
    GL_Disable(GL_BLEND);
    GL_Disable(GL_DEPTH_TEST);
    GL_DepthMask(GL_FALSE);
    GL_Viewport(0, 0, width, height);
    GL_Uniform1i(composer.filterLocation, 0);
    GL_Uniform1i(composer.blendLocation, EGL_COMPOSITOR_BLEND_PREMULTIPLIED_NGE);
    GL_Uniform1i(composer.depthLocation, 0);
    GL_Uniform4f(composer.sourceLocation, 0, 0, 1, 1);
    GL_Uniform2f(composer.hdrOutputLocation, composer.hdrOutput.headroom,
                 composer.hdrOutput.referenceWhite);
    GL_ActiveTexture(GL_TEXTURE0);
    GL_BindTexture(GL_TEXTURE_2D, image.color);
    GL_DrawArrays(GL_TRIANGLES, 0, 3);
    GL_BindTexture(GL_TEXTURE_2D, 0);
    return GL_GetError() == GL_NO_ERROR ? EGL_SUCCESS : EGL_BAD_ALLOC;
}

EGLint ComposeFrame(Composer &composer,
                    const EGLCompositorLayerNGE *layers,
                    EGLint count,
                    EGLint width,
                    EGLint height)
{
    EGLint error = InitializeRenderer(composer);
    if (error != EGL_SUCCESS)
    {
        return error;
    }
    ++composer.frameNumber;
    composer.temporalLayersUsed = 0;
    composer.generatedFrames    = 0;
    std::vector<GLuint> resolved(count);
    for (EGLint i = 0; i < count; ++i)
    {
        const auto &layer = layers[i];
        const auto w      = static_cast<EGLint>(std::lround((layer.x + layer.width) * width) -
                                                std::lround(layer.x * width));
        const auto h      = static_cast<EGLint>(std::lround((layer.y + layer.height) * height) -
                                                std::lround(layer.y * height));
        resolved[i]       = ScaleTemporal(composer, layer, composer.images.at(layer.layer), w, h);
    }
    // Interpolate the opaque scene. Recompose the overlays at their own resolution on both frames.
    const bool interpolate =
        composer.interpolationSupported && count > 0 && layers[0].temporal &&
        (layers[0].flags & EGL_COMPOSITOR_GENERATE_FRAME_BIT_NGE) &&
        layers[0].blend == EGL_COMPOSITOR_BLEND_OPAQUE_NGE && layers[0].x == 0 &&
        layers[0].y == 0 && layers[0].width == 1 && layers[0].height == 1 &&
        FullSource(layers[0]) && std::none_of(layers, layers + count, [](const auto &layer) {
            return layer.flags &
                   (EGL_COMPOSITOR_DEPTH_TEST_BIT_NGE | EGL_COMPOSITOR_DEPTH_WRITE_BIT_NGE);
        });
    if (interpolate)
    {
        composer.lastInterpolationUse = composer.frameNumber;
        const auto &layer   = layers[0];
        const auto &image   = composer.images.at(layer.layer);
        auto frame          = NativeTemporalInputs(*layer.temporal);
        const EGLint format = image.storageFlags & EGL_COMPOSITOR_LAYER_FLOAT_COLOR_BIT_NGE;
        bool reset =
            composer.previousFrame == 0 || composer.previousFrame + 1 != composer.frameNumber ||
            composer.previousLayer != layer.layer || composer.previousInputWidth != image.width ||
            composer.previousInputHeight != image.height ||
            (frame.flags & EGL_COMPOSITOR_RESET_HISTORY_BIT_NGE);
        // A temporal resolve already produced the HUD-free opaque scene at output size.
        // Rotate that output with the previous image so the next resolve cannot overwrite it.
        LayerImage &current = resolved[0] ? composer.temporalLayers.at(layer.layer).output
                                         : composer.current;
        for (auto *texture : {&current, &composer.previous, &composer.generated})
        {
            if (texture->width != width || texture->height != height ||
                texture->storageFlags != format)
            {
                reset = true;
                error = AllocateImage(*texture, width, height, format, composer.display);
                if (error != EGL_SUCCESS)
                {
                    return error;
                }
            }
        }
        if (!resolved[0])
        {
            if (!composer.interpolationFramebuffer)
            {
                GL_GenFramebuffers(1, &composer.interpolationFramebuffer);
            }
            GL_BindFramebuffer(GL_FRAMEBUFFER, composer.interpolationFramebuffer);
            GL_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                    current.color, 0);
            error = DrawLayers(composer, layers, 1, width, height, composer.interpolationFramebuffer,
                               resolved);
            if (error != EGL_SUCCESS)
            {
                return error;
            }
            GL_BindFramebuffer(GL_FRAMEBUFFER, 0);
        }
        auto *context = gl::GetValidGlobalContext();
        // A supersampled allocation failure must not hold the native-size path
        // in cooldown. Both requests have the same resolved dimensions.
        if (composer.previousFrame == 0 &&
            (composer.previousInputWidth != image.width || composer.previousInputHeight != image.height))
        {
            composer.interpolator.reset();
        }
        if (!composer.interpolator)
        {
            composer.interpolator = CreateTemporalScaler(context);
        }
        const bool supersampled = image.width > width || image.height > height;
        if (!supersampled && composer.interpolationInputs.width)
        {
            DeleteImage(composer.interpolationInputs);
        }
        const LayerImage &inputs = supersampled ? composer.interpolationInputs : image;
        const bool generated =
            composer.interpolator &&
            (!supersampled || ResolveSupersampledInputs(composer, image, width, height, frame)) &&
            composer.interpolator->interpolate(
                context,
                {current.color, inputs.depth, inputs.motion, composer.generated.color,
                 static_cast<GLuint>(std::min(image.requestedWidth, width)),
                 static_cast<GLuint>(std::min(image.requestedHeight, height))},
                reset ? current.color : composer.previous.color, frame, reset);
        if (generated && !reset)
        {
            resolved[0] = composer.generated.color;
            error       = PresentLayers(composer, layers, count, width, height, resolved);
            if (error != EGL_SUCCESS || !EGL_SwapBuffers(composer.display, composer.surface))
            {
                return error != EGL_SUCCESS ? error : EGL_GetError();
            }
            composer.generatedFrames = 1;
            ++composer.presentedFrames;
        }
        composer.previousFrame       = generated ? composer.frameNumber : 0;
        composer.previousLayer       = layer.layer;
        composer.previousInputWidth  = image.width;
        composer.previousInputHeight = image.height;
        resolved[0]                  = current.color;
        std::swap(current, composer.previous);
    }
    error = PresentLayers(composer, layers, count, width, height, resolved);
    // Keep resources through a short gap in motion inputs. Retire inactive effects on the
    // worker while its framebuffer bindings and the device queue are still accessible.
    constexpr EGLuint64KHR kIdleFrames = 12;
    if (composer.lastInterpolationUse != 0 &&
        composer.frameNumber - composer.lastInterpolationUse >= kIdleFrames)
    {
        composer.interpolator.reset();
        GL_DeleteFramebuffers(1, &composer.interpolationFramebuffer);
        composer.interpolationFramebuffer = 0;
        DeleteImage(composer.current);
        DeleteImage(composer.previous);
        DeleteImage(composer.generated);
        DeleteImage(composer.interpolationInputs);
        composer.previousFrame = 0;
        composer.lastInterpolationUse = 0;
    }
    for (auto it = composer.temporalLayers.begin(); it != composer.temporalLayers.end();)
    {
        if (composer.frameNumber - it->second.lastRequested >= kIdleFrames)
        {
            DeleteImage(it->second.output);
            it = composer.temporalLayers.erase(it);
        }
        else
        {
            ++it;
        }
    }
    if (composer.scratch.color && composer.frameNumber - composer.lastScratchUse >= kIdleFrames)
    {
        GL_BindFramebuffer(GL_FRAMEBUFFER, composer.scratchFramebuffer);
        GL_FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
        GL_BindFramebuffer(GL_FRAMEBUFFER, 0);
        DeleteImage(composer.scratch);
    }
    return error;
}

EGLCompositorNGE EGLAPIENTRY CreateCompositor(EGLDisplay display,
                                              EGLSurface surface,
                                              EGLConfig config)
{
    constexpr char kEntryPoint[] = "eglCreateCompositorNGE";
    if (display == EGL_NO_DISPLAY || EGL_GetCurrentDisplay() != display)
    {
        return ReportError(EGL_BAD_DISPLAY, kEntryPoint, "The display must be current");
    }
    if (surface == EGL_NO_SURFACE || EGL_GetCurrentSurface(EGL_DRAW) != surface ||
        EGL_GetCurrentSurface(EGL_READ) != surface)
    {
        return ReportError(EGL_BAD_SURFACE, kEntryPoint,
                           "Bind the presentation surface for drawing and reading");
    }
    const char *extensions = EGL_QueryString(display, EGL_EXTENSIONS);
    EGLContext owner       = EGL_GetCurrentContext();
    EGLint version         = 0;
    EGLint surfaceConfig   = 0;
    EGLint requestedConfig = 0;
    EGLint depthBits       = 0;
    if (!extensions ||
        std::string_view(extensions).find("EGL_NGE_compositor") == std::string_view::npos ||
        EGL_QueryAPI() != EGL_OPENGL_ES_API)
    {
        return ReportError(EGL_BAD_MATCH, kEntryPoint,
                           "The display must support the compositor and use GLES");
    }
    if (!EGL_QueryContext(display, owner, EGL_CONTEXT_CLIENT_VERSION, &version) ||
        !EGL_QuerySurface(display, surface, EGL_CONFIG_ID, &surfaceConfig) ||
        !EGL_GetConfigAttrib(display, config, EGL_CONFIG_ID, &requestedConfig) ||
        !EGL_GetConfigAttrib(display, config, EGL_DEPTH_SIZE, &depthBits))
    {
        return 0;
    }
    if (version < 3 || surfaceConfig != requestedConfig)
    {
        return ReportError(EGL_BAD_MATCH, kEntryPoint,
                           "The compositor requires GLES 3 and the surface's EGLConfig");
    }

    auto *context = gl::GetValidGlobalContext();
    const auto &displayExtensions = context->getDisplay()->getExtensions();
    const auto &floatColor = context->getTextureCaps().get(GL_RGBA16F);
    bool hdrSurface = false;
    if (displayExtensions.glColorspaceScrgbLinear && displayExtensions.pixelFormatFloat &&
        floatColor.textureAttachment && floatColor.blendable && floatColor.filterable)
    {
        EGLint colorspace = 0;
        EGLint componentType = 0;
        if (!EGL_QuerySurface(display, surface, EGL_GL_COLORSPACE, &colorspace) ||
            !EGL_GetConfigAttrib(display, config, EGL_COLOR_COMPONENT_TYPE_EXT, &componentType))
        {
            return 0;
        }
        hdrSurface = colorspace == EGL_GL_COLORSPACE_SCRGB_LINEAR_EXT &&
                     componentType == EGL_COLOR_COMPONENT_TYPE_FLOAT_EXT;
    }

    const EGLint attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLContext worker         = EGL_CreateContext(display, config, owner, attributes);
    if (worker == EGL_NO_CONTEXT)
    {
        return 0;
    }
    auto composer             = std::make_shared<Composer>();
    composer->display         = display;
    composer->surface         = surface;
    composer->owner           = owner;
    composer->worker          = worker;
    composer->surfaceHasDepth = depthBits > 0;
    composer->hdrSurface      = hdrSurface;
#if defined(ANGLE_ENABLE_NGE_METALFX)
    composer->temporalSupported = egl::composer::SupportsMetalFx(gl::GetValidGlobalContext());
    if (composer->temporalSupported)
        composer->maxTemporalUpscale = egl::composer::GetMetalFxMaximumUpscale(gl::GetValidGlobalContext());
    composer->interpolationSupported =
        egl::composer::SupportsMetalFxInterpolation(gl::GetValidGlobalContext());
#endif
#if defined(ANGLE_ENABLE_NGE_FSR31)
    composer->temporalSharpnessSupported = egl::composer::SupportsFsr31(gl::GetValidGlobalContext());
    composer->temporalSupported |= composer->temporalSharpnessSupported;
    composer->interpolationSupported |=
        egl::composer::SupportsFsr31Interpolation(gl::GetValidGlobalContext());
#endif
    GL_GetIntegerv(GL_MAX_TEXTURE_SIZE, &composer->maxTextureSize);

    Registry &registry  = GetRegistry();
    EGLCompositorNGE id = 0;
    {
        std::lock_guard<std::mutex> lock(registry.mutex);
        bool hasComposer = false;
        for (const auto &item : registry.composers)
        {
            hasComposer |= item.second->display == display && item.second->surface == surface;
        }
        if (!hasComposer && registry.nextId != 0)
        {
            id = registry.nextId++;
            registry.composers.emplace(id, std::move(composer));
        }
    }
    if (id == 0)
    {
        EGL_DestroyContext(display, worker);
        return ReportError(EGL_BAD_ACCESS, kEntryPoint, "Only one compositor can own a surface");
    }
    GetCurrentThread()->setSuccess();
    return id;
}

EGLBoolean EGLAPIENTRY DestroyCompositor(EGLDisplay display, EGLCompositorNGE id)
{
    constexpr char kEntryPoint[] = "eglDestroyCompositorNGE";
    auto composer                = FindComposer(display, id);
    if (!composer)
    {
        return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Unknown compositor");
    }
    std::lock_guard<std::mutex> lock(composer->mutex);
    if (!HasOwnerCurrent(*composer))
    {
        return ReportError(EGL_BAD_ACCESS, kEntryPoint,
                           "The owner context and surface must be current");
    }
    for (auto &item : composer->images)
    {
        DeleteImage(item.second);
    }
    for (auto &item : composer->temporalLayers)
    {
        DeleteImage(item.second.output);
    }
    DeleteImage(composer->scratch);
    DeleteImage(composer->hdrComposition);
    DeleteImage(composer->current);
    DeleteImage(composer->previous);
    DeleteImage(composer->generated);
    DeleteImage(composer->interpolationInputs);
    GL_DeleteFramebuffers(2, composer->interpolationBuffers);
    if (composer->program)
    {
        GL_DeleteProgram(composer->program);
    }
    if (composer->resolvedProgram)
    {
        GL_DeleteProgram(composer->resolvedProgram);
    }
    if (!EGL_DestroyContext(display, composer->worker))
    {
        return EGL_FALSE;
    }
    composer->destroyed = true;
    Registry &registry  = GetRegistry();
    std::lock_guard<std::mutex> registryLock(registry.mutex);
    registry.composers.erase(id);
    return EGL_TRUE;
}

EGLBoolean EGLAPIENTRY BeginFrame(EGLDisplay display, EGLCompositorNGE id)
{
    constexpr char kEntryPoint[] = "eglBeginCompositorFrameNGE";
    auto composer                = FindComposer(display, id);
    if (!composer)
    {
        return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Unknown compositor");
    }
    std::lock_guard<std::mutex> lock(composer->mutex);
    if (!HasOwnerCurrent(*composer) || composer->frameOpen)
    {
        return ReportError(EGL_BAD_ACCESS, kEntryPoint,
                           "Bind the owner context and finish the previous frame");
    }
    composer->frameOpen = true;
    GetCurrentThread()->setSuccess();
    return EGL_TRUE;
}

EGLBoolean EGLAPIENTRY SetHdrOutput(EGLDisplay display,
                                   EGLCompositorNGE id,
                                   const EGLCompositorHdrOutputNGE *output)
{
    constexpr char kEntryPoint[] = "eglSetCompositorHdrOutputNGE";
    auto composer                = FindComposer(display, id);
    if (!composer || !output || !std::isfinite(output->headroom) ||
        !std::isfinite(output->referenceWhite) || output->headroom < 1 ||
        output->referenceWhite <= 0 || output->headroom * output->referenceWhite > 65504.0f)
    {
        return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Invalid HDR output range");
    }
    std::lock_guard<std::mutex> lock(composer->mutex);
    if (!HasOwnerCurrent(*composer) || composer->frameOpen)
    {
        return ReportError(EGL_BAD_ACCESS, kEntryPoint,
                           "Set HDR output between frames with the owner current");
    }
    if (!composer->hdrSurface)
    {
        return ReportError(EGL_BAD_MATCH, kEntryPoint,
                           "HDR output requires a floating-point scRGB surface and FP16 blending");
    }
    composer->hdrOutput = *output;
    GetCurrentThread()->setSuccess();
    return EGL_TRUE;
}

EGLBoolean EGLAPIENTRY SetTargetFps(EGLDisplay display, EGLCompositorNGE id, EGLint fps)
{
    constexpr char kEntryPoint[] = "eglSetCompositorTargetFpsNGE";
    auto composer = FindComposer(display, id);
    if (!composer || fps <= 0) return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Invalid target FPS");
    std::lock_guard<std::mutex> lock(composer->mutex);
    if (!HasOwnerCurrent(*composer) || composer->frameOpen)
        return ReportError(EGL_BAD_ACCESS, kEntryPoint, "Set target FPS between frames");
    composer->targetFps = fps;
    GetCurrentThread()->setSuccess();
    return EGL_TRUE;
}

EGLBoolean EGLAPIENTRY SetTemporalSharpness(EGLDisplay display, EGLCompositorNGE id, EGLint thousandths)
{
    constexpr char kEntryPoint[] = "eglSetCompositorTemporalSharpnessNGE";
    auto composer = FindComposer(display, id);
    if (!composer || thousandths < 0 || thousandths > 1000)
        return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Sharpness must be between 0 and 1000");
    std::lock_guard<std::mutex> lock(composer->mutex);
    if (!HasOwnerCurrent(*composer) || composer->frameOpen)
        return ReportError(EGL_BAD_ACCESS, kEntryPoint, "Set sharpness between frames with the owner current");
    if (!composer->temporalSharpnessSupported)
        return ReportError(EGL_BAD_MATCH, kEntryPoint, "The active temporal scaler controls its own sharpness");
    composer->temporalSharpness = thousandths * 0.001f;
    GetCurrentThread()->setSuccess();
    return EGL_TRUE;
}

EGLBoolean EGLAPIENTRY AcquireLayer(EGLDisplay display,
                                    EGLCompositorNGE id,
                                    EGLuint64KHR layer,
                                    EGLint width,
                                    EGLint height,
                                    EGLint flags,
                                    EGLCompositorLayerImageNGE *result)
{
    constexpr char kEntryPoint[] = "eglAcquireCompositorLayerNGE";
    auto composer                = FindComposer(display, id);
    const bool adaptive = (flags & EGL_COMPOSITOR_LAYER_AUTO_SCALE_BIT_NGE) != 0;
    flags &= ~EGL_COMPOSITOR_LAYER_AUTO_SCALE_BIT_NGE;
    const bool matchSurface      = width == 0 && height == 0;
    const bool needsDepth        = (flags & EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE) != 0 &&
                                   (flags & EGL_COMPOSITOR_LAYER_DEPTH_BIT_NGE) == 0;
    if (!composer || !result || layer == 0 || (!matchSurface && (width < 1 || height < 1)) ||
        (flags & ~kStorageFlags) || needsDepth)
    {
        return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Invalid layer or storage description");
    }
    std::lock_guard<std::mutex> lock(composer->mutex);
    if (!HasOwnerCurrent(*composer) || !composer->frameOpen)
    {
        return ReportError(EGL_BAD_ACCESS, kEntryPoint,
                           "An open frame and current owner are required");
    }
    if (matchSurface && (!EGL_QuerySurface(display, composer->surface, EGL_WIDTH, &width) ||
                         !EGL_QuerySurface(display, composer->surface, EGL_HEIGHT, &height)))
    {
        return EGL_FALSE;
    }
    if (width <= 0 || height <= 0)
    {
        return ReportError(EGL_BAD_SURFACE, kEntryPoint,
                           "The surface currently has no drawable size");
    }
    if (width > composer->maxTextureSize || height > composer->maxTextureSize)
    {
        return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "The layer exceeds GL_MAX_TEXTURE_SIZE");
    }
    LayerImage &image = composer->images[layer];
    if (image.state != ImageState::Available)
    {
        return ReportError(EGL_BAD_ACCESS, kEntryPoint,
                           "A layer may only be acquired once per frame");
    }
    const EGLint requestedWidth  = width;
    const EGLint requestedHeight = height;
    if (adaptive)
    {
        EGLint surfaceWidth = 0;
        if (!EGL_QuerySurface(display, composer->surface, EGL_WIDTH, &surfaceWidth)) return EGL_FALSE;
        const float minimumRatio = (flags & EGL_COMPOSITOR_LAYER_MOTION_BIT_NGE)
                                       ? std::max(float(image.minTemporalWidth) / width,
                                                  float(image.minTemporalHeight) / height)
                                       : 0;
        const float ratio = composer->adaptiveLayers[layer].update(
            width, height, std::max(1, surfaceWidth), composer->targetFps, composer->presentationSeconds,
            composer->presentedFrames, minimumRatio);
        width = std::max(1, static_cast<int>(std::lround(width * static_cast<double>(ratio))));
        height = std::max(1, static_cast<int>(std::lround(height * static_cast<double>(ratio))));
    }
    else
    {
        composer->adaptiveLayers.erase(layer);
    }
    if (image.width != width || image.height != height || image.storageFlags != flags)
    {
        EGLint error =
            WithWorker(*composer, [&] { return AllocateImage(image, width, height, flags); });
        if (error != EGL_SUCCESS)
        {
            if (image.color == 0)
            {
                composer->images.erase(layer);
            }
            return ReportError(error, kEntryPoint, "Unable to allocate the requested layer");
        }
    }
    image.requestedWidth  = requestedWidth;
    image.requestedHeight = requestedHeight;
    image.state = ImageState::Acquired;
    *result     = {image.color, image.depth, image.motion, image.width, image.height};
    GetCurrentThread()->setSuccess();
    return EGL_TRUE;
}

EGLBoolean EGLAPIENTRY ReleaseLayer(EGLDisplay display, EGLCompositorNGE id, EGLuint64KHR layer)
{
    constexpr char kEntryPoint[] = "eglReleaseCompositorLayerNGE";
    auto composer                = FindComposer(display, id);
    if (!composer)
    {
        return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Unknown compositor");
    }
    std::lock_guard<std::mutex> lock(composer->mutex);
    auto item = composer->images.find(layer);
    if (!HasOwnerCurrent(*composer) || !composer->frameOpen || item == composer->images.end() ||
        item->second.state != ImageState::Acquired)
    {
        return ReportError(EGL_BAD_ACCESS, kEntryPoint,
                           "Release an acquired layer in its owner frame");
    }
    item->second.state = ImageState::Released;
    GetCurrentThread()->setSuccess();
    return EGL_TRUE;
}

EGLBoolean EGLAPIENTRY DestroyLayer(EGLDisplay display, EGLCompositorNGE id, EGLuint64KHR layer)
{
    constexpr char kEntryPoint[] = "eglDestroyCompositorLayerNGE";
    auto composer                = FindComposer(display, id);
    if (!composer)
    {
        return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Unknown compositor");
    }
    std::lock_guard<std::mutex> lock(composer->mutex);
    if (!HasOwnerCurrent(*composer) || composer->frameOpen)
    {
        return ReportError(EGL_BAD_ACCESS, kEntryPoint, "Destroy layers between frames");
    }
    auto item = composer->images.find(layer);
    if (item == composer->images.end())
    {
        return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Unknown layer");
    }
    DeleteImage(item->second);
    composer->images.erase(item);
    composer->adaptiveLayers.erase(layer);
    if (composer->previousLayer == layer)
    {
        composer->previousFrame = 0;
    }
    auto history = composer->temporalLayers.find(layer);
    if (history != composer->temporalLayers.end())
    {
        DeleteImage(history->second.output);
        composer->temporalLayers.erase(history);
    }
    GetCurrentThread()->setSuccess();
    return EGL_TRUE;
}

EGLBoolean EGLAPIENTRY CancelFrame(EGLDisplay display, EGLCompositorNGE id)
{
    constexpr char kEntryPoint[] = "eglCancelCompositorFrameNGE";
    auto composer                = FindComposer(display, id);
    if (!composer)
    {
        return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Unknown compositor");
    }
    std::lock_guard<std::mutex> lock(composer->mutex);
    if (!HasOwnerCurrent(*composer) || !composer->frameOpen)
    {
        return ReportError(EGL_BAD_ACCESS, kEntryPoint,
                           "An open frame and current owner are required");
    }
    composer->frameOpen = false;
    composer->lastPresent = {};
    composer->presentationSeconds = 0;
    ++composer->frameNumber;
    for (auto &item : composer->images)
    {
        item.second.state = ImageState::Available;
    }
    GetCurrentThread()->setSuccess();
    return EGL_TRUE;
}

EGLBoolean EGLAPIENTRY QueryCompositor(EGLDisplay display,
                                       EGLCompositorNGE id,
                                       EGLint attribute,
                                       EGLint *value)
{
    constexpr char kEntryPoint[] = "eglQueryCompositorNGE";
    auto composer                = FindComposer(display, id);
    if (!composer || !value)
    {
        return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Invalid compositor or query output");
    }
    std::lock_guard<std::mutex> lock(composer->mutex);
    if (!HasOwnerCurrent(*composer))
    {
        return ReportError(EGL_BAD_ACCESS, kEntryPoint,
                           "The owner context and surface must be current");
    }
    switch (attribute)
    {
        case EGL_COMPOSITOR_TEMPORAL_SUPPORTED_NGE:
            *value = composer->temporalSupported;
            break;
        case EGL_COMPOSITOR_LAST_TEMPORAL_LAYERS_NGE:
            *value = composer->temporalLayersUsed;
            break;
        case EGL_COMPOSITOR_FRAME_GENERATION_SUPPORTED_NGE:
            *value = composer->interpolationSupported;
            break;
        case EGL_COMPOSITOR_LAST_GENERATED_FRAMES_NGE:
            *value = composer->generatedFrames;
            break;
        case EGL_COMPOSITOR_VULKAN_UPSCALER_NGE:
            *value = 0;
            for (const auto &entry : composer->temporalLayers)
            {
                if (entry.second.scaler && entry.second.lastFrame == composer->frameNumber)
                {
                    *value = entry.second.scaler->vulkanUpscaler();
                    break;
                }
            }
            break;
        case EGL_COMPOSITOR_TEMPORAL_SHARPNESS_SUPPORTED_NGE:
            *value = composer->temporalSharpnessSupported;
            break;
        case EGL_COMPOSITOR_LAST_PRESENTED_FRAMES_NGE:
            *value = composer->presentedFrames;
            break;
        case EGL_COMPOSITOR_LAYER_SIZE_NGE:
            *value = sizeof(EGLCompositorLayerNGE);
            break;
        default:
            return ReportError(EGL_BAD_ATTRIBUTE, kEntryPoint, "Unknown compositor query");
    }
    GetCurrentThread()->setSuccess();
    return EGL_TRUE;
}

EGLBoolean EGLAPIENTRY EndFrame(EGLDisplay display,
                                EGLCompositorNGE id,
                                const EGLCompositorLayerNGE *layers,
                                EGLint count)
{
    constexpr char kEntryPoint[] = "eglEndCompositorFrameNGE";
    auto composer                = FindComposer(display, id);
    if (!composer || count < 0 || (count > 0 && !layers))
    {
        return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Invalid compositor or layer list");
    }
    std::lock_guard<std::mutex> lock(composer->mutex);
    if (!HasOwnerCurrent(*composer) || !composer->frameOpen)
    {
        return ReportError(EGL_BAD_ACCESS, kEntryPoint,
                           "An open frame and current owner are required");
    }
    for (const auto &item : composer->images)
    {
        if (item.second.state == ImageState::Acquired)
        {
            return ReportError(EGL_BAD_ACCESS, kEntryPoint,
                               "Release all acquired layers before presenting");
        }
    }
    if (static_cast<size_t>(count) > composer->images.size())
    {
        return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Invalid layer count");
    }
    std::set<EGLuint64KHR> selected;
    for (EGLint i = 0; i < count; ++i)
    {
        const EGLCompositorLayerNGE &layer = layers[i];
        auto image                         = composer->images.find(layer.layer);
        if (image == composer->images.end() || image->second.state != ImageState::Released ||
            !selected.insert(layer.layer).second || !std::isfinite(layer.x) ||
            !std::isfinite(layer.y) || !std::isfinite(layer.width) ||
            !std::isfinite(layer.height) || layer.x < 0 || layer.y < 0 || layer.width <= 0 ||
            layer.height <= 0 || layer.x + layer.width > 1 || layer.y + layer.height > 1 ||
            (layer.flags & ~kLayerFlags) != 0 || layer.filter < EGL_COMPOSITOR_FILTER_LINEAR_NGE ||
            layer.filter > EGL_COMPOSITOR_FILTER_UI_QUALITY_NGE ||
            layer.blend < EGL_COMPOSITOR_BLEND_OPAQUE_NGE ||
            layer.blend > EGL_COMPOSITOR_BLEND_STRAIGHT_NGE || !std::isfinite(layer.colorRange) ||
            layer.colorRange < 0)
        {
            return ReportError(EGL_BAD_PARAMETER, kEntryPoint,
                               "Invalid or duplicated submitted layer");
        }
        if (layer.temporal)
        {
            const EGLCompositorTemporalNGE &temporal = *layer.temporal;
            if (!image->second.motion || !std::isfinite(temporal.jitterX) ||
                !std::isfinite(temporal.jitterY) || !std::isfinite(temporal.motionScaleX) ||
                !std::isfinite(temporal.motionScaleY) || !std::isfinite(temporal.preExposure) ||
                temporal.preExposure <= 0 || !std::isfinite(temporal.frameTimeMilliseconds) ||
                temporal.frameTimeMilliseconds <= 0 || !std::isfinite(temporal.nearPlane) ||
                temporal.nearPlane <= 0 || !(temporal.farPlane > temporal.nearPlane) ||
                !std::isfinite(temporal.verticalFovRadians) || temporal.verticalFovRadians <= 0 ||
                temporal.verticalFovRadians >= 3.141593f ||
                (temporal.flags & ~(EGL_COMPOSITOR_RESET_HISTORY_BIT_NGE |
                                    EGL_COMPOSITOR_REVERSED_DEPTH_BIT_NGE |
                                    EGL_COMPOSITOR_FORCE_FSR_BIT_NGE |
                                    EGL_COMPOSITOR_RAY_GUIDES_BIT_NGE)) != 0)
            {
                return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Invalid temporal layer inputs");
            }
        }
        if (!FullSource(layer) &&
            (!std::isfinite(layer.sourceX) || !std::isfinite(layer.sourceY) ||
             !std::isfinite(layer.sourceWidth) || !std::isfinite(layer.sourceHeight) ||
             layer.sourceX < 0 || layer.sourceY < 0 || layer.sourceWidth <= 0 ||
             layer.sourceHeight <= 0 || layer.sourceX + layer.sourceWidth > 1 ||
             layer.sourceY + layer.sourceHeight > 1))
        {
            return ReportError(EGL_BAD_PARAMETER, kEntryPoint, "Invalid source rectangle");
        }
        if ((layer.flags &
             (EGL_COMPOSITOR_DEPTH_TEST_BIT_NGE | EGL_COMPOSITOR_DEPTH_WRITE_BIT_NGE)) &&
            (!composer->surfaceHasDepth || image->second.depth == 0))
        {
            return ReportError(EGL_BAD_MATCH, kEntryPoint,
                               "Depth composition requires depth on the layer and surface");
        }
    }

    EGLint width  = 0;
    EGLint height = 0;
    if (!EGL_QuerySurface(display, composer->surface, EGL_WIDTH, &width) ||
        !EGL_QuerySurface(display, composer->surface, EGL_HEIGHT, &height))
    {
        return EGL_FALSE;
    }

    // Only the GPU waits for the application's writes and for the compositor's reads.
    composer->presentedFrames = 0;
    GLsync renderFinished      = GL_FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    GLsync compositionFinished = nullptr;
    EGLint error               = EGL_BAD_ALLOC;
    if (renderFinished)
    {
        GL_Flush();
        error = WithWorker(*composer, [&] {
            GL_WaitSync(renderFinished, 0, GL_TIMEOUT_IGNORED);
            EGLint drawError = EGL_SUCCESS;
            if (width > 0 && height > 0)
            {
                drawError = ComposeFrame(*composer, layers, count, width, height);
            }
            compositionFinished = GL_FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            if (!compositionFinished)
            {
                // In the rare allocation failure, retire the reads before returning the textures.
                GL_Finish();
                return EGL_BAD_ALLOC;
            }
            GL_Flush();
            if (drawError == EGL_SUCCESS && width > 0 && height > 0)
            {
                if (!EGL_SwapBuffers(display, composer->surface))
                    return EGL_GetError();
                ++composer->presentedFrames;
            }
            return drawError;
        });
        if (HasOwnerCurrent(*composer))
        {
            if (compositionFinished)
            {
                GL_WaitSync(compositionFinished, 0, GL_TIMEOUT_IGNORED);
                GL_DeleteSync(compositionFinished);
            }
            GL_DeleteSync(renderFinished);
        }
    }
    composer->frameOpen = false;
    for (auto &item : composer->images)
    {
        item.second.state = ImageState::Available;
    }
    if (error != EGL_SUCCESS)
    {
        return ReportError(error, kEntryPoint, "Composition or presentation failed");
    }
    const auto now = std::chrono::steady_clock::now();
    if (composer->lastPresent != std::chrono::steady_clock::time_point{})
    {
        composer->presentationSeconds = std::chrono::duration<double>(now - composer->lastPresent).count();
    }
    composer->lastPresent = now;
    GetCurrentThread()->setSuccess();
    return EGL_TRUE;
}

}  // namespace

__eglMustCastToProperFunctionPointerType GetNGECompositorProcAddress(const char *name)
{
    struct Entry
    {
        const char *name;
        __eglMustCastToProperFunctionPointerType function;
    };
#define NGE_PROC(Name, Function)                                                   \
    {                                                                              \
        Name, reinterpret_cast<__eglMustCastToProperFunctionPointerType>(Function) \
    }
    static const Entry entries[] = {
#if defined(ANGLE_ENABLE_NGE_OPENXR)
        NGE_PROC("eglPrepareOpenXRNGE", rx::vk::PrepareOpenXR),
        NGE_PROC("eglBindOpenXRNGE", BindOpenXR),
        NGE_PROC("eglPresentOpenXRNGE", PresentOpenXR),
#    if defined(ANGLE_ENABLE_NGE_FSR31)
        NGE_PROC("eglCreateOpenXRFsrNGE", CreateOpenXRFsr),
        NGE_PROC("eglScaleOpenXRFsrNGE", ScaleOpenXRFsr),
        NGE_PROC("eglDestroyOpenXRFsrNGE", DestroyOpenXRFsr),
#    endif
#endif
        NGE_PROC("glGenerateAdaptiveShadingRateNGE", glGenerateAdaptiveShadingRateNGE),
        NGE_PROC("glGenerateAdaptiveShadingRateGuidedNGE", glGenerateAdaptiveShadingRateGuidedNGE),
        NGE_PROC("glCreateMeshProgramNGE", glCreateMeshProgramNGE),
        NGE_PROC("glDeleteMeshProgramNGE", glDeleteMeshProgramNGE),
        NGE_PROC("glGetMeshProgramStageNGE", glGetMeshProgramStageNGE),
        NGE_PROC("glGetMeshProgramivNGE", glGetMeshProgramivNGE),
        NGE_PROC("glDrawMeshTasksNGE", glDrawMeshTasksNGE),
        NGE_PROC("glDrawMeshTasksIndirectNGE", glDrawMeshTasksIndirectNGE),
        NGE_PROC("glGenerateHiZNGE", glGenerateHiZNGE),
        NGE_PROC("glCreateDenoiserNGE", glCreateDenoiserNGE),
        NGE_PROC("glDeleteDenoiserNGE", glDeleteDenoiserNGE),
        NGE_PROC("glDenoiseDiffuseNGE", glDenoiseDiffuseNGE),
        NGE_PROC("glDenoiseDiffuseWithSmoothingNGE", glDenoiseDiffuseWithSmoothingNGE),
        NGE_PROC("glDenoiseDiffuseWithHistoryNGE", glDenoiseDiffuseWithHistoryNGE),
        NGE_PROC("glDenoiseMergedReflectionsNGE", glDenoiseMergedReflectionsNGE),
        NGE_PROC("glDenoiseDiffuseWithStrengthNGE", glDenoiseDiffuseWithStrengthNGE),
        NGE_PROC("glDenoiseReflectionsWithStrengthNGE", glDenoiseReflectionsWithStrengthNGE),
        NGE_PROC("glDenoiseReflectionsNGE", glDenoiseReflectionsNGE),
        NGE_PROC("eglCreateCompositorNGE", CreateCompositor),
        NGE_PROC("eglDestroyCompositorNGE", DestroyCompositor),
        NGE_PROC("eglBeginCompositorFrameNGE", BeginFrame),
        NGE_PROC("eglAcquireCompositorLayerNGE", AcquireLayer),
        NGE_PROC("eglReleaseCompositorLayerNGE", ReleaseLayer),
        NGE_PROC("eglDestroyCompositorLayerNGE", DestroyLayer),
        NGE_PROC("eglEndCompositorFrameNGE", EndFrame),
        NGE_PROC("eglCancelCompositorFrameNGE", CancelFrame),
        NGE_PROC("eglSetCompositorTargetFpsNGE", SetTargetFps),
        NGE_PROC("eglSetCompositorTemporalSharpnessNGE", SetTemporalSharpness),
        NGE_PROC("eglQueryCompositorNGE", QueryCompositor),
        NGE_PROC("eglSetCompositorHdrOutputNGE", SetHdrOutput),
    };
#undef NGE_PROC
    for (const Entry &entry : entries)
    {
        if (std::strcmp(entry.name, name) == 0)
        {
            return entry.function;
        }
    }
    return nullptr;
}

void ForgetNGECompositors(EGLDisplay display)
{
    Registry &registry = GetRegistry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    for (auto it = registry.composers.begin(); it != registry.composers.end();)
    {
        if (it->second->display == display)
        {
            it = registry.composers.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

}  // namespace egl
