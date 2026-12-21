// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#include "libGLESv2/effects/ImageEffects.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "libANGLE/Context.h"
#include "libANGLE/Program.h"
#include "libANGLE/Texture.h"
#include "libGLESv2/entry_points_gles_2_0_autogen.h"
#include "libGLESv2/entry_points_gles_3_0_autogen.h"
#include "libGLESv2/entry_points_gles_3_1_autogen.h"
#include "libGLESv2/global_state.h"

namespace
{
constexpr GLbitfield kBarrier =
    GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT;

GLboolean Error(gl::Context *context, GLenum error, const char *reason)
{
    context->getMutableErrorSetForValidation()->validationError(
        angle::EntryPoint::GLDispatchCompute, error, reason);
    return GL_FALSE;
}

bool Is2D(const gl::Texture *t)
{
    return t->getType() == gl::TextureType::_2D && !t->getState().isTextureView();
}

constexpr gl::TextureTarget kTarget = gl::TextureTarget::_2D;
GLenum Format(const gl::Texture *t)
{
    return t->getFormat(kTarget, 0).info->sizedInternalFormat;
}

bool IsPyramid(const gl::Texture *t, size_t width, size_t height)
{
    GLuint levels = 1;
    for (size_t size = std::max(width, height); size > 1; size >>= 1)
    {
        ++levels;
    }
    return width && height && Is2D(t) && Format(t) == GL_R32F &&
           t->getImmutableLevels() == levels && t->getWidth(kTarget, 0) == width &&
           t->getHeight(kTarget, 0) == height && !t->getBaseLevel() &&
           t->getMaxLevel() >= levels - 1;
}

GLuint Compile(const char *source)
{
    GLuint shader = GL_CreateShader(GL_COMPUTE_SHADER);
    if (!shader)
    {
        return 0;
    }
    GL_ShaderSource(shader, 1, &source, nullptr);
    GL_CompileShader(shader);
    GLint ok = 0;
    GL_GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    GLuint program = ok ? GL_CreateProgram() : 0;
    if (program)
    {
        GL_AttachShader(program, shader);
        GL_LinkProgram(program);
        GL_GetProgramiv(program, GL_LINK_STATUS, &ok);
        GL_DetachShader(program, shader);
    }
    if (!ok)
    {
        std::array<char, 2048> log;
        if (program)
        {
            GL_GetProgramInfoLog(program, log.size(), nullptr, log.data());
        }
        else
        {
            GL_GetShaderInfoLog(shader, log.size(), nullptr, log.data());
        }
        ERR() << "NGE image effect compilation failed: " << log.data();
        if (program)
        {
            GL_DeleteProgram(program);
        }
        program = 0;
    }
    GL_DeleteShader(shader);
    return program;
}

GLuint Sampler(GLenum filter)
{
    GLuint sampler = 0;
    GL_GenSamplers(1, &sampler);
    if (sampler)
    {
        GL_SamplerParameteri(sampler, GL_TEXTURE_MIN_FILTER, filter);
        GL_SamplerParameteri(sampler, GL_TEXTURE_MAG_FILTER, filter);
        GL_SamplerParameteri(sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        GL_SamplerParameteri(sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    return sampler;
}

// Use ANGLE's ordinary GLES resource tracking, including image transitions. Keep
// a reference to the current program even if the application has deleted its name.
class ScopedCompute
{
  public:
    ScopedCompute(gl::Context *context, GLuint textures, GLuint images)
        : mContext(context), mTextures(textures), mImages(images)
    {
        mProgram = context->getState().getLinkedProgram(context);
        if (mProgram)
        {
            mProgram->addRef();
        }
        mResume = context->getStateCache().isTransformFeedbackActiveUnpaused();
        if (mResume)
        {
            GL_PauseTransformFeedback();
        }
        GL_GetIntegerv(GL_ACTIVE_TEXTURE, &mActive);
        for (GLuint i = 0; i < textures; ++i)
        {
            GL_ActiveTexture(GL_TEXTURE0 + i);
            GL_GetIntegerv(GL_TEXTURE_BINDING_2D, &mBindings[i].texture);
            GL_GetIntegerv(GL_SAMPLER_BINDING, &mBindings[i].sampler);
        }
        for (GLuint i = 0; i < images; ++i)
        {
            auto &b = mOutputs[i];
            GL_GetIntegeri_v(GL_IMAGE_BINDING_NAME, i, &b.name);
            GL_GetIntegeri_v(GL_IMAGE_BINDING_LEVEL, i, &b.level);
            GL_GetIntegeri_v(GL_IMAGE_BINDING_LAYERED, i, &b.layered);
            GL_GetIntegeri_v(GL_IMAGE_BINDING_LAYER, i, &b.layer);
            GL_GetIntegeri_v(GL_IMAGE_BINDING_ACCESS, i, &b.access);
            GL_GetIntegeri_v(GL_IMAGE_BINDING_FORMAT, i, &b.format);
        }
    }

    ~ScopedCompute()
    {
        for (GLuint i = 0; i < mImages; ++i)
        {
            auto &b = mOutputs[i];
            GL_BindImageTexture(i, b.name, b.level, b.layered != 0, b.layer, b.access, b.format);
        }
        for (GLuint i = 0; i < mTextures; ++i)
        {
            GL_ActiveTexture(GL_TEXTURE0 + i);
            GL_BindTexture(GL_TEXTURE_2D, mBindings[i].texture);
            GL_BindSampler(i, mBindings[i].sampler);
        }
        GL_ActiveTexture(mActive);
        GL_UseProgram(mProgram ? mProgram->id().value : 0);
        if (mProgram)
        {
            mProgram->release(mContext);
        }
        if (mResume)
        {
            GL_ResumeTransformFeedback();
        }
    }

  private:
    gl::Context *mContext;
    gl::Program *mProgram;
    bool mResume;
    GLuint mTextures, mImages;
    GLint mActive;
    struct Binding
    {
        GLint texture, sampler;
    };
    struct Output
    {
        GLint name, level, layered, layer, access, format;
    };
    std::array<Binding, 16> mBindings = {};
    std::array<Output, 4> mOutputs    = {};
};

constexpr char kReduce[] = R"GLSL(#version 310 es
precision highp float;
precision highp int;
layout(local_size_x=8, local_size_y=8) in;
layout(binding=0) uniform highp sampler2D depth;
layout(r32f, binding=0) writeonly uniform highp image2D destination;
layout(r32f, binding=1) readonly uniform highp image2D previous;
uniform bool reversedZ, copyDepth;
uniform ivec2 sourceSize;
void main()
{
    ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(p, imageSize(destination)))) return;
    float z = reversedZ ? 1.0 : 0.0;
    if (copyDepth)
    {
        z = texelFetch(depth, p, 0).r;
        if (isinf(z) || isnan(z) || z < 0.0 || z > 1.0) z = reversedZ ? 0.0 : 1.0;
    }
    else
    {
        // floor(p*S/D) .. ceil((p+1)*S/D), for D=max(1,S/2).
        ivec2 lo = 2*p, hi = min(sourceSize, lo+2+(sourceSize & 1));
        for (int y=lo.y; y<hi.y; ++y)
            for (int x=lo.x; x<hi.x; ++x)
            {
                float v = imageLoad(previous, ivec2(x,y)).r;
                z = reversedZ ? min(z,v) : max(z,v);
            }
    }
    imageStore(destination, p, vec4(z));
}
)GLSL";
}  // namespace

