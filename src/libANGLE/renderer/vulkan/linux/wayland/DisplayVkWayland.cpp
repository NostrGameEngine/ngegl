//
// Copyright 2021-2022 The ANGLE Project Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// DisplayVkWayland.cpp:
//    Implements the class methods for DisplayVkWayland.
//

#include "libANGLE/renderer/vulkan/linux/wayland/DisplayVkWayland.h"
#include "common/unsafe_buffers.h"

#include <wayland-client.h>

#include <algorithm>
#include <cstring>

#include "common/angleutils.h"
#include "common/linux/dma_buf_utils.h"
#include "common/system_utils.h"
#include "libANGLE/Display.h"
#include "libANGLE/renderer/vulkan/linux/wayland/WindowSurfaceVkWayland.h"
#include "libANGLE/renderer/vulkan/vk_caps_utils.h"
#include "libANGLE/renderer/vulkan/vk_renderer.h"

namespace rx
{

namespace
{
// Keep registry dispatch on a private queue. EGL initialization must not dispatch
// the application's default queue (SDL, GLFW or another toolkit owns it).
class ScopedWaylandFormatQuery
{
  public:
    explicit ScopedWaylandFormatQuery(wl_display *display) : mDisplay(display) {}

    ~ScopedWaylandFormatQuery()
    {
        if (mVkSurface != VK_NULL_HANDLE)
        {
            VK_CALL(vkDestroySurfaceKHR, mInstance, mVkSurface, nullptr);
        }
        if (mSurface)
        {
            wl_surface_destroy(mSurface);
        }
        if (mCompositor)
        {
            wl_compositor_destroy(mCompositor);
        }
        if (mRegistry)
        {
            wl_registry_destroy(mRegistry);
        }
        if (mWrapper)
        {
            wl_proxy_wrapper_destroy(mWrapper);
        }
        if (mQueue)
        {
            wl_event_queue_destroy(mQueue);
        }
    }

    bool initialize(VkInstance instance)
    {
        mInstance = instance;
        mQueue = wl_display_create_queue(mDisplay);
        if (!mQueue)
        {
            return false;
        }
        mWrapper = static_cast<wl_display *>(wl_proxy_create_wrapper(mDisplay));
        if (!mWrapper)
        {
            return false;
        }
        wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(mWrapper), mQueue);
        mRegistry = wl_display_get_registry(mWrapper);
        if (!mRegistry)
        {
            return false;
        }
        static const wl_registry_listener listener = {HandleGlobal, HandleGlobalRemove};
        if (wl_registry_add_listener(mRegistry, &listener, this) < 0 ||
            wl_display_roundtrip_queue(mDisplay, mQueue) < 0 || !mCompositor)
        {
            return false;
        }
        mSurface = wl_compositor_create_surface(mCompositor);
        if (!mSurface)
        {
            return false;
        }
        VkWaylandSurfaceCreateInfoKHR info = {};
        info.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
        info.display = mDisplay;
        info.surface = mSurface;
        return VK_CALL(vkCreateWaylandSurfaceKHR, mInstance, &info, nullptr, &mVkSurface) ==
               VK_SUCCESS;
    }

    VkSurfaceKHR get() const { return mVkSurface; }

  private:
    static void HandleGlobal(void *data, wl_registry *registry, uint32_t name,
                             const char *interface, uint32_t version)
    {
        auto *self = static_cast<ScopedWaylandFormatQuery *>(data);
        if (!self->mCompositor && std::strcmp(interface, wl_compositor_interface.name) == 0)
        {
            self->mCompositor = static_cast<wl_compositor *>(
                wl_registry_bind(registry, name, &wl_compositor_interface, std::min(version, 4u)));
        }
    }
    static void HandleGlobalRemove(void *, wl_registry *, uint32_t) {}

    wl_display *mDisplay;
    wl_display *mWrapper = nullptr;
    wl_event_queue *mQueue = nullptr;
    wl_registry *mRegistry = nullptr;
    wl_compositor *mCompositor = nullptr;
    wl_surface *mSurface = nullptr;
    VkInstance mInstance = VK_NULL_HANDLE;
    VkSurfaceKHR mVkSurface = VK_NULL_HANDLE;
};
}  // namespace

DisplayVkWayland::DisplayVkWayland(const egl::DisplayState &state)
    : DisplayVkLinux(state), mOwnDisplay(false), mWaylandDisplay(nullptr)
{}

