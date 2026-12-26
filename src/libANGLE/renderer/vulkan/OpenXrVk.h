// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#ifndef LIBANGLE_RENDERER_VULKAN_OPENXRVK_H_
#define LIBANGLE_RENDERER_VULKAN_OPENXRVK_H_

#include "common/vulkan/vk_headers.h"
#include <EGL/eglext_nge_openxr.h>

namespace gl { class Context; }
namespace rx::vk
{
// Set before eglInitialize, consumed after making the first XR context current.
// This never alters device creation on unrelated EGL threads.
struct XrBootstrap
{
    EGLXrBootstrapNGE callbacks;
    VkInstance instance;
    VkDevice device;
};
extern thread_local XrBootstrap gXrBootstrap;

EGLBoolean EGLAPIENTRY PrepareOpenXR(const EGLXrBootstrapNGE *callbacks);
bool BindOpenXR(gl::Context *context, EGLXrBindingNGE *binding);
bool PresentOpenXR(gl::Context *context, const EGLXrProjectionNGE &projection);
}  // namespace rx::vk
#endif