#if defined(ANGLE_ENABLE_VULKAN)
namespace rx
{
angle::Result GenerateAdaptiveShadingRateVk(gl::Context *, const std::array<gl::Texture *, 5> &,
                                           gl::Texture *, GLuint, GLbitfield);
}
#endif

void GL_APIENTRY glGenerateAdaptiveShadingRateNGE(GLuint previousColor, GLuint motion,
                                                 GLuint outputRate, GLsizei tileWidth,
                                                 GLsizei tileHeight)
{
    glGenerateAdaptiveShadingRateGuidedNGE(previousColor, motion, outputRate, tileWidth, tileHeight,
                                           0, 0, 0, 0);
}

void GL_APIENTRY glGenerateAdaptiveShadingRateGuidedNGE(GLuint previousColor, GLuint motion,
                                                       GLuint outputRate, GLsizei tileWidth,
                                                       GLsizei tileHeight, GLuint depth,
                                                       GLuint normals, GLuint materials,
                                                       GLbitfield flags)
{
    auto *ctx = gl::GetValidGlobalContext();
    if (!ctx) return;
    if (!ctx->getExtensions().adaptiveShadingRateNGE)
    {
        Error(ctx, GL_INVALID_OPERATION, "GL_NGE_adaptive_shading_rate is not enabled");
        return;
    }
#if defined(ANGLE_ENABLE_VULKAN)
    if (tileWidth != tileHeight || (tileWidth != 8 && tileWidth != 16 && tileWidth != 32) ||
        (flags & ~3u) || bool(depth) != bool(normals) || (materials && !depth))
    {
        Error(ctx, GL_INVALID_VALUE, "Invalid shading rate tile, motion flags or guide set");
        return;
    }
    auto texture = [ctx](GLuint id) { return ctx->getTexture(gl::TextureID{id}); };
    auto *dst = texture(outputRate);
    auto *src = texture(previousColor);
    if (!src || !dst || !Is2D(src) || !Is2D(dst) || dst->getImmutableLevels() != 1 ||
        Format(dst) != GL_R8UI || dst->getBaseLevel() != 0)
    {
        Error(ctx, GL_INVALID_OPERATION, "Expected 2D color and immutable single-level R8UI map");
        return;
    }
    size_t w = src->getWidth(kTarget, 0), h = src->getHeight(kTarget, 0);
    if (!w || !h || dst->getWidth(kTarget, 0) != (w + tileWidth - 1) / tileWidth ||
        dst->getHeight(kTarget, 0) != (h + tileHeight - 1) / tileHeight)
    {
        Error(ctx, GL_INVALID_VALUE, "Incorrect shading rate extent");
        return;
    }
    const std::array<gl::Texture *, 5> inputs = {src, texture(motion), depth ? texture(depth) : src,
        normals ? texture(normals) : src, materials ? texture(materials) : src};
    for (size_t i = 0; i < inputs.size(); ++i)
    {
        auto *t = inputs[i];
        if (!t || t == dst || !Is2D(t) || t->getBaseLevel() != 0 || t->getWidth(kTarget, 0) != w ||
            t->getHeight(kTarget, 0) != h)
        {
            Error(ctx, GL_INVALID_OPERATION, "Missing, aliased or mismatched shading rate input");
            return;
        }
        const GLenum format = Format(t);
        const bool valid = (i == 2 && depth)
            ? (format == GL_DEPTH_COMPONENT16 || format == GL_DEPTH_COMPONENT24 ||
               format == GL_DEPTH_COMPONENT32F || format == GL_DEPTH24_STENCIL8)
            : (format == GL_RGBA8 || format == GL_RGBA16F || format == GL_RGBA32F ||
               ((i == 1 || i == 3) && !(i == 1 && (flags & 1u)) &&
                (format == GL_RG16F || format == GL_RG32F)));
        if (!valid)
        {
            Error(ctx, GL_INVALID_OPERATION, "Incorrect shading rate input format");
            return;
        }
    }
    if (rx::GenerateAdaptiveShadingRateVk(ctx, inputs, dst, tileWidth,
                                        flags | (depth ? 4u : 0u) | (materials ? 8u : 0u)) !=
        angle::Result::Continue)
    {
        Error(ctx, GL_INVALID_OPERATION, "Vulkan shading rate dispatch failed");
    }
#endif
}