egl::Error DisplayVkWayland::initialize(egl::Display *display)
{
    EGLNativeDisplayType nativeDisplay = display->getNativeDisplayId();
    if (nativeDisplay == EGL_DEFAULT_DISPLAY)
    {
        mOwnDisplay     = true;
        mWaylandDisplay = wl_display_connect(nullptr);
    }
    else
    {
        mWaylandDisplay = reinterpret_cast<wl_display *>(nativeDisplay);
    }

    if (!mWaylandDisplay)
    {
        ERR() << "Failed to retrieve wayland display";
        return egl::Error(EGL_NOT_INITIALIZED);
    }

    egl::Error ret = DisplayVk::initialize(display);
    if (ret.isError())
    {
        return ret;
    }

    return ret;
}

void DisplayVkWayland::terminate()
{
    if (mOwnDisplay)
    {
        wl_display_disconnect(mWaylandDisplay);
        mOwnDisplay = false;
    }
    mWaylandDisplay = nullptr;
    DisplayVk::terminate();
}

bool DisplayVkWayland::isValidNativeWindow(EGLNativeWindowType window) const
{
    // Wayland display Errors are fatal.
    // If this function returns non-zero, the display is not valid anymore.
    int error = wl_display_get_error(mWaylandDisplay);
    if (error)
    {
        WARN() << "Wayland window is not valid: " << error << " " << strerror(error);
    }
    return error == 0;
}

SurfaceImpl *DisplayVkWayland::createWindowSurfaceVk(const egl::SurfaceState &state,
                                                     EGLNativeWindowType window)
{
    return new WindowSurfaceVkWayland(state, window, mWaylandDisplay);
}

egl::ConfigSet DisplayVkWayland::generateConfigs()
{
    // Retain the existing SDR config. HDR candidates also need real Vulkan
    // attachment/transfer support; WSI support is checked separately below.
    std::vector<GLenum> kColorFormats = {GL_BGRA8_EXT};
    for (GLenum candidate : {GL_RGB10_A2_EXT, GL_RGBA16F_EXT})
    {
        const vk::Format &format = mRenderer->getFormat(candidate);
        if (mRenderer->hasImageFormatFeatureBits(
                format.getActualRenderableImageFormatID(),
                VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                    VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
                    VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT))
        {
            kColorFormats.push_back(candidate);
        }
    }

    std::vector<GLenum> depthStencilFormats(
        egl_vk::kConfigDepthStencilFormats,
        ANGLE_UNSAFE_TODO(egl_vk::kConfigDepthStencilFormats +
                          ArraySize(egl_vk::kConfigDepthStencilFormats)));

    if (getCaps().stencil8)
    {
        depthStencilFormats.push_back(GL_STENCIL_INDEX8);
    }
    return egl_vk::GenerateConfigs(kColorFormats.data(), kColorFormats.size(),
                                   depthStencilFormats.data(), depthStencilFormats.size(), this);
}

void DisplayVkWayland::checkConfigSupport(egl::Config *config)
{
    // Wayland has no native visual ID. A renderable format is not necessarily
    // presentable; retain pbuffer support but remove WINDOW_BIT when unsupported.
    const VkFormat format = mRenderer->getFormat(config->renderTargetFormat)
                                .getActualRenderableImageVkFormat(mRenderer);
    if (hasSupportedSurfaceFormats())
    {
        if (!isConfigFormatSupported(format))
        {
            config->surfaceType &= ~EGL_WINDOW_BIT;
        }
    }
    else if (config->renderTargetFormat != GL_BGRA8_EXT)
    {
        // Discovery failure must not regress the old SDR path or invent HDR WSI.
        config->surfaceType &= ~EGL_WINDOW_BIT;
    }
}

void DisplayVkWayland::initSupportedSurfaceFormatColorspaces()
{
    // Always use this display's actual Wayland WSI. On failure, retain no stale
    // capabilities from an earlier initialization or a platform-agnostic query.
    clearSupportedSurfaceFormatColorspaces();

    // Desktop ICDs need not implement VK_GOOGLE_surfaceless_query. Ask the actual
    // Wayland WSI using a temporary, unmapped native surface instead.
    ScopedWaylandFormatQuery query(mWaylandDisplay);
    if (!query.initialize(mRenderer->getInstance()) ||
        !cacheSupportedSurfaceFormatColorspaces(query.get()))
    {
        WARN() << "Wayland surface format discovery failed; no additional HDR capabilities assumed";
    }
}

const char *DisplayVkWayland::getWSIExtension() const
{
    return VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME;
}

angle::NativeWindowSystem DisplayVkWayland::getWindowSystem() const
{
    return angle::NativeWindowSystem::Wayland;
}

bool IsVulkanWaylandDisplayAvailable()
{
    wl_display *display = wl_display_connect(nullptr);
    if (!display)
    {
        return false;
    }
    wl_display_disconnect(display);
    return true;
}

DisplayImpl *CreateVulkanWaylandDisplay(const egl::DisplayState &state)
{
    return new DisplayVkWayland(state);
}

}  // namespace rx
