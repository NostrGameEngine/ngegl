//
// Copyright 2026 Nostr Game Engine contributors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//

#include "libGLESv2/composer/Temporal.h"

#import <MetalFX/MetalFX.h>

#include "libANGLE/Context.h"
#include "libANGLE/Display.h"
#include "libANGLE/Texture.h"
#include "libANGLE/renderer/metal/ContextMtl.h"
#include "libANGLE/renderer/metal/RenderTargetMtl.h"
#include "libANGLE/renderer/metal/TextureMtl.h"
#include "libGLESv2/entry_points_egl_ext_autogen.h"
#include "libGLESv2/entry_points_gles_ext_autogen.h"

namespace egl::composer
{
namespace
{

rx::mtl::TextureRef GetRenderTexture(gl::Context *context, GLuint name, GLenum attachment)
{
    gl::Texture *texture = context->getTexture(gl::TextureID{name});
    if (texture == nullptr)
    {
        return {};
    }
    auto *impl                                    = rx::mtl::GetImpl(texture);
    rx::FramebufferAttachmentRenderTarget *target = nullptr;
    if (impl->getAttachmentRenderTarget(context, attachment, gl::ImageIndex::Make2D(0), 0,
                                        &target) != angle::Result::Continue ||
        !target)
    {
        return {};
    }
    return static_cast<rx::RenderTargetMtl *>(target)->getTexture();
}

rx::mtl::TextureRef GetWritableOutput(rx::ContextMtl *metal,
                                      const rx::mtl::TextureRef &output,
                                      MTLTextureUsage usage,
                                      rx::mtl::TextureRef &scratch)
{
    id<MTLTexture> texture = output->get();
    if (texture.storageMode == MTLStorageModePrivate && (texture.usage & usage) == usage)
    {
        return output;
    }
    if (!scratch || scratch->get().width != texture.width ||
        scratch->get().height != texture.height ||
        scratch->get().pixelFormat != texture.pixelFormat ||
        (scratch->get().usage & usage) != usage)
    {
        MTLTextureDescriptor *descriptor =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:texture.pixelFormat
                                                               width:texture.width
                                                              height:texture.height
                                                           mipmapped:NO];
        descriptor.storageMode = MTLStorageModePrivate;
        descriptor.usage       = usage;
        auto native            = metal->getMetalDevice().newTextureWithDescriptor(descriptor);
        scratch                = native ? rx::mtl::Texture::MakeFromMetal(native.get()) : nullptr;
    }
    return scratch;
}

class MetalFxScaler final : public TemporalScaler
{
  public:
    bool scale(gl::Context *context,
               const TemporalImages &images,
               const EGLCompositorTemporalNGE &frame,
               float /*sharpness*/,
               bool reset) override
    {
        if (@available(macOS 13.0, *))
        {
            ScopedContextMutexLock lock(&context->getContextMutex());
            auto color  = GetRenderTexture(context, images.color, GL_COLOR_ATTACHMENT0);
            auto depth  = GetRenderTexture(context, images.depth, GL_DEPTH_ATTACHMENT);
            auto motion = GetRenderTexture(context, images.motion, GL_COLOR_ATTACHMENT0);
            auto output = GetRenderTexture(context, images.output, GL_COLOR_ATTACHMENT0);
            if (!color || !depth || !motion || !output)
            {
                return false;
            }

            id<MTLTexture> nativeColor  = color->get();
            id<MTLTexture> nativeDepth  = depth->get();
            id<MTLTexture> nativeMotion = motion->get();
            id<MTLTexture> nativeOutput = output->get();
            auto *metal                 = rx::mtl::GetImpl(context);

            // macOS 26+ accepts differently sized textures within one dynamic input range.
            bool dynamic = false;
            if (@available(macOS 26.0, *))
            {
                dynamic = true;
            }
            const NSUInteger maxWidth  = dynamic ? images.maxRenderWidth : nativeColor.width;
            const NSUInteger maxHeight = dynamic ? images.maxRenderHeight : nativeColor.height;
            if (!mScaler || mScaler.get().inputWidth < nativeColor.width ||
                mScaler.get().inputHeight < nativeColor.height ||
                (!dynamic && (mScaler.get().inputWidth != nativeColor.width ||
                              mScaler.get().inputHeight != nativeColor.height)) ||
                mScaler.get().outputWidth != nativeOutput.width ||
                mScaler.get().outputHeight != nativeOutput.height ||
                mScaler.get().colorTextureFormat != nativeColor.pixelFormat ||
                mScaler.get().motionTextureFormat != nativeMotion.pixelFormat ||
                mScaler.get().depthTextureFormat != nativeDepth.pixelFormat ||
                mScaler.get().outputTextureFormat != nativeOutput.pixelFormat)
            {
                mScaler.reset();
                MTLFXTemporalScalerDescriptor *descriptor =
                    [[MTLFXTemporalScalerDescriptor alloc] init];
                descriptor.inputWidth          = maxWidth;
                descriptor.inputHeight         = maxHeight;
                if (dynamic)
                {
                    descriptor.inputContentPropertiesEnabled = YES;
                    descriptor.inputContentMinScale = [MTLFXTemporalScalerDescriptor
                        supportedInputContentMinScaleForDevice:metal->getMetalDevice().get()];
                    descriptor.inputContentMaxScale = [MTLFXTemporalScalerDescriptor
                        supportedInputContentMaxScaleForDevice:metal->getMetalDevice().get()];
                }
                descriptor.outputWidth         = nativeOutput.width;
                descriptor.outputHeight        = nativeOutput.height;
                descriptor.colorTextureFormat  = nativeColor.pixelFormat;
                descriptor.depthTextureFormat  = nativeDepth.pixelFormat;
                descriptor.motionTextureFormat = nativeMotion.pixelFormat;
                descriptor.outputTextureFormat = nativeOutput.pixelFormat;
                mScaler                        = angle::adoptObjCPtr(
                    [descriptor newTemporalScalerWithDevice:metal->getMetalDevice().get()]);
                [descriptor release];
                reset = true;
            }
            id<MTLFXTemporalScaler> scaler = mScaler.get();
            if (!scaler ||
                (nativeColor.usage & scaler.colorTextureUsage) != scaler.colorTextureUsage ||
                (nativeDepth.usage & scaler.depthTextureUsage) != scaler.depthTextureUsage ||
                (nativeMotion.usage & scaler.motionTextureUsage) != scaler.motionTextureUsage)
            {
                WARN() << "NGE MetalFX could not create the scaler or import its inputs";
                return false;
            }
            auto destination = GetWritableOutput(metal, output, scaler.outputTextureUsage, mOutput);
            if (!destination)
            {
                return false;
            }

            scaler.colorTexture       = nativeColor;
            scaler.depthTexture       = nativeDepth;
            scaler.motionTexture      = nativeMotion;
            scaler.outputTexture      = destination->get();
            scaler.inputContentWidth  = nativeColor.width;
            scaler.inputContentHeight = nativeColor.height;
            scaler.jitterOffsetX      = frame.jitterX;
            scaler.jitterOffsetY      = frame.jitterY;
            scaler.motionVectorScaleX = frame.motionScaleX;
            scaler.motionVectorScaleY = frame.motionScaleY;
            scaler.preExposure        = frame.preExposure;
            scaler.depthReversed      = (frame.flags & EGL_COMPOSITOR_REVERSED_DEPTH_BIT_NGE) != 0;
            scaler.reset              = reset;
            auto &commands            = metal->getNativeCommandBuffer();
            commands.setReadDependency(color, false);
            commands.setReadDependency(depth, false);
            commands.setReadDependency(motion, false);
            commands.setWriteDependency(destination, false);
            [scaler encodeToCommandBuffer:commands.get()];
            // The command buffer retains the textures used by the pass.
            scaler.colorTexture  = nil;
            scaler.depthTexture  = nil;
            scaler.motionTexture = nil;
            scaler.outputTexture = nil;
            if (destination != output)
            {
                const rx::mtl::MipmapNativeLevel level(0);
                metal->getBlitCommandEncoder()->copyTexture(destination, 0, level, output, 0, level,
                                                            1, 1);
            }
            return true;
        }
        return false;
    }

