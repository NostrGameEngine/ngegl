// Copyright 2026 Nostr Game Engine contributors. BSD-style license, see LICENSE.
#ifndef INCLUDE_EGL_EGLEXT_NGE_OPENXR_H_
#define INCLUDE_EGL_EGLEXT_NGE_OPENXR_H_

#include <EGL/egl.h>
#include <vulkan/vulkan_core.h>

// EGL_NGE_openxr. Resolve on the same thread and EGL implementation as the
// application. The table is borrowed only until initialization is cancelled
// or the graphics binding is obtained. All handles belong to their creators.
#ifdef __cplusplus
extern "C" {
#endif
typedef struct EGLXrBootstrapNGE {
    void *user;
    VkResult (*createInstance)(void *, PFN_vkGetInstanceProcAddr, const VkInstanceCreateInfo *, VkInstance *);
    VkResult (*chooseDevice)(void *, VkInstance, VkPhysicalDevice *);
    VkResult (*createDevice)(void *, PFN_vkGetInstanceProcAddr, VkPhysicalDevice, const VkDeviceCreateInfo *, VkDevice *);
} EGLXrBootstrapNGE;

typedef struct EGLXrBindingNGE {
    VkInstance instance;
    VkPhysicalDevice physicalDevice;
    VkDevice device;
    uint32_t queueFamily;
    uint32_t queueIndex;
} EGLXrBindingNGE;

typedef struct EGLXrProjectionNGE {
    EGLXrBindingNGE binding;
    uint32_t texture;
    VkImage image;
    VkFormat format;
    uint32_t width;
    uint32_t height;
    uint32_t layers;
    VkBool32 flipY;
} EGLXrProjectionNGE;

// All textures are ordinary 2D textures in the current GLES context. Each eye
// has independent temporal history. Jitter is in engine pixels (+Y up).
typedef struct EGLXrFsrFrameNGE {
    uint32_t eye, color, depth, motion, output;
    uint32_t renderWidth, renderHeight, displayWidth, displayHeight;
    float jitterX, jitterY, milliseconds, nearPlane, farPlane, verticalFov, sharpness;
    EGLBoolean reset;
} EGLXrFsrFrameNGE;

typedef void *(EGLAPIENTRYP PFNEGLCREATEOPENXRFSRNGEPROC)(void);
typedef EGLBoolean (EGLAPIENTRYP PFNEGLSCALEOPENXRFSRNGEPROC)(void *, const EGLXrFsrFrameNGE *);
typedef void (EGLAPIENTRYP PFNEGLDESTROYOPENXRFSRNGEPROC)(void *);

typedef EGLBoolean (EGLAPIENTRYP PFNEGLPREPAREOPENXRNGEPROC)(const EGLXrBootstrapNGE *);
typedef EGLBoolean (EGLAPIENTRYP PFNEGLBINDOPENXRNGEPROC)(EGLXrBindingNGE *);
typedef EGLBoolean (EGLAPIENTRYP PFNEGLPRESENTOPENXRNGEPROC)(const EGLXrProjectionNGE *);
#ifdef __cplusplus
}
#endif
#endif
