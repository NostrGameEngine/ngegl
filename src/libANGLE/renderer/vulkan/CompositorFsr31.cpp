//
// Copyright 2026 Nostr Game Engine contributors.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//

#include "libGLESv2/composer/Temporal.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <vector>

#include "common/system_utils.h"
#include "libANGLE/Context.h"
#include "libANGLE/Display.h"
#include "libANGLE/Texture.h"
#include "libANGLE/renderer/vulkan/ContextVk.h"
#include "libANGLE/renderer/vulkan/TextureVk.h"
#include "libANGLE/renderer/vulkan/NgeDlss.h"
#include "libANGLE/renderer/vulkan/vk_renderer.h"

// The SDK headers use MSVC pragmas and partially initialized C structures.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunknown-pragmas"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#pragma clang diagnostic ignored "-Wmissing-braces"
#pragma clang diagnostic ignored "-Wnewline-eof"
#include <FidelityFX/host/backends/vk/ffx_vk.h>
#include <FidelityFX/host/ffx_frameinterpolation.h>
#include <FidelityFX/host/ffx_fsr3upscaler.h>
#include <FidelityFX/host/ffx_opticalflow.h>
#pragma clang diagnostic pop

namespace egl::composer
{
namespace
{

#if defined(ANGLE_PLATFORM_WINDOWS)
constexpr char kFsrLibrary[] = "ffx_backend_vk_x64";
#else
constexpr char kFsrLibrary[] = "libffx_backend_vk_x64";
#endif

// FidelityFX 1.1.4 calls the KHR entry point even when ANGLE uses Vulkan 1.1+
// core commands without enabling VK_KHR_get_memory_requirements2.
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetFsrDeviceProcAddr(VkDevice device, const char *name)
{
    PFN_vkVoidFunction proc = vkGetDeviceProcAddr(device, name);
    if (!proc && std::strcmp(name, "vkGetBufferMemoryRequirements2KHR") == 0)
    {
        return vkGetDeviceProcAddr(device, "vkGetBufferMemoryRequirements2");
    }
    return proc;
}

VkDeviceContext MakeFsrDeviceContext(rx::vk::Renderer *renderer)
{
#if defined(ANGLE_PLATFORM_WINDOWS)
    // The Windows SDK links the system Vulkan loader for instance commands.
    return {renderer->getDevice(), renderer->getPhysicalDevice(), GetFsrDeviceProcAddr};
#else
    return {renderer->getDevice(), renderer->getPhysicalDevice(), GetFsrDeviceProcAddr,
            vkGetInstanceProcAddr, renderer->getInstance()};
#endif
}

class Fsr31Api
{
  public:
    Fsr31Api() : library(angle::OpenSharedLibrary(kFsrLibrary, angle::SearchType::ModuleDir))
    {
        if (!library)
        {
            return;
        }
#define NGE_FFX_LOAD(Member, Function) \
    Member = reinterpret_cast<decltype(Member)>(library->getSymbol(#Function))
        NGE_FFX_LOAD(scratchSize, ffxGetScratchMemorySizeVK);
        NGE_FFX_LOAD(device, ffxGetDeviceVK);
        NGE_FFX_LOAD(getInterface, ffxGetInterfaceVK);
        NGE_FFX_LOAD(commandList, ffxGetCommandListVK);
        NGE_FFX_LOAD(description, ffxGetImageResourceDescriptionVK);
        NGE_FFX_LOAD(resource, ffxGetResourceVK);
        NGE_FFX_LOAD(create, ffxFsr3UpscalerContextCreate);
        NGE_FFX_LOAD(dispatch, ffxFsr3UpscalerContextDispatch);
        NGE_FFX_LOAD(destroy, ffxFsr3UpscalerContextDestroy);
        NGE_FFX_LOAD(upscalerResources, ffxFsr3UpscalerGetSharedResourceDescriptions);
        NGE_FFX_LOAD(createFlow, ffxOpticalflowContextCreate);
        NGE_FFX_LOAD(dispatchFlow, ffxOpticalflowContextDispatch);
        NGE_FFX_LOAD(flowResources, ffxOpticalflowGetSharedResourceDescriptions);
        NGE_FFX_LOAD(destroyFlow, ffxOpticalflowContextDestroy);
        NGE_FFX_LOAD(createInterpolation, ffxFrameInterpolationContextCreate);
        NGE_FFX_LOAD(prepareInterpolation, ffxFrameInterpolationPrepare);
        NGE_FFX_LOAD(dispatchInterpolation, ffxFrameInterpolationDispatch);
        NGE_FFX_LOAD(interpolationResources, ffxFrameInterpolationGetSharedResourceDescriptions);
        NGE_FFX_LOAD(destroyInterpolation, ffxFrameInterpolationContextDestroy);
#undef NGE_FFX_LOAD
    }

    bool canInterpolate() const
    {
        return valid() && createFlow && dispatchFlow && flowResources && destroyFlow &&
               createInterpolation && prepareInterpolation && dispatchInterpolation &&
               interpolationResources && destroyInterpolation;
    }

    bool valid() const
    {
        return scratchSize && device && getInterface && commandList && description && resource &&
               create && dispatch && destroy && upscalerResources;
    }

    std::unique_ptr<angle::Library> library;
    decltype(&ffxGetScratchMemorySizeVK) scratchSize                                     = nullptr;
    decltype(&ffxGetDeviceVK) device                                                     = nullptr;
    decltype(&ffxGetInterfaceVK) getInterface                                            = nullptr;
    decltype(&ffxGetCommandListVK) commandList                                           = nullptr;
    decltype(&ffxGetImageResourceDescriptionVK) description                              = nullptr;
    decltype(&ffxGetResourceVK) resource                                                 = nullptr;
    decltype(&ffxFsr3UpscalerContextCreate) create                                       = nullptr;
    decltype(&ffxFsr3UpscalerContextDispatch) dispatch                                   = nullptr;
    decltype(&ffxFsr3UpscalerContextDestroy) destroy                                     = nullptr;
    decltype(&ffxFsr3UpscalerGetSharedResourceDescriptions) upscalerResources            = nullptr;
    decltype(&ffxOpticalflowContextCreate) createFlow                                    = nullptr;
    decltype(&ffxOpticalflowContextDispatch) dispatchFlow                                = nullptr;
    decltype(&ffxOpticalflowGetSharedResourceDescriptions) flowResources                 = nullptr;
    decltype(&ffxOpticalflowContextDestroy) destroyFlow                                  = nullptr;
    decltype(&ffxFrameInterpolationContextCreate) createInterpolation                    = nullptr;
    decltype(&ffxFrameInterpolationPrepare) prepareInterpolation                         = nullptr;
    decltype(&ffxFrameInterpolationDispatch) dispatchInterpolation                       = nullptr;
    decltype(&ffxFrameInterpolationGetSharedResourceDescriptions) interpolationResources = nullptr;
    decltype(&ffxFrameInterpolationContextDestroy) destroyInterpolation                  = nullptr;
};

bool IsFsrDevice(const gl::Context *context)
{
    if (!context || !context->getDisplay()->getExtensions().vulkanImageANGLE)
    {
        return false;
    }
    const auto *renderer = rx::vk::GetImpl(context)->getRenderer();
    const auto &features = renderer->getEnabledFeatures().features;
    return renderer->getDeviceVersion() >= VK_API_VERSION_1_2 &&
           features.shaderStorageImageExtendedFormats &&
           features.shaderStorageImageWriteWithoutFormat &&
           GetFsrDeviceProcAddr(renderer->getDevice(), "vkGetBufferMemoryRequirements2KHR");
}

rx::vk::ImageHelper *GetImage(gl::Context *context,
                              rx::ContextVk *worker,
                              GLuint name,
                              bool storage = false)
{
    gl::Texture *texture = context->getTexture(gl::TextureID{name});
    if (texture == nullptr)
    {
        return nullptr;
    }
    auto *impl = rx::vk::GetImpl(texture);
    if (storage && !texture->getState().hasBeenBoundAsImage())
    {
        texture->onBindAsImageTexture();
        if (impl->syncState(context, {}, gl::Command::Other) != angle::Result::Continue)
        {
            return nullptr;
        }
    }
    if (impl->ensureImageAndReadViewsInitialized(worker, rx::ImageMipLevels::EnabledLevels) !=
        angle::Result::Continue)
    {
        return nullptr;
    }
    return &impl->getImage();
}

// Both effects import ANGLE-owned textures. Submit on ANGLE's queue and publish the
// submission serial so that subsequent texture accesses and deletion wait for the SDK.
bool PrepareImages(rx::ContextVk *worker,
                   rx::vk::ImageHelper *color,
                   rx::vk::ImageHelper *depth,
                   rx::vk::ImageHelper *motion,
                   rx::vk::ImageHelper *output,
                   const std::array<rx::vk::ImageHelper *, 4> &guides = {})
{
    auto *renderer                                      = worker->getRenderer();
    rx::vk::OutsideRenderPassCommandBuffer *preparation = nullptr;
    for (auto *input : {color, depth, motion, guides[0], guides[1], guides[2], guides[3]})
    {
        if (!input)
            continue;
        rx::vk::CommandResources access;
        access.onImageComputeShaderRead(input->getAspectFlags(), input);
        if (worker->getOutsideRenderPassCommandBuffer(access, &preparation) !=
            angle::Result::Continue)
        {
            return false;
        }
    }
    rx::vk::CommandResources write;
    write.onImageComputeShaderWrite(gl::OwnerLevel(0), 1, gl::OwnerLayer(0), 1,
                                    output->getAspectFlags(), output);
    if (worker->getOutsideRenderPassCommandBuffer(write, &preparation) != angle::Result::Continue ||
        worker->flushAndSubmitCommands(nullptr, nullptr, rx::QueueSubmitReason::GLFlush) !=
            angle::Result::Continue)
    {
        return false;
    }
    for (auto *input : {color, depth, motion, guides[0], guides[1], guides[2], guides[3]})
    {
        if (!input)
            continue;
        const VkImageLayout layout = input->getCurrentLayout(renderer);
        if (layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && layout != VK_IMAGE_LAYOUT_GENERAL)
        {
            return false;
        }
    }
    return output->getCurrentLayout(renderer) == VK_IMAGE_LAYOUT_GENERAL;
}

bool SubmitEffect(rx::ContextVk *worker,
                  rx::vk::ScopedPrimaryCommandBuffer &&commands,
                  std::initializer_list<rx::vk::ImageHelper *> images,
                  rx::vk::ResourceUse &use)
{
    rx::QueueSerial submitted;
    if (commands.get().end() != VK_SUCCESS ||
        worker->getRenderer()->queueSubmitOneOff(
            worker, std::move(commands), worker->getProtectionType(), worker->getPriority(),
            VK_NULL_HANDLE, 0, &submitted) != angle::Result::Continue)
    {
        return false;
    }
    for (auto *image : images)
    {
        if (image)
            image->setQueueSerial(submitted);
    }
    use.setQueueSerial(submitted);
    return true;
}

class VulkanFsr31Scaler final : public TemporalScaler
{
  public:
    ~VulkanFsr31Scaler() override
    {
        releaseDlss();
        releaseEffect();
        releaseInterpolation();
    }

    bool available() const { return mApi.valid(); }

    int vulkanUpscaler() const override
    {
        return mBackend | (mSession && mDlss->supportsRR(mSession) ? 256 : 0) |
               (mRetryNgx ? 512 : 0);
    }

    bool scale(gl::Context *context,
               const TemporalImages &images,
               const EGLCompositorTemporalNGE &frame,
               float sharpness,
               bool reset) override
    {
        ScopedContextMutexLock lock(&context->getContextMutex());
        auto *worker   = rx::vk::GetImpl(context);
        auto *renderer = worker->getRenderer();
        auto *color    = GetImage(context, worker, images.color);
        auto *depth    = GetImage(context, worker, images.depth);
        auto *motion   = GetImage(context, worker, images.motion);
        auto *output   = GetImage(context, worker, images.output, true);
        if (!color || !depth || !motion || !output ||
            !(output->getVkImageCreateInfo().usage & VK_IMAGE_USAGE_STORAGE_BIT))
        {
            ERR() << "NGE FSR 3.1 cannot import the compositor textures";
            return false;
        }
        const auto colorInfo  = color->getVkImageCreateInfo();
        const auto outputInfo = output->getVkImageCreateInfo();
        // The SDK allocates half-resolution analysis images.
        if (colorInfo.extent.width < 2 || colorInfo.extent.height < 2)
        {
            return false;
        }
        if (outputInfo.format != VK_FORMAT_R8G8B8A8_UNORM &&
            outputInfo.format != VK_FORMAT_R16G16B16A16_SFLOAT)
        {
            return false;
        }

        if (frame.flags & EGL_COMPOSITOR_FORCE_FSR_BIT_NGE)
        {
            releaseDlss();
            mProbed = false;
            mRetryNgx = mRetries = mStableFrames = 0;
        }
        else if (mRetryNgx && --mRetryNgx == 0)
        {
            // Recover from a transient platform failure without requiring a menu toggle.
            mProbed = false;
        }
        if (!mProbed && !(frame.flags & EGL_COMPOSITOR_FORCE_FSR_BIT_NGE))
        {
            mProbed = true;
            // Vulkan 1.2 promotes the extension, but the device feature is still optional.
            if (renderer->getPhysicalDeviceProperties().vendorID == 0x10de &&
                renderer->getFeatures().supportsBufferDeviceAddress.enabled)
            {
                // Drop the FSR upscaler's working set before allocating NGX. The
                // interpolator has a separate context and continues generating frames.
                releaseEffect();
                mLibrary.reset(angle::OpenSharedLibrary("libnge_dlss", angle::SearchType::ModuleDir));
                auto entry = mLibrary ? reinterpret_cast<decltype(&ngeDlssV1)>(
                                            mLibrary->getSymbol("ngeDlssV1")) : nullptr;
                mDlss = entry ? entry() : nullptr;
                if (mDlss)
                {
                    const auto &instance = renderer->getEnabledInstanceExtensions();
                    const auto &device   = renderer->getEnabledDeviceExtensions();
                    mSession = mDlss->create({renderer->getInstance(), renderer->getPhysicalDevice(),
                        renderer->getDevice(), vkGetInstanceProcAddr, vkGetDeviceProcAddr,
                        renderer->getDeviceVersion(), instance.data(), instance.size(),
                        device.data(), device.size()});
                }
                if (!mSession)
                    WARN() << "NGE DLSS unavailable, using FSR 3.1";
            }
        }

        const rx::vk::ImageView *storageView = nullptr;
        if (mSession)
        {
            // ANGLE strips STORAGE from sampled views, even on storage-capable images.
            // NGX writes through the supplied view, unlike FSR which creates its own.
            gl::ImageUnit binding;
            binding.format = outputInfo.format == VK_FORMAT_R16G16B16A16_SFLOAT ? GL_RGBA16F : GL_RGBA8;
            binding.access = GL_WRITE_ONLY;
            auto *target = rx::vk::GetImpl(context->getTexture(gl::TextureID{images.output}));
            if (target->getStorageImageView(worker, binding, &storageView) != angle::Result::Continue)
            {
                WARN() << "NGE DLSS cannot bind the output storage view, using FSR 3.1";
                releaseDlss();
            }
        }
        if (mSession)
        {
            std::array<rx::vk::ImageHelper *, 4> guides{};
            if (images.guides && mDlss->supportsRR(mSession))
            {
                for (size_t i = 0; i < guides.size(); ++i)
                {
                    guides[i] = GetImage(context, worker, images.guides->textures[i]);
                    if (!guides[i] ||
                        guides[i]->getVkImageCreateInfo().extent.width != colorInfo.extent.width ||
                        guides[i]->getVkImageCreateInfo().extent.height != colorInfo.extent.height)
                    {
                        guides = {};
                        break;
                    }
                }
            }
            if (!PrepareImages(worker, color, depth, motion, output, guides))
                return false;
            rx::vk::ScopedPrimaryCommandBuffer commands(worker->getDevice());
            if (renderer->getCommandBufferOneOff(worker, worker->getProtectionType(), &commands) !=
                angle::Result::Continue)
                return false;

            mRenderer = renderer;
            mQueue    = renderer->getQueue(worker->getPriority());
            auto inputView = [&](GLuint name, rx::vk::ImageHelper *image) -> nge::Image {
                auto *texture = rx::vk::GetImpl(context->getTexture(gl::TextureID{name}));
                auto info = image->getVkImageCreateInfo();
                return {image->getImage().getHandle(),
                        texture->getReadImageView(GL_DECODE_EXT, false, false).getHandle(),
                        info.format, info.extent, image->getAspectFlags(),
                        image->getCurrentLayout(renderer)};
            };
            nge::Frame dispatch{{inputView(images.color, color), inputView(images.depth, depth),
                                 inputView(images.motion, motion),
                                 {output->getImage().getHandle(), storageView->getHandle(),
                                  outputInfo.format, outputInfo.extent, output->getAspectFlags(),
                                  output->getCurrentLayout(renderer)}},
                                frame.jitterX, frame.jitterY, frame.motionScaleX, frame.motionScaleY,
                                frame.preExposure, frame.frameTimeMilliseconds,
                                images.maxRenderWidth, images.maxRenderHeight, reset || mBackend < 2,
                                (frame.flags & EGL_COMPOSITOR_REVERSED_DEPTH_BIT_NGE) != 0,
                                nullptr, [](void *self) {
                                    static_cast<VulkanFsr31Scaler *>(self)->waitForEffects();
                                }, this};
            if (guides[0])
            {
                dispatch.matrices = images.guides->matrices;
                for (size_t i = 0; i < guides.size(); ++i)
                    dispatch.images[i + 4] = inputView(images.guides->textures[i], guides[i]);
            }
            int mode = mDlss->record(mSession, commands.get().getHandle(), dispatch);
            if (mode > 0)
            {
                if (!SubmitEffect(worker, std::move(commands),
                                  {color, depth, motion, output, guides[0], guides[1], guides[2],
                                   guides[3]}, mNgxUse))
                    return false;
                if (mInitialized)
                    releaseEffect();
                if (mStableFrames < 180 && ++mStableFrames == 180)
                    mRetries = 0;
                mBackend = mode;
                return true;
            }
            // Never submit a partially recorded NGX command buffer. Bound retries
            // so persistent driver failures cannot repeatedly stall presentation.
            mStableFrames = 0;
            if (mode < 0)
            {
                releaseDlss();
                if (mode == -2 && mRetries < 2)
                {
                    mRetryNgx = mRetries++ == 0 ? 120 : 600;
                    WARN() << "NGX platform error, retrying in " << mRetryNgx << " frames";
                }
            }
        }
        reset |= mBackend != 1;
        mBackend = 1;
        uint32_t flags = FFX_FSR3UPSCALER_ENABLE_AUTO_EXPOSURE |
                         FFX_FSR3UPSCALER_ENABLE_DYNAMIC_RESOLUTION;
        if (colorInfo.format == VK_FORMAT_R16G16B16A16_SFLOAT)
        {
            flags |= FFX_FSR3UPSCALER_ENABLE_HIGH_DYNAMIC_RANGE;
        }
        if (frame.flags & EGL_COMPOSITOR_REVERSED_DEPTH_BIT_NGE)
        {
            flags |= FFX_FSR3UPSCALER_ENABLE_DEPTH_INVERTED;
        }
        if (std::isinf(frame.farPlane))
        {
            flags |= FFX_FSR3UPSCALER_ENABLE_DEPTH_INFINITE;
        }

        if (!mInitialized || mInput.width < colorInfo.extent.width ||
            mInput.height < colorInfo.extent.height || mOutput.width != outputInfo.extent.width ||
            mOutput.height != outputInfo.extent.height || mFlags != flags)
        {
            releaseEffect();
            const VkExtent3D capacity = {images.maxRenderWidth, images.maxRenderHeight, 1};
            if (!createEffect(worker, capacity, outputInfo.extent, flags))
            {
                ERR() << "NGE FSR 3.1 could not create the upscaler";
                return false;
            }
            reset = true;
        }

        if (!PrepareImages(worker, color, depth, motion, output))
        {
            ERR() << "NGE FSR 3.1 received Vulkan layouts " << color->getCurrentLayout(renderer)
                  << '/' << depth->getCurrentLayout(renderer) << '/'
                  << motion->getCurrentLayout(renderer) << '/'
                  << output->getCurrentLayout(renderer);
            return false;
        }

        rx::vk::ScopedPrimaryCommandBuffer commands(worker->getDevice());
        if (renderer->getCommandBufferOneOff(worker, worker->getProtectionType(), &commands) !=
            angle::Result::Continue)
        {
            return false;
        }
        FfxFsr3UpscalerDispatchDescription dispatch{};
        dispatch.commandList   = mApi.commandList(commands.get().getHandle());
        dispatch.color         = wrapImage(*color, FFX_RESOURCE_STATE_COMPUTE_READ);
        dispatch.depth         = wrapImage(*depth, FFX_RESOURCE_STATE_COMPUTE_READ);
        dispatch.motionVectors = wrapImage(*motion, FFX_RESOURCE_STATE_COMPUTE_READ);
        dispatch.output        = wrapImage(*output, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
        dispatch.dilatedDepth  = mUpscaleBackend.fpGetResource(&mUpscaleBackend, mUpscaleShared[0]);
        dispatch.dilatedMotionVectors =
            mUpscaleBackend.fpGetResource(&mUpscaleBackend, mUpscaleShared[1]);
        dispatch.reconstructedPrevNearestDepth =
            mUpscaleBackend.fpGetResource(&mUpscaleBackend, mUpscaleShared[2]);
        dispatch.jitterOffset            = {frame.jitterX, frame.jitterY};
        dispatch.motionVectorScale       = {frame.motionScaleX, frame.motionScaleY};
        dispatch.renderSize              = {colorInfo.extent.width, colorInfo.extent.height};
        dispatch.upscaleSize             = mOutput;
        dispatch.enableSharpening        = sharpness > 0;
        dispatch.sharpness               = sharpness;
        dispatch.frameTimeDelta          = frame.frameTimeMilliseconds;
        dispatch.preExposure             = frame.preExposure;
        dispatch.reset                   = reset;
        dispatch.cameraNear              = frame.nearPlane;
        dispatch.cameraFar               = frame.farPlane;
        dispatch.cameraFovAngleVertical  = frame.verticalFovRadians;
        dispatch.viewSpaceToMetersFactor = 1.0f;

        auto &slot = mUpscaleUse[mUpscaleFrame % mUpscaleUse.size()];
        if (renderer->finishResourceUse(worker, slot) != angle::Result::Continue)
        {
            return false;
        }
        slot.reset();
        mApi.device(&mDevice);
        FfxErrorCode status = mApi.dispatch(&mContext, &dispatch);
        if (status != FFX_OK)
        {
            ERR() << "NGE FSR 3.1 upscaler dispatch failed with status " << status;
            return false;
        }
        if (!SubmitEffect(worker, std::move(commands), {color, depth, motion, output}, slot))
        {
            return false;
        }
        mHasDispatch = true;
        ++mUpscaleFrame;
        return true;
    }

    bool interpolate(gl::Context *context,
                     const TemporalImages &images,
                     GLuint,
                     const EGLCompositorTemporalNGE &frame,
                     bool reset) override
    {
        if (!mApi.canInterpolate())
        {
            return false;
        }
        ScopedContextMutexLock lock(&context->getContextMutex());
        auto *worker   = rx::vk::GetImpl(context);
        auto *renderer = worker->getRenderer();
        auto *color    = GetImage(context, worker, images.color);
        auto *depth    = GetImage(context, worker, images.depth);
        auto *motion   = GetImage(context, worker, images.motion);
        auto *output   = GetImage(context, worker, images.output, true);
        if (!color || !depth || !motion || !output)
        {
            return false;
        }
        const auto colorInfo  = color->getVkImageCreateInfo();
        const auto depthInfo  = depth->getVkImageCreateInfo();
        const auto outputInfo = output->getVkImageCreateInfo();
        // Optical flow creates six half-resolution luma levels. The last must be nonempty.
        constexpr unsigned kMinOpticalFlowExtent = 1u << 6;
        if (colorInfo.format != outputInfo.format ||
            !(outputInfo.usage & VK_IMAGE_USAGE_STORAGE_BIT) || depthInfo.extent.width < 2 ||
            depthInfo.extent.height < 2 || outputInfo.extent.width < kMinOpticalFlowExtent ||
            outputInfo.extent.height < kMinOpticalFlowExtent)
        {
            return false;
        }
        uint32_t flags = 0;
        if (frame.flags & EGL_COMPOSITOR_REVERSED_DEPTH_BIT_NGE)
        {
            flags |= FFX_FRAMEINTERPOLATION_ENABLE_DEPTH_INVERTED;
        }
        if (std::isinf(frame.farPlane))
        {
            flags |= FFX_FRAMEINTERPOLATION_ENABLE_DEPTH_INFINITE;
        }
        if (colorInfo.format == VK_FORMAT_R16G16B16A16_SFLOAT)
        {
            flags |= FFX_FRAMEINTERPOLATION_ENABLE_HDR_COLOR_INPUT;
        }
        const FfxSurfaceFormat format =
            mApi.description(color->getImage().getHandle(), colorInfo, FFX_RESOURCE_USAGE_READ_ONLY)
                .format;
        const FfxDimensions2D input   = {depthInfo.extent.width, depthInfo.extent.height};
        const FfxDimensions2D display = {outputInfo.extent.width, outputInfo.extent.height};
        if (input.width > display.width || input.height > display.height)
        {
            return false;
        }
        const bool sameOutput = mInterpolationDisplay.width == display.width &&
                                mInterpolationDisplay.height == display.height &&
                                mInterpolationFlags == flags && mInterpolationFormat == format;
        if (!mInterpolation || !sameOutput || mInterpolationInput.width < input.width ||
            mInterpolationInput.height < input.height)
        {
            // A failed allocation can leave the driver under memory pressure. Keep
            // presenting real frames. A smaller request must be able to recover at once.
            if (mRetryDelay && sameOutput && mInterpolationInput.width == input.width &&
                mInterpolationInput.height == input.height)
            {
                --mRetryDelay;
                return false;
            }
            releaseInterpolation();
            mInterpolationInput   = {images.maxRenderWidth, images.maxRenderHeight};
            mInterpolationDisplay = display;
            mInterpolationFlags   = flags;
            mInterpolationFormat  = format;
            mRetryDelay           = 0;
            if (!createInterpolation(worker, mInterpolationInput, display, flags, format))
            {
                releaseInterpolation();
                mInterpolationInput = input;
                mRetryDelay = 120;
                return false;
            }
            reset = true;
        }

        if (!PrepareImages(worker, color, depth, motion, output))
        {
            return false;
        }
        rx::vk::ScopedPrimaryCommandBuffer commands(worker->getDevice());
        if (renderer->getCommandBufferOneOff(worker, worker->getProtectionType(), &commands) !=
            angle::Result::Continue)
        {
            return false;
        }

        const auto inputColor            = wrapImage(*color, FFX_RESOURCE_STATE_COMPUTE_READ);
        const auto list                  = mApi.commandList(commands.get().getHandle());
        constexpr auto kTransferFunction = FFX_BACKBUFFER_TRANSFER_FUNCTION_SCRGB;
        auto sharedResource              = [&](SharedResource index) {
            return mSharedBackend.fpGetResource(&mSharedBackend, mSharedImages[index]);
        };

        FfxOpticalflowDispatchDescription flow{};
        flow.commandList                = list;
        flow.color                      = inputColor;
        flow.opticalFlowVector          = sharedResource(OpticalVectors);
        flow.opticalFlowSCD             = sharedResource(SceneChange);
        flow.reset                      = reset;
        flow.backbufferTransferFunction = kTransferFunction;
        flow.minMaxLuminance            = {0, 1000};

        FfxFrameInterpolationPrepareDescription prepare{};
        prepare.commandList             = list;
        prepare.renderSize              = input;
        prepare.jitterOffset            = {frame.jitterX, frame.jitterY};
        prepare.motionVectorScale       = {frame.motionScaleX, frame.motionScaleY};
        prepare.frameTimeDelta          = frame.frameTimeMilliseconds;
        prepare.cameraNear              = frame.nearPlane;
        prepare.cameraFar               = frame.farPlane;
        prepare.viewSpaceToMetersFactor = 1;
        prepare.cameraFovAngleVertical  = frame.verticalFovRadians;
        prepare.depth                   = wrapImage(*depth, FFX_RESOURCE_STATE_COMPUTE_READ);
        prepare.motionVectors           = wrapImage(*motion, FFX_RESOURCE_STATE_COMPUTE_READ);
        prepare.frameID                 = mInterpolationFrame + 1;
        prepare.dilatedDepth            = sharedResource(DilatedDepth);
        prepare.dilatedMotionVectors    = sharedResource(DilatedMotion);
        prepare.reconstructedPrevDepth  = sharedResource(PreviousDepth);

        FfxFrameInterpolationDispatchDescription dispatch{};
        dispatch.commandList       = list;
        dispatch.displaySize       = display;
        dispatch.renderSize        = input;
        dispatch.currentBackBuffer = inputColor;
        dispatch.output            = wrapImage(*output, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
        dispatch.interpolationRect = {0, 0, static_cast<int32_t>(display.width),
                                      static_cast<int32_t>(display.height)};
        dispatch.opticalFlowVector = flow.opticalFlowVector;
        dispatch.opticalFlowSceneChangeDetection = flow.opticalFlowSCD;
        dispatch.opticalFlowBufferSize           = {flow.opticalFlowVector.description.width,
                                                    flow.opticalFlowVector.description.height};
        dispatch.opticalFlowScale                = {1.0f / display.width, 1.0f / display.height};
        dispatch.opticalFlowBlockSize            = 8;
        dispatch.cameraNear                      = frame.nearPlane;
        dispatch.cameraFar                       = frame.farPlane;
        dispatch.cameraFovAngleVertical          = frame.verticalFovRadians;
        dispatch.viewSpaceToMetersFactor         = 1;
        dispatch.frameTimeDelta                  = frame.frameTimeMilliseconds;
        dispatch.reset                           = reset;
        dispatch.backBufferTransferFunction      = kTransferFunction;
        dispatch.minMaxLuminance[1]              = 1000;
        dispatch.frameID                         = prepare.frameID;
        dispatch.dilatedDepth                    = prepare.dilatedDepth;
        dispatch.dilatedMotionVectors            = prepare.dilatedMotionVectors;
        dispatch.reconstructedPrevDepth          = prepare.reconstructedPrevDepth;

        auto &slot = mInterpolationUse[mInterpolationFrame % mInterpolationUse.size()];
        if (renderer->finishResourceUse(worker, slot) != angle::Result::Continue)
        {
            return false;
        }
        slot.reset();
        mApi.device(&mDevice);
        if (mApi.dispatchFlow(mFlow.get(), &flow) != FFX_OK ||
            mApi.prepareInterpolation(mInterpolation.get(), &prepare) != FFX_OK ||
            mApi.dispatchInterpolation(mInterpolation.get(), &dispatch) != FFX_OK ||
            !SubmitEffect(worker, std::move(commands), {color, depth, motion, output}, slot))
        {
            releaseInterpolation();
            return false;
        }
        mHasInterpolated = true;
        ++mInterpolationFrame;
        return true;
    }

  private:
    enum SharedResource
    {
        OpticalVectors,
        SceneChange,
        DilatedDepth,
        DilatedMotion,
        PreviousDepth,
        SharedResourceCount
    };

    bool createInterpolation(rx::ContextVk *worker,
                             FfxDimensions2D input,
                             FfxDimensions2D display,
                             uint32_t flags,
                             FfxSurfaceFormat format)
    {
        mRenderer = worker->getRenderer();
        mQueue    = mRenderer->getQueue(worker->getPriority());
        constexpr unsigned kContexts =
            1 + FFX_FRAMEINTERPOLATION_CONTEXT_COUNT + FFX_OPTICALFLOW_CONTEXT_COUNT;
        mDevice = MakeFsrDeviceContext(mRenderer);
        const FfxDevice device = mApi.device(&mDevice);
        const size_t size      = mApi.scratchSize(mRenderer->getPhysicalDevice(), kContexts);
        auto failed = [&](const char *stage, FfxErrorCode status) {
            ERR() << "NGE FSR 3.1 interpolation failed at " << stage << " (code " << status
                  << ", render " << input.width << "x" << input.height << ", display "
                  << display.width << "x" << display.height << ", format " << format << ")";
            return false;
        };
        if (size == 0)
        {
            return failed("scratch size", FFX_ERROR_INSUFFICIENT_MEMORY);
        }
        // resize alone preserves the previous backend's context bookkeeping.
        mSharedBackend = {};
        mInterpolationScratch.clear();
        mInterpolationScratch.resize((size + sizeof(std::max_align_t) - 1) /
                                     sizeof(std::max_align_t));
        FfxErrorCode status =
            mApi.getInterface(&mSharedBackend, device, mInterpolationScratch.data(), size, kContexts);
        if (status != FFX_OK)
        {
            return failed("Vulkan interface", status);
        }
        status = mSharedBackend.fpCreateBackendContext(&mSharedBackend, FFX_EFFECT_SHAREDRESOURCES,
                                                       nullptr, &mSharedContextId);
        if (status != FFX_OK)
        {
            return failed("shared context", status);
        }
        mHasShared = true;
        FfxOpticalflowContextDescription flow{};
        flow.backendInterface = mSharedBackend;
        flow.resolution       = display;
        auto flowContext      = std::make_unique<FfxOpticalflowContext>();
        status = mApi.createFlow(flowContext.get(), &flow);
        if (status != FFX_OK)
        {
            return failed("optical flow", status);
        }
        mFlow = std::move(flowContext);
        FfxFrameInterpolationContextDescription interpolation{};
        interpolation.backendInterface                  = mSharedBackend;
        interpolation.maxRenderSize                     = input;
        interpolation.displaySize                       = display;
        interpolation.flags                             = flags;
        interpolation.backBufferFormat                  = format;
        interpolation.previousInterpolationSourceFormat = format;
        auto context = std::make_unique<FfxFrameInterpolationContext>();
        status = mApi.createInterpolation(context.get(), &interpolation);
        if (status != FFX_OK)
        {
            return failed("interpolator", status);
        }
        mInterpolation = std::move(context);

        FfxOpticalflowSharedResourceDescriptions flowImages{};
        FfxFrameInterpolationSharedResourceDescriptions interpolationImages{};
        status = mApi.flowResources(mFlow.get(), &flowImages);
        if (status != FFX_OK)
        {
            return failed("optical flow descriptions", status);
        }
        status = mApi.interpolationResources(mInterpolation.get(), &interpolationImages);
        if (status != FFX_OK)
        {
            return failed("interpolation descriptions", status);
        }
        for (auto *image :
             {&flowImages.opticalFlowVector, &flowImages.opticalFlowSCD,
              &interpolationImages.dilatedDepth, &interpolationImages.dilatedMotionVectors,
              &interpolationImages.reconstructedPrevNearestDepth})
        {
            status = mSharedBackend.fpCreateResource(&mSharedBackend, image, mSharedContextId,
                                                     &mSharedImages[mSharedCount]);
            if (status != FFX_OK)
            {
                return failed("shared image", status);
            }
            ++mSharedCount;
        }
        return true;
    }

    void waitForEffects()
    {
        // Destruction frees the SDK's own descriptor pools, images and pipelines.
        mRenderer->lockVulkanQueueForExternalAccess();
        (void)vkQueueWaitIdle(mQueue);
        mRenderer->unlockVulkanQueueForExternalAccess();
    }

    void releaseInterpolation()
    {
        if (mHasShared)
        {
            mApi.device(&mDevice);
        }
        if (mHasInterpolated)
        {
            waitForEffects();
            mHasInterpolated = false;
        }
        if (mInterpolation)
        {
            mApi.destroyInterpolation(mInterpolation.get());
            mInterpolation.reset();
        }
        if (mFlow)
        {
            mApi.destroyFlow(mFlow.get());
            mFlow.reset();
        }
        if (mHasShared)
        {
            for (size_t i = 0; i < mSharedCount; ++i)
            {
                mSharedBackend.fpDestroyResource(&mSharedBackend, mSharedImages[i],
                                                 mSharedContextId);
            }
            mSharedBackend.fpDestroyBackendContext(&mSharedBackend, mSharedContextId);
            mHasShared   = false;
            mSharedCount = 0;
        }
        mInterpolationFrame = 0;
        mInterpolationUse   = {};
    }

    FfxResource wrapImage(const rx::vk::ImageHelper &image, FfxResourceStates state)
    {
        // ANGLE may keep sampled inputs in GENERAL with unified image layouts.
        // FidelityFX restores the imported state when it unregisters each image.
        if (state == FFX_RESOURCE_STATE_COMPUTE_READ &&
            image.getCurrentLayout(mRenderer) == VK_IMAGE_LAYOUT_GENERAL)
        {
            state = FFX_RESOURCE_STATE_GENERIC_READ;
        }
        const VkImage native   = image.getImage().getHandle();
        VkImageCreateInfo info = image.getVkImageCreateInfo();
        // Storage images are mutable for GLES view compatibility. Their base format is linear.
        info.flags &= ~VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
        const FfxResourceDescription description = mApi.description(
            native, info,
            (image.getAspectFlags() & VK_IMAGE_ASPECT_DEPTH_BIT) ? FFX_RESOURCE_USAGE_DEPTHTARGET
                                                                 : FFX_RESOURCE_USAGE_READ_ONLY);
        return mApi.resource(reinterpret_cast<void *>(native), description, nullptr, state);
    }

    bool createEffect(rx::ContextVk *worker,
                      const VkExtent3D &input,
                      const VkExtent3D &output,
                      uint32_t flags)
    {
        auto *renderer               = worker->getRenderer();
        constexpr unsigned kContexts = 1 + FFX_FSR3UPSCALER_CONTEXT_COUNT;
        mDevice = MakeFsrDeviceContext(renderer);
        const FfxDevice device = mApi.device(&mDevice);
        const size_t size      = mApi.scratchSize(renderer->getPhysicalDevice(), kContexts);
        if (size == 0)
        {
            return false;
        }
        mScratch.resize((size + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
        FfxFsr3UpscalerContextDescription description{};
        FfxErrorCode status =
            mApi.getInterface(&mUpscaleBackend, device, mScratch.data(), size, kContexts);
        if (status != FFX_OK ||
            mUpscaleBackend.fpCreateBackendContext(&mUpscaleBackend, FFX_EFFECT_SHAREDRESOURCES,
                                                   nullptr, &mUpscaleSharedId) != FFX_OK)
        {
            ERR() << "NGE FSR 3.1 Vulkan interface returned " << status;
            return false;
        }
        mHasUpscaleShared            = true;
        description.backendInterface = mUpscaleBackend;
        description.flags            = flags;
        description.maxRenderSize    = {input.width, input.height};
        description.maxUpscaleSize   = {output.width, output.height};
        status                       = mApi.create(&mContext, &description);
        if (status != FFX_OK)
        {
            ERR() << "NGE FSR 3.1 upscaler creation returned " << status;
            releaseEffect();
            return false;
        }
        mRenderer    = renderer;
        mQueue       = renderer->getQueue(worker->getPriority());
        mInput       = description.maxRenderSize;
        mOutput      = description.maxUpscaleSize;
        mFlags       = flags;
        mInitialized = true;
        FfxFsr3UpscalerSharedResourceDescriptions resources{};
        if (mApi.upscalerResources(&mContext, &resources) != FFX_OK)
        {
            releaseEffect();
            return false;
        }
        for (auto *image : {&resources.dilatedDepth, &resources.dilatedMotionVectors,
                            &resources.reconstructedPrevNearestDepth})
        {
            if (mUpscaleBackend.fpCreateResource(&mUpscaleBackend, image, mUpscaleSharedId,
                                                 &mUpscaleShared[mUpscaleSharedCount]) != FFX_OK)
            {
                releaseEffect();
                return false;
            }
            ++mUpscaleSharedCount;
        }
        return true;
    }

    void releaseEffect()
    {
        if (mHasUpscaleShared)
        {
            mApi.device(&mDevice);
        }
        if (mInitialized)
        {
            if (mHasDispatch)
            {
                waitForEffects();
            }
            mApi.destroy(&mContext);
            mInitialized = false;
            mHasDispatch = false;
        }
        if (mHasUpscaleShared)
        {
            for (size_t i = 0; i < mUpscaleSharedCount; ++i)
            {
                mUpscaleBackend.fpDestroyResource(&mUpscaleBackend, mUpscaleShared[i],
                                                  mUpscaleSharedId);
            }
            mUpscaleBackend.fpDestroyBackendContext(&mUpscaleBackend, mUpscaleSharedId);
            mHasUpscaleShared   = false;
            mUpscaleSharedCount = 0;
        }
        mUpscaleFrame = 0;
        mUpscaleUse   = {};
    }

    void releaseDlss()
    {
        if (mSession)
        {
            if (mRenderer)
                waitForEffects();
            mDlss->destroy(mSession);
            mSession = nullptr;
            mNgxUse.reset();
        }
    }

    std::unique_ptr<angle::Library> mLibrary;
    const nge::Dlss *mDlss = nullptr;
    void *mSession = nullptr;
    rx::vk::ResourceUse mNgxUse;
    bool mProbed = false;
    unsigned mRetryNgx = 0, mRetries = 0, mStableFrames = 0;
    int mBackend = 0;
    Fsr31Api mApi;
    rx::vk::Renderer *mRenderer = nullptr;
    VkQueue mQueue              = VK_NULL_HANDLE;
    VkDeviceContext mDevice{};
    FfxFsr3UpscalerContext mContext{};
    std::vector<std::max_align_t> mScratch;
    FfxDimensions2D mInput{};
    FfxDimensions2D mOutput{};
    uint32_t mFlags   = 0;
    bool mInitialized = false;
    bool mHasDispatch = false;
    FfxInterface mUpscaleBackend{};
    FfxResourceInternal mUpscaleShared[3]{};
    uint32_t mUpscaleSharedId  = 0;
    size_t mUpscaleSharedCount = 0;
    bool mHasUpscaleShared     = false;
    uint64_t mUpscaleFrame     = 0;
    std::array<rx::vk::ResourceUse, FFX_MAX_QUEUED_FRAMES> mUpscaleUse;
    std::unique_ptr<FfxFrameInterpolationContext> mInterpolation;
    std::unique_ptr<FfxOpticalflowContext> mFlow;
    std::vector<std::max_align_t> mInterpolationScratch;
    FfxInterface mSharedBackend{};
    FfxResourceInternal mSharedImages[SharedResourceCount]{};
    uint32_t mSharedContextId = 0;
    size_t mSharedCount       = 0;
    bool mHasShared           = false;
    bool mHasInterpolated     = false;
    FfxDimensions2D mInterpolationInput{};
    FfxDimensions2D mInterpolationDisplay{};
    FfxSurfaceFormat mInterpolationFormat = FFX_SURFACE_FORMAT_UNKNOWN;
    uint32_t mInterpolationFlags          = 0;
    unsigned mRetryDelay                 = 0;
    uint64_t mInterpolationFrame          = 0;
    // Prepare and dispatch both advance the per-effect Vulkan descriptor ring.
    std::array<rx::vk::ResourceUse, FFX_MAX_QUEUED_FRAMES / 2> mInterpolationUse;
};

}  // namespace

bool SupportsFsr31(const gl::Context *context)
{
    return IsFsrDevice(context) && Fsr31Api().valid();
}

bool SupportsFsr31Interpolation(const gl::Context *context)
{
    return IsFsrDevice(context) &&
           rx::vk::GetImpl(context)
               ->getRenderer()
               ->getEnabledFeatures()
               .features.shaderStorageImageReadWithoutFormat &&
           Fsr31Api().canInterpolate();
}

std::unique_ptr<TemporalScaler> CreateFsr31Scaler(const gl::Context *context)
{
    if (!IsFsrDevice(context))
    {
        return nullptr;
    }
    auto scaler = std::make_unique<VulkanFsr31Scaler>();
    if (!scaler->available())
    {
        return nullptr;
    }
    return scaler;
}

}  // namespace egl::composer
