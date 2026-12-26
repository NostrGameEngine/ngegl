// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#include "libANGLE/renderer/vulkan/OpenXrVk.h"
#include "libANGLE/Context.h"
#include "libANGLE/Display.h"
#include "libANGLE/Texture.h"
#include "libANGLE/renderer/vulkan/ContextVk.h"
#include "libANGLE/renderer/vulkan/TextureVk.h"
#include "libANGLE/renderer/vulkan/vk_renderer.h"

namespace rx::vk
{
thread_local XrBootstrap gXrBootstrap = {};

EGLBoolean EGLAPIENTRY PrepareOpenXR(const EGLXrBootstrapNGE *callbacks)
{
    if (!callbacks)
    {
        gXrBootstrap = {};
        return EGL_TRUE;
    }
    if (gXrBootstrap.callbacks.user || !callbacks->user || !callbacks->createInstance ||
        !callbacks->chooseDevice || !callbacks->createDevice)
        return EGL_FALSE;
    gXrBootstrap.callbacks = *callbacks;
    return EGL_TRUE;
}

bool BindOpenXR(gl::Context *context, EGLXrBindingNGE *binding)
{
    if (!context || !binding || !context->getDisplay()->getExtensions().vulkanImageANGLE)
        return false;
    egl::ScopedContextMutexLock lock(&context->getContextMutex());
    auto *worker = GetImpl(context);
    auto *renderer = worker->getRenderer();
    if (!gXrBootstrap.device || renderer->getDevice() != gXrBootstrap.device ||
        renderer->getInstance() != gXrBootstrap.instance)
        return false;
    const auto queue = renderer->getDeviceQueueIndex(worker->getPriority());
    *binding = {renderer->getInstance(), renderer->getPhysicalDevice(), renderer->getDevice(),
                queue.familyIndex(), queue.queueIndex()};
    gXrBootstrap = {};
    return true;
}

bool PresentOpenXR(gl::Context *context, const EGLXrProjectionNGE &projection)
{
    if (!context || !projection.image || !projection.texture || !projection.layers ||
        !context->getDisplay()->getExtensions().vulkanImageANGLE)
        return false;
    egl::ScopedContextMutexLock lock(&context->getContextMutex());
    auto *worker = GetImpl(context);
    auto *renderer = worker->getRenderer();
    auto queue = renderer->getDeviceQueueIndex(worker->getPriority());
    const auto &binding = projection.binding;
    if (renderer->getDevice() != binding.device || renderer->getInstance() != binding.instance ||
        renderer->getPhysicalDevice() != binding.physicalDevice ||
        queue.familyIndex() != binding.queueFamily || queue.queueIndex() != binding.queueIndex)
        return false;

    auto *texture = context->getTexture(gl::TextureID{projection.texture});
    if (!texture || texture->getType() != gl::TextureType::_2DArray)
        return false;
    auto *impl = GetImpl(texture);
    if (impl->ensureImageAndReadViewsInitialized(worker, ImageMipLevels::EnabledLevels) !=
        angle::Result::Continue)
        return false;
    auto &source = impl->getImage();
    const auto &info = source.getVkImageCreateInfo();
    if (info.extent.width != projection.width || info.extent.height != projection.height ||
        info.arrayLayers != projection.layers || info.format != projection.format ||
        info.samples != VK_SAMPLE_COUNT_1_BIT || !(info.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        source.getAspectFlags() != VK_IMAGE_ASPECT_COLOR_BIT ||
        source.getImage().getHandle() == projection.image)
        return false;

    if (projection.flipY)
    {
        VkFormatProperties props = {};
        vkGetPhysicalDeviceFormatProperties(binding.physicalDevice, info.format, &props);
        constexpr auto features = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
        if ((props.optimalTilingFeatures & features) != features)
            return false;
    }

    CommandResources access;
    access.onImageTransferRead(VK_IMAGE_ASPECT_COLOR_BIT, &source);
    OutsideRenderPassCommandBuffer *preparation = nullptr;
    if (worker->getOutsideRenderPassCommandBuffer(access, &preparation) != angle::Result::Continue ||
        worker->flushAndSubmitCommands(nullptr, nullptr, QueueSubmitReason::GLFlush) !=
            angle::Result::Continue)
        return false;
    const auto layout = source.getCurrentLayout(renderer);
    if (layout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && layout != VK_IMAGE_LAYOUT_GENERAL)
        return false;

    ScopedPrimaryCommandBuffer commands(worker->getDevice());
    if (renderer->getCommandBufferOneOff(worker, worker->getProtectionType(), &commands) !=
        angle::Result::Continue)
        return false;
    const VkCommandBuffer cmd = commands.get().getHandle();
    // OpenXR owns the destination. Overwrite all layers and release in the
    // color attachment layout on the exact queue supplied to xrCreateSession.
    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, projection.layers};
    barrier.image = projection.image;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
    const VkImageSubresourceLayers layers = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, projection.layers};
    if (projection.flipY)
    {
        VkImageBlit blit = {};
        blit.srcSubresource = blit.dstSubresource = layers;
        blit.srcOffsets[1] = {static_cast<int32_t>(projection.width),
                              static_cast<int32_t>(projection.height), 1};
        blit.dstOffsets[0].y = blit.srcOffsets[1].y;
        blit.dstOffsets[1] = {blit.srcOffsets[1].x, 0, 1};
        vkCmdBlitImage(cmd, source.getImage().getHandle(), layout, barrier.image, barrier.newLayout,
                       1, &blit, VK_FILTER_NEAREST);
    }
    else
    {
        VkImageCopy copy = {};
        copy.srcSubresource = copy.dstSubresource = layers;
        copy.extent = info.extent;
        vkCmdCopyImage(cmd, source.getImage().getHandle(), layout, barrier.image, barrier.newLayout,
                       1, &copy);
    }
    barrier.oldLayout = barrier.newLayout;
    barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
    QueueSerial submitted;
    if (commands.get().end() != VK_SUCCESS ||
        renderer->queueSubmitOneOff(worker, std::move(commands), worker->getProtectionType(),
                                    worker->getPriority(), VK_NULL_HANDLE, 0, &submitted) !=
            angle::Result::Continue)
        return false;
    source.setQueueSerial(submitted);
    return true;
}
}  // namespace rx::vk