void GL_APIENTRY glGenerateHiZNGE(GLuint source, GLuint destination, GLenum reduction)
{
    auto *ctx = gl::GetValidGlobalContext();
    if (!ctx)
    {
        return;
    }
    if (!ctx->getExtensions().hierarchicalDepthNGE)
    {
        Error(ctx, GL_INVALID_OPERATION, "GL_NGE_hierarchical_depth is not enabled");
        return;
    }
    if (reduction != GL_MAX && reduction != GL_MIN)
    {
        Error(ctx, GL_INVALID_ENUM, "Expected GL_MAX or GL_MIN");
        return;
    }
    auto *src = ctx->getTexture(gl::TextureID{source});
    auto *dst = ctx->getTexture(gl::TextureID{destination});
    if (!source || !destination || !src || !dst)
    {
        Error(ctx, GL_INVALID_VALUE, "Unknown Hi-Z texture");
        return;
    }
    if (src == dst || !Is2D(src) ||
        (Format(src) != GL_DEPTH_COMPONENT16 && Format(src) != GL_DEPTH_COMPONENT24 &&
         Format(src) != GL_DEPTH_COMPONENT32F) ||
        !IsPyramid(dst, src->getWidth(kTarget, 0), src->getHeight(kTarget, 0)))
    {
        Error(ctx, GL_INVALID_OPERATION,
              "Expected depth texture and matching complete R32F pyramid");
        return;
    }

    auto &effects = ctx->getImageEffects();
    auto &program = effects.programs[0];
    if (!program)
    {
        program = Compile(kReduce);
    }
    if (!effects.nearest)
    {
        effects.nearest = Sampler(GL_NEAREST);
    }
    if (!program || !effects.nearest)
    {
        Error(ctx, GL_OUT_OF_MEMORY, "Could not initialize Hi-Z resources");
        return;
    }
    ScopedCompute scope(ctx, 1, 2);
    GL_UseProgram(program);
    GL_BindTexture(GL_TEXTURE_2D, source);
    GL_BindSampler(0, effects.nearest);
    GLuint base    = src->getBaseLevel();
    GLenum swizzle = src->getSwizzleRed();
    if (base)
    {
        GL_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    }
    if (swizzle != GL_RED)
    {
        GL_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, GL_RED);
    }
    GL_Uniform1i(GL_GetUniformLocation(program, "reversedZ"), reduction == GL_MIN);
    GLint copy = GL_GetUniformLocation(program, "copyDepth");
    GLint size = GL_GetUniformLocation(program, "sourceSize");
    GLuint w   = static_cast<GLuint>(src->getWidth(kTarget, 0));
    GLuint h   = static_cast<GLuint>(src->getHeight(kTarget, 0));
    for (GLuint level = 0; level < dst->getImmutableLevels(); ++level)
    {
        GL_Uniform1i(copy, level == 0);
        GL_Uniform2i(size, w, h);
        if (level)
        {
            w = std::max(1u, w / 2);
            h = std::max(1u, h / 2);
        }
        GL_BindImageTexture(0, destination, level, GL_FALSE, 0, GL_WRITE_ONLY, GL_R32F);
        GL_BindImageTexture(1, destination, level ? level - 1 : 0, GL_FALSE, 0, GL_READ_ONLY,
                            GL_R32F);
        GL_DispatchCompute((w + 7) / 8, (h + 7) / 8, 1);
        GL_MemoryBarrier(kBarrier);
    }
    if (swizzle != GL_RED)
    {
        GL_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, swizzle);
    }
    if (base)
    {
        GL_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, base);
    }
}