  private:
    angle::ObjCPtr<id<MTLFXTemporalScaler>> mScaler;
    rx::mtl::TextureRef mOutput;

#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    angle::ObjCPtr<id<MTLFXFrameInterpolator>> mInterpolator;

  public:
    bool interpolate(gl::Context *context,
                     const TemporalImages &images,
                     GLuint previousColor,
                     const EGLCompositorTemporalNGE &frame,
                     bool reset) override
    {
        if (@available(macOS 26.0, *))
        {
            ScopedContextMutexLock lock(&context->getContextMutex());
            auto color    = GetRenderTexture(context, images.color, GL_COLOR_ATTACHMENT0);
            auto previous = GetRenderTexture(context, previousColor, GL_COLOR_ATTACHMENT0);
            auto depth    = GetRenderTexture(context, images.depth, GL_DEPTH_ATTACHMENT);
            auto motion   = GetRenderTexture(context, images.motion, GL_COLOR_ATTACHMENT0);
            auto output   = GetRenderTexture(context, images.output, GL_COLOR_ATTACHMENT0);
            if (!color || !previous || !depth || !motion || !output)
            {
                return false;
            }
            auto *metal                       = rx::mtl::GetImpl(context);
            id<MTLTexture> nativeColor        = color->get();
            id<MTLTexture> nativePrevious     = previous->get();
            id<MTLTexture> nativeDepth        = depth->get();
            id<MTLTexture> nativeMotion       = motion->get();
            id<MTLTexture> nativeOutput       = output->get();
            id<MTLFXFrameInterpolator> effect = mInterpolator.get();
            if (!effect || effect.inputWidth != nativeDepth.width ||
                effect.inputHeight != nativeDepth.height ||
                effect.outputWidth != nativeOutput.width ||
                effect.outputHeight != nativeOutput.height ||
                effect.colorTextureFormat != nativeColor.pixelFormat ||
                effect.depthTextureFormat != nativeDepth.pixelFormat ||
                effect.motionTextureFormat != nativeMotion.pixelFormat ||
                effect.outputTextureFormat != nativeOutput.pixelFormat)
            {
                mInterpolator.reset();
                auto descriptor =
                    angle::adoptObjCPtr([[MTLFXFrameInterpolatorDescriptor alloc] init]);
                descriptor.get().inputWidth          = nativeDepth.width;
                descriptor.get().inputHeight         = nativeDepth.height;
                descriptor.get().outputWidth         = nativeOutput.width;
                descriptor.get().outputHeight        = nativeOutput.height;
                descriptor.get().colorTextureFormat  = nativeColor.pixelFormat;
                descriptor.get().depthTextureFormat  = nativeDepth.pixelFormat;
                descriptor.get().motionTextureFormat = nativeMotion.pixelFormat;
                descriptor.get().outputTextureFormat = nativeOutput.pixelFormat;
                if (@available(macOS 27.0, *))
                {
                    descriptor.get().requiresPrevColorTexture = YES;
                }
                mInterpolator = angle::adoptObjCPtr([descriptor.get()
                    newFrameInterpolatorWithDevice:metal->getMetalDevice().get()]);
                effect        = mInterpolator.get();
                reset         = true;
            }
            if (!effect ||
                (nativeColor.usage & effect.colorTextureUsage) != effect.colorTextureUsage ||
                (nativePrevious.usage & effect.colorTextureUsage) != effect.colorTextureUsage ||
                (nativeDepth.usage & effect.depthTextureUsage) != effect.depthTextureUsage ||
                (nativeMotion.usage & effect.motionTextureUsage) != effect.motionTextureUsage)
            {
                return false;
            }
            auto destination = GetWritableOutput(metal, output, effect.outputTextureUsage, mOutput);
            if (!destination)
            {
                return false;
            }

            effect.colorTexture       = nativeColor;
            effect.prevColorTexture   = nativePrevious;
            effect.depthTexture       = nativeDepth;
            effect.motionTexture      = nativeMotion;
            effect.outputTexture      = destination->get();
            effect.motionVectorScaleX = frame.motionScaleX;
            effect.motionVectorScaleY = frame.motionScaleY;
            effect.deltaTime          = frame.frameTimeMilliseconds / 1000.0f;
            effect.nearPlane          = frame.nearPlane;
            effect.farPlane           = frame.farPlane;
            effect.fieldOfView        = frame.verticalFovRadians * (180.0f / 3.141592653589793f);
            effect.aspectRatio        = static_cast<float>(nativeDepth.width) / nativeDepth.height;
            effect.jitterOffsetX      = frame.jitterX;
            effect.jitterOffsetY      = frame.jitterY;
            effect.depthReversed      = (frame.flags & EGL_COMPOSITOR_REVERSED_DEPTH_BIT_NGE) != 0;
            effect.shouldResetHistory = reset;
            auto &commands            = metal->getNativeCommandBuffer();
            commands.setReadDependency(color, false);
            commands.setReadDependency(previous, false);
            commands.setReadDependency(depth, false);
            commands.setReadDependency(motion, false);
            commands.setWriteDependency(destination, false);
            [effect encodeToCommandBuffer:commands.get()];
            effect.colorTexture     = nil;
            effect.prevColorTexture = nil;
            effect.depthTexture     = nil;
            effect.motionTexture    = nil;
            effect.outputTexture    = nil;
            if (destination != output)
            {
                const rx::mtl::MipmapNativeLevel level(0);
                metal->getBlitCommandEncoder()->copyTexture(destination, 0, level, output, 0, level,
                                                            1, 1);
            }
            return true;
        }
        return false;
    }
#endif
};

}  // namespace

