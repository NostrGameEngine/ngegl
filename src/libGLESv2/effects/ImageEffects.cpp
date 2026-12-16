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
    for (size_t i = 1; i < effects.programs.size(); ++i)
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

GLboolean GL_APIENTRY glDenoiseReflectionsNGE(GLuint handle, const GLReflectionInputsNGE *in)
{
    auto *ctx = DenoiserContext();
    if (!ctx)
    {
        return GL_FALSE;
    }
    auto &effects = ctx->getImageEffects();
    auto iter     = effects.histories.find(handle);
    if (!in || iter == effects.histories.end())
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