#include "libGLESv2/effects/ReflectionKernels.h"

namespace
{
enum HistorySlot : GLuint
{
    Previous,
    Surface,
    Depth,
    OldCount,
    Projected,
    Average,
    Variance,
    Count,
    Filtered,
    NumSlots
};

bool EnsureStorage(gl::ReflectionHistoryNGE &view, GLsizei w, GLsizei h)
{
    if (view.width == w && view.height == h)
    {
        return true;
    }
    gl::ReflectionHistoryNGE replacement;
    replacement.width  = w;
    replacement.height = h;
    GL_GenTextures(NumSlots, replacement.textures.data());
    for (GLuint i = 0; i < NumSlots; ++i)
    {
        if (!replacement.textures[i])
        {
            GL_DeleteTextures(NumSlots, replacement.textures.data());
            return false;
        }
        GL_BindTexture(GL_TEXTURE_2D, replacement.textures[i]);
        GLenum format =
            (i == Depth || i == OldCount || i == Variance || i == Count) ? GL_R32F : GL_RGBA16F;
        GL_TexStorage2D(GL_TEXTURE_2D, 1, format, i == Average ? (w + 7) / 8 : w,
                        i == Average ? (h + 7) / 8 : h);
        GLint immutable = 0;
        GL_GetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_IMMUTABLE_FORMAT, &immutable);
        if (!immutable)
        {
            GL_DeleteTextures(NumSlots, replacement.textures.data());
            return false;
        }
    }
    GL_DeleteTextures(NumSlots, view.textures.data());
    view = replacement;
    return true;
}

void Read(GLuint unit, GLuint name, GLuint sampler)
{
    GL_ActiveTexture(GL_TEXTURE0 + unit);
    GL_BindTexture(GL_TEXTURE_2D, name);
    GL_BindSampler(unit, sampler);
}

void Write(GLuint unit, GLuint name, GLenum format = GL_RGBA16F)
{
    GL_BindImageTexture(unit, name, 0, GL_FALSE, 0, GL_WRITE_ONLY, format);
}

gl::Context *DenoiserContext()
{
    auto *ctx = gl::GetValidGlobalContext();
    if (ctx && !ctx->getExtensions().denoiserNGE)
    {
        Error(ctx, GL_INVALID_OPERATION, "GL_NGE_denoiser is not enabled");
        return nullptr;
    }
    return ctx;
}
}  // namespace

GLuint GL_APIENTRY glCreateDenoiserNGE()
{
    auto *ctx = DenoiserContext();
    if (!ctx)
    {
        return 0;
    }
    auto &effects = ctx->getImageEffects();
    for (size_t i = 1; i < 4; ++i)
    {
        if (!effects.programs[i])
        {
            effects.programs[i] = Compile(ReflectionKernel(i - 1).c_str());
        }
        if (!effects.programs[i])
        {
            return 0;
        }
    }
    if (!effects.nearest)
    {
        effects.nearest = Sampler(GL_NEAREST);
    }
    if (!effects.linear)
    {
        effects.linear = Sampler(GL_LINEAR);
    }
    if (!effects.nearest || !effects.linear)
    {
        return 0;
    }
    while (!effects.nextHandle || effects.histories.count(effects.nextHandle))
    {
        ++effects.nextHandle;
    }
    const GLuint handle = effects.nextHandle++;
    effects.histories.try_emplace(handle);
    return handle;
}