// Only internal temporal outputs are GPU-only. Import their storage into GLES so
// MetalFX can write it directly and the compositor can sample it without a blit.
bool BindMetalFxOutput(const gl::Context *context,
                       EGLDisplay display,
                       EGLint width,
                       EGLint height,
                       bool hdr)
{
    if (!context || !context->getDisplay()->getExtensions().mtlTextureClientBuffer ||
        !context->getExtensions().EGLImageOES)
    {
        return false;
    }
    const auto format = hdr ? MTLPixelFormatRGBA16Float : MTLPixelFormatRGBA8Unorm;
    MTLTextureDescriptor *descriptor =
        [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                                                           width:static_cast<NSUInteger>(width)
                                                          height:static_cast<NSUInteger>(height)
                                                       mipmapped:NO];
    descriptor.storageMode = MTLStorageModePrivate;
    descriptor.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite |
                       MTLTextureUsageRenderTarget | MTLTextureUsagePixelFormatView;
    auto texture = rx::mtl::GetImpl(context)->getMetalDevice().newTextureWithDescriptor(descriptor);
    if (!texture)
    {
        return false;
    }
    EGLImageKHR image = EGL_CreateImageKHR(display, EGL_NO_CONTEXT, EGL_METAL_TEXTURE_ANGLE,
                                           (__bridge EGLClientBuffer)texture.get(), nullptr);
    if (image == EGL_NO_IMAGE_KHR)
    {
        return false;
    }
    GL_EGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
    EGL_DestroyImageKHR(display, image);
    return true;
}

bool SupportsMetalFx(const gl::Context *context)
{
    if (@available(macOS 13.0, *))
    {
        return context != nullptr &&
               context->getDisplay()->getExtensions().mtlTextureClientBuffer &&
               [MTLFXTemporalScalerDescriptor
                   supportsDevice:rx::mtl::GetImpl(context)->getMetalDevice().get()];
    }
    return false;
}

float GetMetalFxMaximumUpscale(const gl::Context *context)
{
    if (@available(macOS 14.0, iOS 17.0, *))
    {
        return [MTLFXTemporalScalerDescriptor
            supportedInputContentMaxScaleForDevice:rx::mtl::GetImpl(context)->getMetalDevice().get()];
    }
    return 0;
}

std::unique_ptr<TemporalScaler> CreateMetalFxScaler(const gl::Context *context)
{
    return SupportsMetalFx(context) || SupportsMetalFxInterpolation(context)
               ? std::make_unique<MetalFxScaler>()
               : nullptr;
}

bool SupportsMetalFxInterpolation(const gl::Context *context)
{
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if (@available(macOS 26.0, *))
    {
        return context != nullptr &&
               context->getDisplay()->getExtensions().mtlTextureClientBuffer &&
               [MTLFXFrameInterpolatorDescriptor
                   supportsDevice:rx::mtl::GetImpl(context)->getMetalDevice().get()];
    }
#endif
    return false;
}

}  // namespace egl::composer