void GL_APIENTRY glDeleteDenoiserNGE(GLuint handle)
{
    auto *ctx = DenoiserContext();
    if (!ctx || handle == 0)
    {
        return;
    }
    auto &views = ctx->getImageEffects().histories;
    auto iter   = views.find(handle);
    if (iter == views.end())
    {
        Error(ctx, GL_INVALID_VALUE, "Unknown denoiser handle");
        return;
    }
    GL_DeleteTextures(NumSlots, iter->second.textures.data());
    views.erase(iter);
}

static GLboolean DenoiseReflections(GLuint handle, const GLReflectionInputsNGE *in, GLfloat strength,
                                 GLfloat smoothing, bool merged);

GLboolean GL_APIENTRY glDenoiseReflectionsNGE(GLuint handle, const GLReflectionInputsNGE *in)
{
    return DenoiseReflections(handle, in, 1.0f, 0.5f, false);
}

GLboolean GL_APIENTRY glDenoiseReflectionsWithStrengthNGE(GLuint handle, const GLReflectionSettingsNGE *settings)
{
    return DenoiseReflections(handle, settings ? &settings->inputs : nullptr, settings ? settings->strength : 0.0f,
                           0.5f, false);
}

GLboolean GL_APIENTRY glDenoiseMergedReflectionsNGE(GLuint handle, const GLMergedReflectionFilterNGE *settings)
{
    return DenoiseReflections(handle, settings ? &settings->inputs : nullptr, settings ? settings->strength : 0.0f,
                           settings ? settings->smoothing : 0.0f, true);
}

static GLboolean DenoiseReflections(GLuint handle, const GLReflectionInputsNGE *in, GLfloat strength,
                                 GLfloat smoothing, bool merged)
{
    auto *ctx = DenoiserContext();
    if (!ctx)
    {
        return GL_FALSE;
    }
    auto &effects = ctx->getImageEffects();
    auto iter     = effects.histories.find(handle);
    if (!in || !(strength >= 0.0f && strength <= 1.0f) || !(smoothing >= 0.0f && smoothing <= 1.0f) ||
        iter == effects.histories.end())
    {
        return Error(ctx, GL_INVALID_VALUE, "Invalid reflection dispatch");
    }
    auto &view        = iter->second;
    const auto *color = ctx->getTexture(gl::TextureID{in->radiance});
    if (!in->radiance || !color)
    {
        return Error(ctx, GL_INVALID_VALUE, "Unknown input texture");
    }
    if (!Is2D(color) || Format(color) != GL_RGBA16F)
    {
        return Error(ctx, GL_INVALID_OPERATION, "Expected linear RGBA16F reflection radiance");
    }
    auto width  = color->getWidth(kTarget, 0);
    auto height = color->getHeight(kTarget, 0);
    // Validate by role, including aliased inputs. An RG16F motion map has no Z
    // component and cannot simultaneously serve as the ray distance map.
    const std::array<GLuint, 6> bindings = {in->radiance, in->depthHierarchy, in->normalRoughness,
                                            in->motion,   in->hitDistance,    in->outputTexture};
    for (size_t slot = 0; slot < bindings.size(); ++slot)
    {
        const GLuint name = bindings[slot];
        const auto *t     = ctx->getTexture(gl::TextureID{name});
        if (!name || !t)
        {
            return Error(ctx, GL_INVALID_VALUE, "Unknown reflection texture");
        }
        if (!Is2D(t) || t->getBaseLevel())
        {
            return Error(ctx, GL_INVALID_OPERATION, "Expected 2D textures with base level zero");
        }
        size_t w = t->getWidth(kTarget, 0), h = t->getHeight(kTarget, 0);
        if (slot == 1)
        {
            if (w < width || h < height || !IsPyramid(t, w, h))
            {
                return Error(ctx, GL_INVALID_OPERATION, "Invalid depth hierarchy");
            }
        }
        else if (w != width || h != height ||
                 (Format(t) != GL_RGBA16F && !(slot == 3 && Format(t) == GL_RG16F)))
        {
            return Error(ctx, GL_INVALID_OPERATION, "Invalid reflection format or size");
        }
    }
    const GLuint output = in->outputTexture;
    if (!ctx->getTexture(gl::TextureID{output})->getImmutableFormat() || output == in->radiance ||
        output == in->normalRoughness || output == in->motion || output == in->hitDistance ||
        output == in->depthHierarchy)
    {
        return Error(ctx, GL_INVALID_OPERATION, "Expected independent immutable reflection target");
    }

    ScopedCompute state(ctx, 14, 4);
    GLsizei w = static_cast<GLsizei>(width), h = static_cast<GLsizei>(height);
    if (!EnsureStorage(view, w, h))
    {
        return Error(ctx, GL_OUT_OF_MEMORY, "Could not allocate reflection history");
    }
    auto &tex            = view.textures;
    const GLuint nearest = effects.nearest;
    const GLuint linear  = effects.linear;
    auto dispatch        = [w, h]() {
        GL_DispatchCompute((w + 7) / 8, (h + 7) / 8, 1);
        GL_MemoryBarrier(kBarrier);
    };
    Read(0, in->radiance, nearest);
    Read(1, in->depthHierarchy, nearest);
    Read(2, in->normalRoughness, nearest);
    Read(3, in->motion, nearest);
    Read(4, in->hitDistance, nearest);
    Read(5, tex[Previous], linear);
    Read(6, tex[Surface], linear);
    Read(7, tex[Depth], nearest);
    Read(8, tex[OldCount], nearest);
    Write(0, tex[Projected]);
    Write(1, tex[Average]);
    Write(2, tex[Variance], GL_R32F);
    Write(3, tex[Count], GL_R32F);
    GLuint program = effects.programs[1];
    GL_UseProgram(program);
    GL_Uniform2i(GL_GetUniformLocation(program, "extent"), w, h);
    GL_Uniform1i(GL_GetUniformLocation(program, "resetHistory"), !view.valid || in->reset);
    GL_UniformMatrix4fv(GL_GetUniformLocation(program, "invProjection"), 1, GL_FALSE,
                        in->inverseProjection);
    GL_UniformMatrix4fv(GL_GetUniformLocation(program, "invView"), 1, GL_FALSE, in->inverseView);
    GL_UniformMatrix4fv(GL_GetUniformLocation(program, "previousVP"), 1, GL_FALSE,
                        in->previousViewProjection);
    dispatch();

    program = effects.programs[2];
    GL_UseProgram(program);
    GL_Uniform2i(GL_GetUniformLocation(program, "extent"), w, h);
    GL_UniformMatrix4fv(GL_GetUniformLocation(program, "invProjection"), 1, GL_FALSE,
                        in->inverseProjection);
    GL_Uniform1f(GL_GetUniformLocation(program, "spatialWeight"), 2.0f * smoothing);
    Write(0, tex[Filtered]);
    // The old sample counts are dead after reprojection. Reuse that allocation
    // for filtered coverage until the next sample-count swap.
    Write(1, tex[OldCount], GL_R32F);
    Read(9, tex[Average], linear);
    Read(10, tex[Variance], nearest);
    dispatch();

    program = effects.programs[3];
    GL_UseProgram(program);
    GL_Uniform2i(GL_GetUniformLocation(program, "extent"), w, h);
    GL_Uniform1i(GL_GetUniformLocation(program, "resetHistory"), !view.valid || in->reset);
    GL_Uniform1f(GL_GetUniformLocation(program, "strength"), strength);
    GL_Uniform1i(GL_GetUniformLocation(program, "merged"), merged);
    Read(0, tex[Filtered], nearest);
    Read(10, tex[OldCount], nearest);
    Read(11, tex[Count], nearest);
    Read(12, tex[Projected], nearest);
    Read(13, in->radiance, nearest);
    Write(0, output);
    Write(1, tex[Previous]);
    Write(2, tex[Surface]);
    Write(3, tex[Depth], GL_R32F);
    dispatch();
    std::swap(tex[OldCount], tex[Count]);
    view.valid = true;
    return GL_TRUE;
}

// One invocation per full-resolution receiver. The view owns both history pairs,
// so simultaneous cameras and resets never change another view's accumulation.
static GLboolean DenoiseDiffuse(const GLDiffuseInputsNGE *in, GLfloat strength,
                                 GLfloat smoothing, GLint frames = 24, bool stochastic = false);

GLboolean GL_APIENTRY glDenoiseDiffuseNGE(const GLDiffuseInputsNGE *in)
{
    return DenoiseDiffuse(in, 1.0f, 0.5f);
}

GLboolean GL_APIENTRY glDenoiseDiffuseWithStrengthNGE(const GLDiffuseSettingsNGE *settings)
{
    return DenoiseDiffuse(settings ? &settings->inputs : nullptr, settings ? settings->strength : 0.0f,
                           0.5f);
}

GLboolean GL_APIENTRY glDenoiseDiffuseWithSmoothingNGE(const GLDiffuseFilterNGE *settings)
{
    return DenoiseDiffuse(settings ? &settings->inputs : nullptr, settings ? settings->strength : 0.0f,
                           settings ? settings->smoothing : 0.0f);
}

GLboolean GL_APIENTRY glDenoiseDiffuseWithHistoryNGE(const GLDiffuseHistoryNGE *settings)
{
    return settings ? DenoiseDiffuse(&settings->filter.inputs, settings->filter.strength,
                                     settings->filter.smoothing, settings->frames, settings->stochastic)
                    : DenoiseDiffuse(nullptr, 0.0f, 0.0f);
}

static GLboolean DenoiseDiffuse(const GLDiffuseInputsNGE *in, GLfloat strength,
                                 GLfloat smoothing, GLint frames, bool stochastic)
{
    auto *ctx = DenoiserContext();
    if (!ctx) return GL_FALSE;
    if (!in || !(strength >= 0.0f && strength <= 1.0f) || !(smoothing >= 0.0f && smoothing <= 1.0f) ||
        frames < 1 || frames > 64 || !in->outputDiffuse || in->outputDiffuse == in->outputSurface)
        return Error(ctx, GL_INVALID_VALUE, "Invalid diffuse dispatch");
    const std::array<GLuint, 8> names = {in->diffuse, in->depth, in->normalMotion, in->material,
        in->previousDiffuse, in->previousSurface, in->outputDiffuse, in->outputSurface};
    size_t width = 0, height = 0;
    for (size_t i = 0; i < names.size(); ++i)
    {
        const auto *tex = ctx->getTexture(gl::TextureID{names[i]});
        if (!names[i] || !tex || !Is2D(tex) || tex->getBaseLevel() != 0)
            return Error(ctx, GL_INVALID_VALUE, "Expected 2D diffuse targets");
        if (!i)
        {
            width = tex->getWidth(kTarget, 0);
            height = tex->getHeight(kTarget, 0);
        }
        GLenum f = Format(tex);
        bool valid = i == 1 ? (f == GL_DEPTH_COMPONENT16 || f == GL_DEPTH_COMPONENT24 ||
                                f == GL_DEPTH_COMPONENT32F || f == GL_DEPTH24_STENCIL8)
                            : (f == GL_RGBA16F);
        if (!width || !height || tex->getWidth(kTarget, 0) != width ||
            tex->getHeight(kTarget, 0) != height || !valid ||
            (i < 6 ? names[i] == names[6] || names[i] == names[7] : !tex->getImmutableFormat()))
            return Error(ctx, GL_INVALID_OPERATION, "Invalid diffuse size, alias or format");
    }
    auto &effects = ctx->getImageEffects();
    GLuint &program = effects.programs[4];
    if (!program)
    {
        program = Compile(R"GLSL(#version 310 es
precision highp float;
precision highp int;
layout(local_size_x=8,local_size_y=8) in;
layout(binding=0) uniform highp sampler2D diffuse;
layout(binding=1) uniform highp sampler2D depth;
layout(binding=2) uniform highp sampler2D normalMotion;
layout(binding=3) uniform highp sampler2D material;
layout(binding=4) uniform highp sampler2D previousDiffuse;
layout(binding=5) uniform highp sampler2D previousSurface;
layout(rgba16f,binding=0) writeonly uniform highp image2D outputDiffuse;
layout(rgba16f,binding=1) writeonly uniform highp image2D outputSurface;
uniform bool resetHistory;
uniform float strength, spatialWeight, historyFrames;
uniform bool stochastic;
vec3 normalOf(vec2 enc) {
    vec2 xy = enc * 2.0 - 1.0;
    vec3 n = vec3(xy, 1.0 - abs(xy.x) - abs(xy.y));
    n.xy += mix(vec2(1.0), vec2(-1.0), step(vec2(0.0), xy)) * max(0.0, -n.z);
    return normalize(n);
}
void main() {
    ivec2 p = ivec2(gl_GlobalInvocationID.xy), size = textureSize(diffuse, 0);
    if (any(greaterThanEqual(p,size))) return;
    vec4 g = texelFetch(normalMotion,p,0);
    vec3 n = normalOf(g.xy);
    // Complement depth retains precision near the far plane in an FP16 history.
    float z = 1.0 - texelFetch(depth,p,0).r;
    // Only the packed XYZ layout stores motion in alpha. Legacy layouts store F0.
    vec4 receiver = texelFetch(material,p,0);
    float expected = receiver.b < 0.0 ? z + 0.5 * receiver.a : z;
    vec4 raw = texelFetch(diffuse,p,0);
    vec4 color = raw;
    float count = 1.0;
    if (z > 0.0) {
        vec4 sum = color * 1.5;
        float weight = 1.5;
        vec4 lo = color, hi = color;
        // Beyond 50% footprint matters more than reweighting the same eight
        // samples, especially when one traced pixel covers several receivers.
        int rings = spatialWeight > 1.0 ? 2 : 1;
        for (int ring=1;ring<=rings;ring++) {
            float scale = ring==1 ? min(spatialWeight,1.0) : spatialWeight-1.0;
            for (int j=-1;j<=1;j++) for (int i=-1;i<=1;i++) {
                if (i==0 && j==0) continue;
                ivec2 q = clamp(p+ivec2(i,j)*ring,ivec2(0),size-1);
                float dz = abs(1.0-texelFetch(depth,q,0).r-z);
                float w = (1.0-smoothstep(0.01,0.07,dz/max(z,1e-6)))
                        * smoothstep(0.75,0.98,dot(n,normalOf(texelFetch(normalMotion,q,0).xy)));
                if (w <= 0.0) continue;
                vec4 value = texelFetch(diffuse,q,0);
                w *= scale * (i*j==0 ? 1.0 : 0.75);
                weight += w;
                sum += w * value;
                lo = min(lo,value);
                hi = max(hi,value);
            }
        }
        color = sum/weight;
        vec4 hist = vec4(0.0);
        float support = 0.0, age = 0.0;
        if (!resetHistory && historyFrames > 1.0 && expected > 0.0 && expected <= 1.0) {
            vec2 pos = vec2(p)-g.ba*vec2(size);
            ivec2 base = ivec2(floor(pos));
            vec2 f = fract(pos);
            for (int j=0;j<2;j++) for(int i=0;i<2;i++) {
                ivec2 q = base+ivec2(i,j);
                if (any(lessThan(q,ivec2(0))) || any(greaterThanEqual(q,size))) continue;
                vec4 surface = texelFetch(previousSurface,q,0);
                vec2 b = mix(1.0-f,f,vec2(i,j));
                float w = b.x*b.y*smoothstep(0.73,0.96,dot(n,normalOf(surface.xy))) *
                    (1.0-smoothstep(0.008,0.04,abs(surface.z-expected)/max(expected,1e-6)));
                hist += w * texelFetch(previousDiffuse,q,0);
                support += w;
                age += w * surface.a;
            }
        }
        if (support > 0.01) {
            hist /= support;
            // Trust matching surfaces even in motion. A partial footprint near
            // a disocclusion carries less evidence than four matching taps.
            float confidence = smoothstep(0.0, 0.85, support);
            count = min(historyFrames, 1.0 + age * confidence / support);
            if (!stochastic) {
                vec4 pad = (hi-lo)*0.4 + vec4(0.025,0.025,0.025,0.20);
                hist = clamp(hist,lo-pad,hi+pad);
            }
        }
        if (stochastic) {
            // A single bounce can hit an emitter or miss every occluder.
            // Limit new radiance peaks independently of accumulated visibility.
            const vec3 luma = vec3(0.2126, 0.7152, 0.0722);
            vec3 reference = hist.rgb;
            if (support <= 0.01) {
                // A newly visible silhouette needs independent neighbors to
                // confirm a bright bounce. Zero smoothing keeps the raw center.
                float radiusWeight = min(spatialWeight,1.0);
                reference = weight > 1.5 + 2.0 * radiusWeight ? lo.rgb : vec3(0.0);
                if (radiusWeight == 0.0) reference = color.rgb;
            }
            float incoming = dot(color.rgb, luma);
            float knee = 0.5 + 6.0 * dot(reference, luma);
            if (incoming > knee) {
                float ratio = knee / incoming;
                color.rgb *= ratio * (2.0 - ratio);
            }
        }
        color = mix(color,hist,1.0-1.0/count);
    }
    if (strength < 1.0) color = mix(raw,color,strength);
    imageStore(outputDiffuse,p,vec4(max(color.rgb,vec3(0.0)),clamp(color.a,0.0,1.0)));
    imageStore(outputSurface,p,vec4(g.xy,z,count));
}
)GLSL");
        if (!program) return GL_FALSE;
    }
    if (!effects.nearest) effects.nearest = Sampler(GL_NEAREST);
    if (!effects.nearest) return GL_FALSE;
    ScopedCompute state(ctx, 6, 2);
    for (GLuint i = 0; i < 6; ++i) Read(i, names[i], effects.nearest);
    Write(0, names[6]);
    Write(1, names[7]);
    GL_UseProgram(program);
    GL_Uniform1f(GL_GetUniformLocation(program, "strength"), strength);
    GL_Uniform1f(GL_GetUniformLocation(program, "spatialWeight"), 2.0f * smoothing);
    GL_Uniform1f(GL_GetUniformLocation(program, "historyFrames"), static_cast<GLfloat>(frames));
    GL_Uniform1i(GL_GetUniformLocation(program, "stochastic"), stochastic);
    GL_Uniform1i(GL_GetUniformLocation(program, "resetHistory"), in->reset != 0);
    GL_DispatchCompute(static_cast<GLuint>((width+7)/8), static_cast<GLuint>((height+7)/8), 1);
    GL_MemoryBarrier(kBarrier);
    return GL_TRUE;
}
